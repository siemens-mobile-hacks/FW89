#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run a reader beside live disk programs and check the tick and write guard on either phone family."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from nuttx_nsh import Console, EMU, ROOT
from phone_smoke import SGOLD, SGOLD2, boardgen, emu, full, install, make_disk
from sgold_shell import FAULT, require, run, wait


def command(con, line, result, timeout=180):
    offset = len(con.text())
    answer = rf'(?:{result}|fs: FAIL)[^\r\n]*\r?\n'
    emu.serial_send(con.name, f'fw89 {line}\r'.encode())
    match = wait(con, answer, offset, timeout)
    text = match[0].strip()
    print(text, flush=True)
    require('FAIL' not in text and 'OK' in text, f'{line}: {text}')
    return text


def check(board, name, flash, spansion):
    device = f'siemens-{board}'
    if spansion:
        device += '+spansion'
    elif board == 'cf75':
        device += '+spansion-dyb'
    con = Console(name)
    try:
        run(*EMU, 'start', name, '--device', device, '--flash', flash, '--rw',
            '--serial', '--sim', 'none', '--battery', '4150')
        wait(con, r'fw89_main: ui 0\r?\n', timeout=150)
        require(re.search(rf'^board: {board} ', con.text(), re.M), f'expected {board}')
        if 'input: END held at start' in con.text():
            wait(con, 'input: END released', timeout=60)
        command(con, 'flash-refuse', r'flash-refuse: (?:OK|FAIL)')
        program = command(con, 'rww program', 'rww: program')
        if board == 'sk65':
            require(re.search(r' [1-9]\d* other,', program), 'no parallel reads across the dies')
        command(con, 'rww 2', 'rww: ops')
        require(not re.search(FAULT + r'|sgold: CFI ', con.text()), 'flash or system fault')
    finally:
        subprocess.run([*EMU, 'stop', name], cwd=ROOT, check=False, stdout=subprocess.DEVNULL)


def prepare_disk(board, flash):
    if board != 'sk65':
        make_disk(board, flash)
        return
    # Put the reference file in the last block of the first die. The writes reach
    # the second die, then a new reference there exercises its single partition.
    tree = flash.parent / 'data'
    tree.mkdir()
    block = bytes(range(256)) * 4096
    for i in range(13):
        (tree / f'pad{i:02d}.dat').write_bytes(block)
    (tree / 'pad99.dat').write_bytes(block[:192 * 1024])
    make_disk(board, flash, tree)


def check_regions(board, out, name, flash):
    """The guest must change the disk and leave every byte outside its writable runs alone."""
    before = flash.read_bytes()
    after = (ROOT / 'build/run' / name / 'flash.bin').read_bytes()
    require(len(after) == len(before), 'fullflash changed size')
    if board in SGOLD:
        layout = full.stock_volumes.map_name(board, full.stock_map(before))
        disk = boardgen.SGOLD_DISK[layout]
        # On a stock overlay first start also sets up the apps area.
        extra = [*boardgen.SGOLD_APPS[layout], boardgen.SGOLD_EXIT[layout]]
    else:
        info = json.loads((out / 'gen/flashmap.json').read_text())['flash']
        regions = {r['name']: (r['start'] - info['base'], r['start'] - info['base'] + r['size'])
                   for r in info['region']}
        disk = [regions['data']]
        extra = [regions['EXIT']]
    changed = [(a, b) for a, b in disk if before[a:b] != after[a:b]]
    require(changed, 'no changes on disk')
    if board == 'sk65':
        require(disk[-1] in changed, 'no changes on the second die')
    end = 0
    for a, b in sorted([*disk, *extra]):
        require(before[end:a] == after[end:a], f'unexpected flash change in {end:#x}..{a:#x}')
        end = b
    require(before[end:] == after[end:], f'unexpected flash change from {end:#x}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=(*SGOLD, *SGOLD2))
    parser.add_argument('--name')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--spansion', action='store_true', help='S75 or C81 with two Spansion dies')
    args = parser.parse_args()
    if args.spansion and args.board not in ('s75', 'c81'):
        parser.error('--spansion needs --board s75 or c81')
    var = f'FW89_FULLFLASH_{args.board.upper()}'
    if not os.environ.get(var):
        print(f'skipped {args.board}: {var} not set')
        return 77
    target = 'sgold-132x176' if args.board in SGOLD else args.board
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', target, '--debug')
    out = ROOT / 'build' / f'{target}-debug'
    name = args.name or f'{ROOT.name}-nor-program-{args.board}'
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='nor-program-') as tmp:
        flash = Path(tmp) / 'flash.bin'
        install(args.board, Path(os.environ[var]), out, flash)
        if args.board in SGOLD:
            prepare_disk(args.board, flash)
        check(args.board, name, flash, args.spansion)
        check_regions(args.board, out, name, flash)
    print(f'PASS {args.board}: program suspend, tick, flash guard and kept regions')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError, emu.EmuError) as exc:
        sys.exit(f'FAIL {exc}')
