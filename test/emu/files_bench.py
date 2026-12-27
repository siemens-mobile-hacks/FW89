#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Cursor moves in a 200-entry Files folder, timed and counted by the phone (doc/ui/README.md).

  test/emu/files_bench.py --board s66|el71|s75 --name N [--base FULLFLASH] [--no-build]
                          [--moves 24] [--mhz 104] [--record] [--no-memory-timing]

Boots the release image with PMB887X_MEMORY_TIMING=1 and a folder "000 Bench" of 200 small text
files (folders sort first, so it is the first row): on the S66 in the stock FFS of a copy of
its fullflash (/data, written on the host by third_party/sieffs's sieffsimg; the emulated S66 has
no card, doc/emu-gaps/2026-12-13-s66-mmc.md), on SGOLD2 on the card. Opens Files, the drive and
the folder (first capping the CPU at --mhz in Settings > Processor, as
test/emu/sgold_menu_bench.py does, unless it is the board's default: 104 MHz on the S66, 208 on
SGOLD2), checks the folder's screen against its hash (below the status bar; --record prints
it and keeps the screenshot in build/run/<name>/), then moves down --moves times. Every move
prints the image's own "ui-stats:" line (ui/port/port_nuttx.c):

  bench: s66 104 MHz move x3 px 8975 total 32.2 ms (medians), px max 8975, total max 32.6 ms

for the first moves (within the screen) and for the rest (each scrolls the list by a row), and
fails when a move within the screen redraws more than two rows' worth of the list (the old and
the new focused row, the scroll bar and the counter), or the median move takes longer than
--max-ms.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile
import time

from PIL import Image

import data_image
from sgold_shell import Console, EMU, FAULT, ROOT, monitor, require, run, wait

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

STATS = re.compile(r'ui-stats: key (\S+) handle ([\d.]+) wait ([\d.]+) render ([\d.]+) '
                   r'flush ([\d.]+) total ([\d.]+) ms px (\d+) areas (\d+) cpu (\d+) MHz')
FOLDER = '000 Bench'
# Settings > Processor's rows, top to bottom (apps/settings cpu_caps; SGOLD2 has no 26).
RATES = (208, 104, 52, 26)
FILES = 200
# The S66's stock FFS: 89 blocks of 128 KiB in two runs (doc/hw/sgold-ffs.md).
S66_FFS = [*range(0x4E0000, 0x800000, 0x20000), *range(0x1800000, 0x2000000, 0x20000)]
# Keys from the idle screen to the folder: Files, the drive, the folder.
OPEN = {
    's66': ['f2', 'kp_enter', 'kp_enter'],
    'el71': ['kp_enter', '0', 'down', 'kp_enter', 'kp_enter'],
    's75': ['kp_enter', '0', 'down', 'kp_enter', 'kp_enter'],
}
# The folder's screen below the status bar; --record prints a board's.
SCREENS = {
    's66': 'f94548cc7043c7bc95ba966f518b8c45186753ae7b376f3a90c1b34953c96f98',
    'el71': 'f89594a014468404764421acd6bc2fb49133e97d7c8846122a71ff4d691bd48b',
    's75': 'f94548cc7043c7bc95ba966f518b8c45186753ae7b376f3a90c1b34953c96f98',
}
# Moves within the first screenful (every board shows at least this many rows); later moves
# scroll the list by a row, which redraws the list.
IN_PLACE = 3
# A move's pixels: two double rows (ui_tokens.h UI_ROW_DOUBLE) and the header's counter.
MAX_PX = {'s66': 132 * 2 * 32 + 40 * 24, 'el71': 240 * 2 * 49 + 60 * 32,
          's75': 132 * 2 * 32 + 40 * 24}


def make_tree(root):
    folder = root / FOLDER
    folder.mkdir(parents=True)
    for i in range(1, FILES + 1):
        (folder / f'note {i:03d}.txt').write_text(f'Bench file {i}\n')


def sieffsimg():
    """third_party/sieffs's image tool, built into build/tools."""
    out = ROOT / 'build/tools/sieffsimg'
    src = ROOT / 'third_party/sieffs'
    sources = [src / 'tools/sieffsimg.c', *sorted((src / 'src').glob('*.c'))]
    sys.path.insert(0, str(ROOT / 'tools'))
    import hosttool
    return hosttool.build(out, sources, ['cc', '-O2', '-std=c17', '-D_DEFAULT_SOURCE',
                                         f'-I{src}/include', f'-I{src}/src', *sources])


def s66_flash(base, image, tmp):
    flash = tmp / 'guest.bin'
    package('s66', base.read_bytes(), image.read_bytes(), flash)
    tree = tmp / 'tree'
    make_tree(tree)
    blocks = tmp / 'blocks'
    blocks.write_text(''.join(f'{b:x}\n' for b in S66_FFS))
    out = tmp / 'bench.bin'
    env = {k: v for k, v in os.environ.items() if not k.startswith('SIEFFSIMG_')}
    env.update(SIEFFSIMG_MAP=str(blocks), SIEFFSIMG_SGOLD_OUT=str(out))
    subprocess.run([sieffsimg(), flash, '0', '131072', str(len(S66_FFS)), 'SGOLD', 'FFS', '1024',
                    'tree', tree], check=True, env=env, stdout=subprocess.DEVNULL)
    return out


def sgold2_flash(board, base, tmp):
    out = ROOT / 'build' / board
    flash = tmp / 'guest.bin'
    run(str(ROOT / 'tools/fw89img/fw89img'), 'build-flash', '--flashmap',
        out / 'gen/flashmap.json', '--base', base, '--image', out / f'fw89-{board}.img',
        '--out', flash, *data_image.args(board, out / 'gen/flashmap.json'))
    return flash


def screen_hash(name, path, label):
    out = path / f'{label}.png'
    subprocess.run([*EMU, 'shot', name, out], check=True, stdout=subprocess.DEVNULL)
    with Image.open(out) as im:
        w, h = im.size
        region = im.convert('RGB').crop((0, h // 10, w, h))
    return hashlib.sha256(region.tobytes()).hexdigest()


def bench(a, flash, card):
    con = Console(a.name)
    args = ['--device', f'siemens-{a.board}', '--flash', flash, '--serial', '--sim', 'none']
    if a.board == 's66':
        args.append('--rw')
    if card:
        args += ['--sdcard', card]
    subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
    run(*EMU, 'start', a.name, *args)
    try:
        wait(con, 'fw89_main: ui 0', timeout=240)
        if 'input: END held at start' in con.text():
            wait(con, 'input: END released', timeout=60)
        emu.phone_sleep(a.name, 4)

        def press(key, stats=True):
            mark = len(con.text())
            monitor(a.name, f'sendkey {key} 100')
            deadline = emu.PhoneDeadline(a.name, 15)
            while True:
                require(not re.search(FAULT, con.text()[mark:]), con.text()[-400:])
                # Not the late line of the key before.
                m = next((m for m in STATS.finditer(con.text(), mark) if m[1] == key), None)
                if m or not stats:
                    break
                require(not deadline.expired(), f'no ui-stats line after {key}')
                time.sleep(.1)
            # A screen that opens takes a while; a key before it is up may be lost.
            emu.phone_sleep(a.name, .5 if stats else 1.2)
            return m

        # The emulated S75's battery is low: its alert would take the first key.
        if re.search(r'powerd: (battery .* )?alert[ =]low', con.text()):
            press('kp_enter', stats=False)
            emu.phone_sleep(a.name, 1)
        default = 104 if a.board == 's66' else 208
        if a.mhz != default:
            # Home > menu > Settings (#) > Processor (the seventh row) > the rate; End to home.
            for key in ['kp_enter', 'kp_divide'] + ['down'] * 6 + ['kp_enter']:
                press(key, stats=False)
            step = RATES.index(a.mhz) - RATES.index(default)
            for _ in range(abs(step)):
                press('down' if step > 0 else 'up', stats=False)
            mark = len(con.text())
            press('kp_enter', stats=False)
            wait(con, rf'cpu: run=\d+ idle=[\d.]+ cap={a.mhz} by=\w+', mark, 30)
            press('f4', stats=False)
            emu.phone_sleep(a.name, 2)
        for key in OPEN[a.board]:
            press(key, stats=False)
        emu.phone_sleep(a.name, 2)
        digest = screen_hash(a.name, con.log.parent, 'folder')
        if a.record:
            print(f'record {a.board} {digest}')
        else:
            require(SCREENS.get(a.board) == digest,
                    f'the folder screen: got {digest}, see {con.log.parent / "folder.png"}')
        moves = []
        for _ in range(a.moves):
            m = press('down')
            moves.append((int(m.group(7)), float(m.group(6)), int(m.group(9))))
            print(m.group(0), flush=True)
    finally:
        subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
    mhz = moves[0][2]
    for label, part in (('move', moves[:IN_PLACE]), ('scroll', moves[IN_PLACE:])):
        if not part:
            continue
        px = [m[0] for m in part]
        total = [m[1] for m in part]
        print(f'bench: {a.board} {mhz} MHz {label} x{len(part)} px {statistics.median(px):.0f} '
              f'total {statistics.median(total):.1f} ms (medians), px max {max(px)}, '
              f'total max {max(total):.1f} ms', flush=True)
    worst = max(m[0] for m in moves[:IN_PLACE])
    require(worst <= MAX_PX[a.board], f'a move redrew {worst} pixels, more than '
            f'{MAX_PX[a.board]} (two rows, the counter and the scroll bar)')
    median = statistics.median(m[1] for m in moves)
    require(median <= a.max_ms, f'a move took {median:.1f} ms (median), more than {a.max_ms}')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', choices=sorted(OPEN), required=True)
    p.add_argument('--name', required=True)
    p.add_argument('--base', type=Path)
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--moves', type=int, default=24)
    p.add_argument('--mhz', type=int, choices=RATES, help='the cap (default: the board\'s)')
    p.add_argument('--max-ms', type=float, default=120.0)
    p.add_argument('--record', action='store_true')
    p.add_argument('--no-memory-timing', action='store_true')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'skipped {a.board}: FW89_FULLFLASH_{a.board.upper()} is not set')
        return 0
    if a.mhz is None:
        a.mhz = 104 if a.board == 's66' else 208
    if a.board != 's66' and a.mhz == 26:
        p.error('SGOLD2 caps the CPU at 52 MHz at the lowest (apps/settings cpu_caps)')
    if not a.no_memory_timing:
        os.environ['PMB887X_MEMORY_TIMING'] = '1'
    target = 'sgold-132x176' if a.board == 's66' else a.board
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', target)
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        tmp = Path(directory)
        if a.board == 's66':
            flash = s66_flash(Path(base), ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img', tmp)
            card = None
        else:
            flash = sgold2_flash(a.board, Path(base).resolve(), tmp)
            card = tmp / 'card'
            make_tree(card)
        bench(a, flash, card)
    print(f'PASS {a.board}: Files folder of {FILES}')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
