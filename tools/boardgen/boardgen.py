#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FW89 board generator: merges boards/<board>.toml with its bsp board and writes the C tables
(one descriptor per board of an image, D84), the NuttX defconfig fragment and flashmap.json
(tools/boardgen/README.md).

  boardgen.py --image sgold2-132x176 --out build/sgold2-132x176/gen   every board of the image
  boardgen.py --board el71 --out build/el71/gen                       an image of one board
  boardgen.py --board s75 --image sgold2-132x176 --out build/s75/gen  one phone of the image: its
                                                                      flashmap.json names the image
  boardgen.py --board s75 --check
"""

import argparse
import os
import sys
import tomllib
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parent))

import emit  # noqa: E402
import overlay  # noqa: E402
from bsp import BoardError, load_board, cfi_geometry, cpu_gpios  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_BOARDS = ROOT / 'boards'
DEFAULT_BSP_DATA = ROOT / 'third_party' / 'bsp' / 'lib' / 'data'


def images(boards=DEFAULT_BOARDS):
    """boards/images.toml: (phone numbers {board: n}, {image: {'boards': [...], 'id': str}}).
    A directory of test overlays without one uses FW89's."""
    path = Path(boards) / 'images.toml'
    if not path.exists():
        path = DEFAULT_BOARDS / 'images.toml'
    try:
        doc = tomllib.loads(path.read_text(encoding='utf-8'))
    except (OSError, tomllib.TOMLDecodeError) as error:
        raise BoardError(f'{path}: {error}')
    phones = doc.get('phones')
    table = doc.get('image')
    if not isinstance(phones, list) or not isinstance(table, dict):
        raise BoardError(f'{path}: needs "phones" and [image.<name>] tables')
    for name, image in table.items():
        ids = image.get('id')
        if not isinstance(image.get('boards'), list) or not image['boards'] or \
                not isinstance(ids, str) or not 1 <= len(ids) <= 8:
            raise BoardError(f'{path}: [image.{name}] needs "boards" and an "id" of 1-8 characters')
        for b in image['boards']:
            if b not in phones:
                raise BoardError(f'{path}: [image.{name}] board {b} is not in "phones"')
    return {b: i for i, b in enumerate(phones, 1)}, table


def image_of(board, boards=DEFAULT_BOARDS):
    """The name of the image that carries BOARD."""
    _, table = images(boards)
    for name, image in table.items():
        if board in image['boards']:
            return name
    raise BoardError(f'no image in boards/images.toml carries board {board}')


def generate(board_name=None, out=None, boards=DEFAULT_BOARDS, bsp_data=DEFAULT_BSP_DATA,
             image_name=None):
    """Checks the boards and, with OUT, writes their files there (unchanged files are left alone).
    Returns the emit.Image."""
    loaded = overlay.load(board_name, boards, bsp_data) if board_name is not None else None
    phones, table = images(boards)
    if image_name is not None and image_name not in table:
        raise BoardError(f'no image "{image_name}" in boards/images.toml')
    if board_name is None:
        names = table[image_name]['boards']
        image = emit.Image([overlay.load(n, boards, bsp_data) for n in names], phones,
                           image_name, table[image_name]['id'])
        files = emit.outputs(image, ROOT)
    else:
        image = emit.Image([loaded], phones)
        files = emit.outputs(image, ROOT)
        if image_name is not None:
            entry = table[image_name]
            if board_name not in entry['boards']:
                raise BoardError(f'image {image_name} doesn\'t carry board {board_name}')
            if len(entry['boards']) > 1:
                files['flashmap.json'] = emit.flashmap(image.boards[0], ROOT, entry['id'])
    if out is not None:
        out = Path(out)
        out.mkdir(parents=True, exist_ok=True)
        for name, text in files.items():
            path = out / name
            if not path.exists() or path.read_text(encoding='utf-8') != text:
                # check.sh builds several images at the same time.
                tmp = path.with_name(f'{path.name}.{os.getpid()}.tmp')
                tmp.write_text(text, encoding='utf-8')
                tmp.replace(path)
    return image


# Name -> hardware ID, the mobile type (straps & 0x1F) the phone's stock requires before it starts
# (None: its stock has no such check), bootcore version. The types are the stock's own check,
# found by tools/re/stock_hwid.py in each stock (doc/hw/sgold-hwid.md, facts 4-7); the RF, band
# and step-up straps (bits 5-7) differ between revisions of one phone and are not part of it.
R65 = {
    's66': (333, 6, 0x0200),
    's65': (323, 6, 0x0200),
    'cx65': (341, 0, 0x0200),
    'cx70': (322, None, 0x0200),
    'm65': (321, 4, 0x0200),
    'c75': (341, 9, 0x0202),
    'me75': (5004, 13, 0x0202),
    'cx75': (5000, 1, 0x0200),
    'm75': (0, 2, 0x0200),  # unknown numeric ID
    'sk65': (0, 15, 0x0200),
}
SGOLD_ANY_TYPE = 0xFF
# The R65 boards whose stock drives an RS-MMC slot through the S1D13716's card controller, the
# full image's boards (doc/hw/sgold-s66-card.md: the S66 stock, and the same routines in the S65's).
R65_CARD = ('s66', 's65')
# Every SGOLD stock switches VBOOST with the PMIC's own step-up (doc/hw/backlight.md fact 3);
# the start-up PWM level FW89 uses, at or below each stock's (fact 5).
R65_LIGHT_LEVEL = {'m75': 0x20}


def sk65_keys(periph, ru):
    matrix = periph['KEYPAD_MATRIX']['keys']
    if periph['KEYPAD_EXPANDER']['addr'] != 0x51:
        raise BoardError('unexpected SK65 keypad address')
    if ru and matrix['QWERTY_SHIFT_LEFT'] != matrix['QWERTY_SHIFT_RIGHT']:
        raise BoardError('unexpected RU Shift wiring')
    keys = [(name, row, col) for name, (row, col) in matrix.items()
            if not (ru and name == 'QWERTY_SHIFT_RIGHT')]
    if (len(keys) != 59 or len({(r, c) for _, r, c in keys}) != len(keys) or
            any(r not in range(8) or c not in (*range(8), 10) for _, r, c in keys)):
        raise BoardError('unexpected SK65 matrix')
    return keys


def r65_board(name):
    board, files = load_board(DEFAULT_BSP_DATA, 'siemens-' + name)
    cpu = board['board']['cpu']['type']
    periph = board['peripheral']
    ram = periph['SDRAM']['ram']['size']
    flash = periph['FLASH0']['flash']
    size, _ = cfi_geometry(DEFAULT_BSP_DATA, flash['vid'], flash['pid'])
    sirius = name in ('cx75', 'm75')
    sk65 = name == "sk65"
    required_ram = (16 if sirius or sk65 else 8) << 20
    if (cpu, ram, size, flash['vid'], flash['pid']) != ('pmb8875', required_ram, 32 << 20, 0x89, 0x880D):
        raise BoardError(f'{name}: unexpected R65 geometry')
    pins = cpu_gpios(DEFAULT_BSP_DATA, cpu)
    gpios = {alias: pins[k] for k, alias in board['gpio']['aliases'].items()
             if alias in ('AC_TX', 'AC_RX', 'PM_WADOG')}
    if gpios != {'AC_RX': 11, 'AC_TX': 12, 'PM_WADOG': 62}:
        raise BoardError(f'{name}: unexpected diagnostic pins')
    b = SimpleNamespace(name=name, overlay=files[-1], bsp_files=files[:-1], cpu=cpu,
                        ram_size=ram, flash={'base': 0xA0000000, 'size': size}, gpios=gpios,
                        panel=dict(periph['LCD0'], backlight='pmic'), pmic=periph['PMIC'])
    b.hwid, b.mobile_type, b.version = R65[name]
    b.light_boost, b.light_level = 'vboost', R65_LIGHT_LEVEL.get(name, 0x40)
    if sk65:
        flash1 = periph['FLASH1']['flash']
        if (flash1['vid'], flash1['pid'], periph['FLASH1']['ebu']['cs'],
                b.panel['bus'], b.panel['type']) != (0x89, 0x881C, 2, 'DIF', 'lr38826'):
            raise BoardError('unexpected SK65 peripherals')
        b.keys = sk65_keys(periph, False)
        ru, sources = load_board(DEFAULT_BSP_DATA, 'siemens-sk65ru')
        b.bsp_files = [*b.bsp_files, sources[-1]]
        b.ru = SimpleNamespace(keys=sk65_keys(ru['peripheral'], True))
        return b
    checker = overlay._Checker(name)
    b.kp_out, b.kp_in, b.keys = overlay._keypad(checker, periph, pins.__getitem__)
    end = overlay._end_key(checker, periph, pins.__getitem__)
    if (end['key'], end['gpio'], end['level']) != ('END_CALL', 1, 0):
        raise BoardError(f'{name}: unexpected End wiring')
    bridge = 's1d13732' if sirius else 's1d13716'
    panel = 'ssd1286' if name in ('c75', 'me75', 'm75') else 'lr38826'
    if name == 'cx75':
        panel = 'pcf8882'
    if (periph['GIMMICK']['type'], b.panel['type'], b.pmic['type'], b.pmic['addr']) != (
            bridge, panel, 'd1094xx', 0x31):
        raise BoardError(f'{name}: unexpected R65 peripherals')
    if b.panel['type'] in ('ssd1286', 'pcf8882'):
        b.panel.setdefault('width', 132)
        b.panel.setdefault('height', 176)
    return b


def r65_files(out, *, shell, full=False):
    """Generate the read-only R65 diagnostic. Only S66 uses the NSH pilot."""
    names = R65 if shell and not full else R65_CARD if full else ['s66']
    boards = [r65_board(n) for n in names]
    if any(b.mobile_type is not None and b.mobile_type not in range(32) for b in boards):
        raise BoardError('R65 mobile type out of range')
    image = emit.Image(boards, images()[0], 'r65' if shell and not full else 's66', diagnostic=True)
    tables = ['/* SPDX-License-Identifier: MIT */', '#include "board.h"', '']
    extra_header = ''
    for b in boards:
        if b.name != 'sk65':
            tables += emit.keypad_tables(b, b.name)
            continue
        codes = sorted({k for k, _, _ in b.keys + b.ru.keys if k.startswith('QWERTY_')})
        extra_header = '\n'.join([
            '#define FW89_SK65 1',
            'enum fw89_expander_key {',
            *(f'    FW89_KEY_{k} = FW89_KEY_COUNT + {i},' for i, k in enumerate(codes)),
            '    FW89_KEY_EXPANDER_LIMIT,',
            '};',
            'extern const char *const fw89_expander_names[];',
            'extern const struct fw89_board_key sk65ru_keys[59];', ''])
        tables += [
            'const char *const fw89_expander_names[] = {',
            *(f'    "{k}",' for k in codes), '    0', '};',
            'static const uint8_t sk65_slider[] = {3, 5};',
            'static const struct fw89_board_dies sk65_dies[] = {',
            '    {.cs = {{.size_log2 = 25, .any_id = 1}, {.size_log2 = 25, .any_id = 1}}}};']
        for name, keys in [('sk65', b.keys), ('sk65ru', b.ru.keys)]:
            tables += [f'const struct fw89_board_key {name}_keys[] = {{',
                       *(f'    {{FW89_KEY_{k}, {r}, {c}}},' for k, r, c in keys), '};']

    tables += [
        # Any 32 MiB die FW89 drives on CS0 (doc/hw/flash-chips.md; the flash runs on the slowest
        # asynchronous alias on every SGOLD, hal_sgold_start()).
        'static const struct fw89_board_dies r65_dies[] = {',
        '        {.cs = {{.size_log2 = 25, .any_id = 1}}}};',
        'const uint8_t fw89_sgold_types[] = {' + ', '.join(
            hex(SGOLD_ANY_TYPE if b.mobile_type is None else b.mobile_type) for b in boards) + '};',
        'const struct fw89_board fw89_boards[FW89_IMAGE_BOARDS] = {',
    ]
    for b in boards:
        tables += emit.r65_descriptor(b, card=full and b.name in R65_CARD)
    tables += ['};', '', emit.accessors()]
    output = {
        'board.h': emit.board_h(image, ROOT, diagnostic=True) +
                   f'#define FW89_SGOLD_ANY_TYPE {SGOLD_ANY_TYPE:#x}\n'
                   'extern const uint8_t fw89_sgold_types[FW89_IMAGE_BOARDS];\n' + extra_header,
        'board.c': '\n'.join(tables),
        'defconfig.fragment': f'CONFIG_RAM_SIZE={boards[0].ram_size}\nCONFIG_FW89_BOARD="s66"\n'
                              + ('CONFIG_FW89_HAVE_CARD=y\n' if full else '')
    }
    out.mkdir(exist_ok=True, parents=True)
    for name, data in output.items():
        (out / name).write_text(data, encoding='utf-8')


def main(argv=None):
    parser = argparse.ArgumentParser(prog='boardgen', description=__doc__.split('\n\n')[0])
    parser.add_argument('--board', help='board name: boards/BOARD.toml')
    parser.add_argument('--image', help='image name in boards/images.toml')
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument('--out', type=Path, help='output directory, normally build/<name>/gen')
    target.add_argument('--check', action='store_true', help='check the boards, write nothing')
    parser.add_argument('--boards', type=Path, default=DEFAULT_BOARDS,
                        help='directory of the overlays and images.toml (default: boards/)')
    parser.add_argument('--bsp-data', type=Path, default=DEFAULT_BSP_DATA,
                        help='the bsp\'s lib/data directory (default: the submodule\'s)')
    args = parser.parse_args(argv)
    if not args.board and not args.image:
        parser.error('give --board, --image or both')
    try:
        image = generate(args.board, None if args.check else args.out, args.boards,
                         args.bsp_data, args.image)
    except BoardError as error:
        print(f'boardgen: error: {error}', file=sys.stderr)
        return 1
    where = 'checked' if args.check else f'wrote {args.out}'
    names = ', '.join(f'{b.name} (bsp {b.bsp_name})' for b in image.boards)
    print(f'boardgen: {image.name}: {names}: {where}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
