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


def s66_nsh(out):
    """P3 cable diagnostic. Use the verified boot descriptor in hal/src/boot/sgold.c.
    There is no production flash layout or stock FFS in this image."""
    board, files = load_board(DEFAULT_BSP_DATA, 'siemens-s66')
    cpu = board['board']['cpu']['type']
    periph = board['peripheral']
    ram = periph['SDRAM']['ram']['size']
    flash = periph['FLASH0']['flash']
    size, _ = cfi_geometry(DEFAULT_BSP_DATA, flash['vid'], flash['pid'])
    if (cpu, ram, size, flash['vid'], flash['pid']) != ('pmb8875', 8 << 20, 32 << 20, 0x89, 0x880D):
        raise BoardError('S66 geometry differs from the cable diagnostic')
    pins = cpu_gpios(DEFAULT_BSP_DATA, cpu)
    gpios = {name: pins[k] for k, name in board['gpio']['aliases'].items()
             if name in ('AC_TX', 'AC_RX', 'PM_WADOG')}
    if gpios != {'AC_RX': 11, 'AC_TX': 12, 'PM_WADOG': 62}:
        raise BoardError('S66 pins differ from the cable diagnostic')
    b = SimpleNamespace(name='s66', overlay=files[-1], bsp_files=files[:-1], cpu=cpu,
                        ram_size=ram, flash={'base': 0xA0000000, 'size': size}, gpios=gpios,
                        panel=dict(periph['LCD0'], backlight='pmic'), pmic=periph['PMIC'])
    checker = overlay._Checker('s66')
    b.kp_out, b.kp_in, b.keys = overlay._keypad(checker, periph, pins.__getitem__)
    end = overlay._end_key(checker, periph, pins.__getitem__)
    if (end['key'], end['gpio'], end['level']) != ('END_CALL', 1, 0):
        raise BoardError('S66 End wiring differs from the cable diagnostic')
    image = emit.Image([b], images()[0])
    output = {
        'board.h': emit.board_h(image, ROOT, diagnostic=True) + '#define FW89_S66_KEYS 1\n',
        'sgold_keys.h': '\n'.join(emit.keypad_tables(b, 's66')),
        'board.c': '/* SPDX-License-Identifier: MIT */\n#include "board.h"\n' + emit.accessors(),
        'defconfig.fragment': f'CONFIG_RAM_SIZE={ram}\nCONFIG_FW89_BOARD="s66"\n'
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
