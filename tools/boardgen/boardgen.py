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
from bsp import BoardError, load_board, cfi_geometry, chip_select, cpu_gpios, flash_ids  # noqa: E402
from r65_display import R65_DISPLAY  # noqa: E402
from r65_stock import (R65_AUDIO_SCALE, R65_BATTERY, R65_CARD_SLOT, R65_CHARGE,  # noqa: E402
                       R65_CHARGE_ENABLED, R65_DSP_STREAM, R65_DUMMY_BY_DRIVER, R65_EEFULL, R65_HD155165, R65_MICROPHONE,
                       R65_PANEL_REFRESH_TICKS, R65_PANEL_REST_TICKS, R65_SIDE_KEYS, R65_SIMB_ON, R65_SLIDER, R65_SPEAKER,
                       R65_SPEAKER_DSP, R65_VRF3_PIN, level_mv,
                       microphone_filter, speaker_filter)

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_BOARDS = ROOT / 'boards'
DEFAULT_HWDB = ROOT / 'third_party' / 'hwdb'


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


def into_apps(board):
    """BOARD with its image allowed to run into the apps region after fw (application builds, D114)."""
    fw = next((r for r in board.regions if r.kind == 'fw'), None)
    if fw and any(r.kind == 'apps' and r.start == fw.start + fw.size for r in board.regions):
        board.flash['image_into_apps'] = True
    return board


def generate(board_name=None, out=None, boards=DEFAULT_BOARDS, hwdb=DEFAULT_HWDB,
             image_name=None, image_into_apps=False):
    """Checks the boards and, with OUT, writes their files there (unchanged files are left alone).
    IMAGE_INTO_APPS lets every board's image run into its apps area (application builds). Returns the
    emit.Image."""
    load = overlay.load
    if image_into_apps:
        def load(*a):
            return into_apps(overlay.load(*a))
    loaded = load(board_name, boards, hwdb) if board_name is not None else None
    phones, table = images(boards)
    if image_name is not None and image_name not in table:
        raise BoardError(f'no image "{image_name}" in boards/images.toml')
    if board_name is None:
        names = table[image_name]['boards']
        image = emit.Image([load(n, boards, hwdb) for n in names], phones,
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


# Name -> hardware ID (the bsp board's label, 0 where it has none; FW89 only logs it) and the mobile
# type (straps & 0x1F) the phone's stock requires before it starts (None: its stock has no such
# check). The types are the stock's own check, found by tools/re/stock_hwid.py in each stock
# (doc/hw/sgold-hwid.md, facts 4-7); the RF, band and step-up straps (bits 5-7) differ between
# revisions of one phone and are not part of it. Phones: boards/images.toml.
R65 = {
    's66': (333, 6),
    's65': (323, 6),
    'cx65': (341, 0),
    'cx70': (322, None),
    'm65': (321, 4),
    'c75': (341, 9),
    'me75': (5004, 13),
    'cx75': (5000, 1),
    'm75': (0, 2),  # unknown numeric ID
    'sk65': (0, 15),
    'c65': (341, 7),
    'c72': (5005, 14),
    'cf75': (0, 10),
    'sl65': (324, 11),
    'sp65': (0, 3),
    'c6v': (0, 7),
}
# The bootcore every SGOLD stock carries and the versions found beside it: both on C75, CF75, S66
# and SK65 dumps alike (doc/hw/sgold-flash.md fact 1), so a board accepts either.
SGOLD_BOOTCORE_VERSIONS = (0x0200, 0x0202)
# BSP aliases for the SP65 (an S65 without a camera) and C6V (a C65). See the hardware checks and
# volume maps in doc/hw/sgold-hwid.md and sgold-ffs.md.
R65_BSP = {'sp65': 's65', 'c6v': 'c65'}
# The bridge's name in the bsp where it isn't R65_DISPLAY's: FW89 drives these phones' S1D13732 on
# the S1D13716 path, with the stock's registers (doc/hw/sgold-s66-card.md, "The bridge's name").
R65_BSP_BRIDGE = dict.fromkeys(('s66', 's65', 'sp65'), 's1d13732')
# What a phone whose model or straps match no board starts with (hal/src/boot/sgold.c): the R65
# default wiring (the bsp's include/siemens-sgl-r65.toml keypad, S1D13716 in 8-bit mode, LR38826).
SGOLD_GENERIC_TEMPLATE = 'cx65'
SGOLD_ANY_TYPE = 0xFF
# The stock sector maps (flash offsets, end excluded, in the stock's block order) of the FFS volumes
# and the kept regions, from tools/re/stock_volumes.py over every dump (doc/hw/sgold-ffs.md): FW89
# mounts a phone's volumes where its stock keeps them, and keeps BCORE, EELITE and EEFULL.
_KEPT_A = {'BCORE': [(0, 0x20000)], 'EELITE': [(0xFE0000, 0x1000000)],
           'EEFULL': [(0x220000, 0x260000)]}
_KEPT_B = {'BCORE': [(0, 0x20000)], 'EELITE': [(0x20000, 0x40000)],
           'EEFULL': [(0x1FC0000, 0x2000000)]}
_B_SMALL = {'FFS_B': [(0x1F00000, 0x1F80000)], 'FFS_C': [(0x1D00000, 0x1F00000)]}
SGOLD_MAPS = {
    'a': {'FFS': [(0x4E0000, 0x800000), (0x1800000, 0x2000000)], 'FFS_B': [(0x260000, 0x2E0000)],
          'FFS_C': [(0x2E0000, 0x4E0000)], **_KEPT_A},
    'b88': {'FFS': [(0x1600000, 0x1D00000), (0x1400000, 0x1600000), (0x1200000, 0x1400000)],
            **_B_SMALL, **_KEPT_B},
    'b72': {'FFS': [(0x1600000, 0x1D00000), (0x1400000, 0x1600000)], **_B_SMALL, **_KEPT_B},
    'b56': {'FFS': [(0x1600000, 0x1D00000)], **_B_SMALL, **_KEPT_B},
    'sk65': {'FFS': [(0x1600000, 0x1D00000), (0x2020000, 0x4000000)], **_B_SMALL, **_KEPT_B},
}
# The apps area (D111, D114) of each map: flash offsets, end excluded, from
# tools/re/stock_volumes.py's apps_spans() over every dump (its --check compares). B's 800000-840000
# is outside: it shares FW89's body's partition. No stock of B has a volume below 1200000. The S66's audio sectors 1180000-11C0000 are apps area: the image carries both
# resources (D111), nothing reads the flash there.
_APPS_B = [(0xA0000, 0x200000), (0x220000, 0x800000), (0xE00000, 0x1200000)]
SGOLD_APPS = {
    'a': [(0x1000000, 0x1800000)],
    'b88': _APPS_B,
    'b72': _APPS_B,
    'b56': _APPS_B,
    'sk65': _APPS_B,
}
# The stock's EXIT region, where FW89's crash log goes too (D101, doc/hw/exit-crashlog.md): one
# sector, the same in every dump of a layout (stock_volumes.py --check).
_EXIT_B = (0x1FA0000, 0x1FC0000)
SGOLD_EXIT = {'a': (0x200000, 0x220000), 'b88': _EXIT_B, 'b72': _EXIT_B, 'b56': _EXIT_B, 'sk65': _EXIT_B}
# FW89's own disk of each map (D116, Erase drives): every sector that is neither kept (BCORE,
# EELITE, EEFULL, EXIT, FW89's startup window 80000-A0000 and body 840000-E00000, the partition
# tables) nor apps area, in address order. Layout A: the stock's old OS and its volumes. Layouts B:
# the old OS before the boot window, and from the apps area's end to EXIT: the volumes; the
# SK65's second die from its FFS's first block on.
_DISK_B = [(0x40000, 0x80000), (0x1200000, 0x1FA0000)]
SGOLD_DISK = {
    'a': [(0x20000, 0x80000), (0xA0000, 0x200000), (0x260000, 0x800000), (0xE00000, 0xFE0000),
          (0x1800000, 0x2000000)],
    'b88': _DISK_B,
    'b72': _DISK_B,
    'b56': _DISK_B,
    'sk65': [*_DISK_B, (0x2020000, 0x4000000)],
}
# The volumes whose pieces are not 1024 bytes (each stock FFS's configuration record, over every
# dump: only the SK65's two-die FFS differs).
SGOLD_CHUNKS = {'sk65': {'FFS': 2048}}
# The ids each volume's index holds in the stock's drive table, the same on every stock (tools/re/
# stock_volumes.py --check): the stock stops at every start on a record past it
# (doc/hw/sgold-ffs.md fact 11).
SGOLD_IDS = {'FFS': 0xFFFA, 'FFS_B': 0x1000, 'FFS_C': 0x4000}
R65_MAPS = {
    **{n: ('a',) for n in ('s66', 's65', 'sp65', 'cx65', 'cx70', 'm65', 'c65', 'c6v', 'c72', 'sl65')},
    'c75': ('b88',), 'me75': ('b88',), 'cf75': ('b88', 'b56'),
    'cx75': ('b72',), 'm75': ('b72',), 'sk65': ('sk65',),
}


def sgold_model(name):
    return name.upper()


def sgold_board_of_model(model):
    """The SGOLD board whose stock carries MODEL at 0x210, or None."""
    return next((n for n in R65 if sgold_model(n) == model), None)


# The order of the stock's deep-sleep routine (doc/hw/sgold-sleep.md, tools/re/stock_sgold_sleep.py).
R65_SLEEP_ORDER = {**dict.fromkeys(('s66', 'sp65', 'cx65', 'c6v', 'sl65', 'sk65'), 'a'),
                   **dict.fromkeys(('s65', 'cx70', 'c65', 'm65'), 'b'),
                   **dict.fromkeys(('c72', 'c75', 'cf75', 'cx75', 'm75', 'me75'), 'c')}

# Every SGOLD stock switches VBOOST with the PMIC's own step-up (doc/hw/backlight.md fact 3);
# the start-up PWM level FW89 uses, at or below each stock's (fact 5).
R65_LIGHT_LEVEL = {'m75': 0x20}


def sk65_keys(periph, ru):
    matrix = periph['KEYPAD_MATRIX']['keys']
    if periph['KEYPAD_EXPANDER']['props']['addr'] != 0x51:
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
    board, files = load_board(DEFAULT_HWDB, 'siemens-' + R65_BSP.get(name, name))
    cpu = board['soc']['type']
    periph = board['peripheral']
    ram = periph['SDRAM']['props']['size']
    size, _ = cfi_geometry(DEFAULT_HWDB, *flash_ids(periph['FLASH0']))
    sirius = name in ('cx75', 'm75')
    sk65 = name == "sk65"
    required_ram = (16 if sirius or sk65 else 8) << 20
    # Any 32 MiB die FW89 drives on CS0 (r65_dies): the CF75 has a Spansion part.
    if (cpu, ram, size) != ('pmb8875', required_ram, 32 << 20):
        raise BoardError(f'{name}: unexpected R65 geometry')
    pins = cpu_gpios(DEFAULT_HWDB, cpu)
    gpios = {alias: pins[k] for k, alias in board['gpio']['aliases'].items()
             if alias in ('AC_CTS', 'AC_DCD', 'AC_RTS', 'AC_RX', 'AC_TX', 'PM_WADOG')}
    # The connector's lines as each stock drives them (doc/hw/sgold-accessory.md fact 1).
    if gpios != {'AC_RX': 11, 'AC_TX': 12, 'AC_RTS': 13, 'AC_CTS': 14, 'AC_DCD': 15, 'PM_WADOG': 62}:
        raise BoardError(f'{name}: unexpected diagnostic pins')
    bridge, wide, panel, *_ = R65_DISPLAY[name]
    b = SimpleNamespace(name=name, model=sgold_model(name), overlay=files[-1],
                        bsp_files=files[:-1], cpu=cpu, ram_size=ram,
                        flash={'base': 0xA0000000, 'size': size}, gpios=gpios,
                        panel={'backlight': 'pmic', 'type': panel, 'width': 132, 'height': 176},
                        bridge=bridge, bridge_wide=wide,
                        pmic={'type': periph['PMIC']['type'], **periph['PMIC']['props']},
                        maps=R65_MAPS[name])
    # The connector's switch to USB: the stocks' resource behind GPIO 53 (doc/hw/usb.md, "SGOLD phones").
    b.gpios['SERIAL_EN'] = pins['T_OUT10']
    b.hwid, b.mobile_type = R65[name]
    b.version = SGOLD_BOOTCORE_VERSIONS[0]
    b.light_boost, b.light_level = 'vboost', R65_LIGHT_LEVEL.get(name, 0x40)
    b.sleep_order = R65_SLEEP_ORDER[name]
    named = {alias: pins[k] for k, alias in board['gpio']['aliases'].items()}
    b.slider = [named[n] for n in R65_SLIDER.get(name, ())]
    b.speaker_route, b.speaker_steps = R65_SPEAKER[name]
    # Two of audiod's 16 volume steps are mute and its lowest.
    if len(b.speaker_steps) > 14 or list(b.speaker_steps) != sorted(b.speaker_steps, reverse=True):
        raise BoardError(f'{name}: unexpected loudspeaker steps')
    b.speaker_level, b.speaker_limiters = R65_SPEAKER_DSP.get(name, (0x4000, 2))
    b.speaker_filter = [speaker_filter(name, rate) for rate in (16000, 32000)]
    b.mic, b.mic_filter = R65_MICROPHONE[name], microphone_filter(name)
    b.audio_scale = R65_AUDIO_SCALE[name]
    b.dsp = {'sha256': [R65_DSP_STREAM[name]]}
    b.level_mv = level_mv(name)
    b.panel_rest_ms = R65_PANEL_REST_TICKS[name] * 4615 // 1000
    b.panel_refresh_ms = R65_PANEL_REFRESH_TICKS[name] * 4615 // 1000
    b.eelite, b.eefull = R65_BATTERY[name]['eelite'], R65_EEFULL[name]
    b.rf_hd155165 = name in R65_HD155165
    b.rf_dummy_by_driver = name in R65_DUMMY_BY_DRIVER
    b.pmic_simb_on = name in R65_SIMB_ON
    b.pmic_vrf3_pin = name in R65_VRF3_PIN
    # PM_CHARGE_UC: T_OUT1, as the SK65's bsp names it; the stock's resource 0x3D
    # (doc/hw/sgold-s66-charging.md).
    b.charge_pulse_ms = R65_CHARGE[name]['row'][15] if name in R65_CHARGE_ENABLED else 0
    b.charge_s65 = R65_CHARGE[name]['regulator'] == 's65'
    if b.charge_pulse_ms:
        b.gpios['PM_CHARGE_UC'] = pins['T_OUT1']
    if sk65:
        if (*flash_ids(periph['FLASH1']), chip_select(periph['FLASH1']),
                periph['LCD0']['pins']['SDI'], panel) != (0x89, 0x881C, 2, 'DISPLAY_DAT', 'lr38826'):
            raise BoardError('unexpected SK65 peripherals')
        b.keys = sk65_keys(periph, False)
        ru, sources = load_board(DEFAULT_HWDB, 'siemens-sk65ru')
        b.bsp_files = [*b.bsp_files, sources[-1]]
        b.ru = SimpleNamespace(keys=sk65_keys(ru['peripheral'], True))
        return b
    checker = overlay._Checker(name)
    b.kp_out, b.kp_in, b.keys = overlay._keypad(checker, periph, pins.__getitem__)
    if name in R65_SIDE_KEYS:
        b.keys = [(R65_SIDE_KEYS[name].get(tuple(at), key), *at) for key, *at in b.keys]
    end = overlay._end_key(checker, periph, pins.__getitem__)
    if (end['key'], end['gpio'], end['level']) != ('END_CALL', 1, 0):
        raise BoardError(f'{name}: unexpected End wiring')
    # The bridge as the bsp wires it; the panel is the stock's (r65_display.py), not the bsp's.
    if (periph['GIMMICK']['type'], b.pmic['type'], b.pmic['addr']) != (
            R65_BSP_BRIDGE.get(name, bridge), 'd1094xx', 0x31):
        raise BoardError(f'{name}: unexpected R65 peripherals')
    return b


def r65_files(out, *, shell, full=False):
    """Generate the read-only R65 diagnostic. Only S66 uses the NSH pilot."""
    names = R65 if shell else ['s66']
    boards = [r65_board(n) for n in names]
    if any(b.mobile_type is not None and b.mobile_type not in range(32) for b in boards):
        raise BoardError('R65 mobile type out of range')
    image = emit.Image(boards, images()[0], 'r65' if shell and not full else 's66', diagnostic=True)
    tables = ['/* SPDX-License-Identifier: MIT */', '#include "board.h"', '']
    extra_header = ''
    for b in boards:
        tables += emit.speaker_tables(b, b.name)
        if b.name != 'sk65':
            tables += emit.keypad_tables(b, b.name)
            if b.slider:
                tables.append(f'static const uint8_t {b.name}_slider[] = '
                              f'{{{", ".join(map(str, b.slider))}}};')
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
    ]
    for b in boards:
        if full and b.name in R65_CARD_SLOT:
            tables += emit.r65_card_bridge(b.name)
    tables += ['const struct fw89_board fw89_boards[FW89_IMAGE_BOARDS] = {']
    for b in boards:
        tables += emit.r65_descriptor(b, card=full and b.name in R65_CARD_SLOT)
    tables += ['};', '']
    maps = [m for m in SGOLD_MAPS if any(m in b.maps for b in boards)]
    tables += emit.sgold_maps({m: SGOLD_MAPS[m] for m in maps}, 0xA0000000, SGOLD_CHUNKS, SGOLD_IDS, SGOLD_APPS,
                              SGOLD_DISK, SGOLD_EXIT)
    template = next(i for i, b in enumerate(boards)
                    if b.name == (SGOLD_GENERIC_TEMPLATE if len(boards) > 1 else boards[0].name))
    tables += [f'const uint8_t fw89_sgold_generic_template = {template};',
               'const uint16_t fw89_sgold_bootcore_versions[FW89_SGOLD_BOOTCORE_VERSIONS] = {' +
               ', '.join(f'{v:#06x}' for v in SGOLD_BOOTCORE_VERSIONS) + '};', '',
               emit.accessors()]
    output = {
        'board.h': emit.board_h(image, ROOT, diagnostic=True) +
                   f'#define FW89_SGOLD_ANY_TYPE {SGOLD_ANY_TYPE:#x}\n'
                   'extern const uint8_t fw89_sgold_types[FW89_IMAGE_BOARDS];\n' +
                   emit.sgold_header(len(maps), len(SGOLD_BOOTCORE_VERSIONS)) + extra_header,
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
    parser.add_argument('--hwdb', type=Path, default=DEFAULT_HWDB,
                        help='the hwdb directory with the bsp boards (default: the submodule)')
    parser.add_argument('--image-into-apps', action='store_true',
                        help='let the image run into the apps area on every board (application builds)')
    args = parser.parse_args(argv)
    if not args.board and not args.image:
        parser.error('give --board, --image or both')
    try:
        image = generate(args.board, None if args.check else args.out, args.boards,
                         args.hwdb, args.image, args.image_into_apps)
    except BoardError as error:
        print(f'boardgen: error: {error}', file=sys.stderr)
        return 1
    where = 'checked' if args.check else f'wrote {args.out}'
    names = ', '.join(f'{b.name} (bsp {b.bsp_name})' for b in image.boards)
    print(f'boardgen: {image.name}: {names}: {where}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
