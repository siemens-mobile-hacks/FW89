#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Shared bare flash launch and S66 cable diagnostics. See doc/spikes/sgold-bare.md."""
import argparse
import filecmp
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from bare_hello import EMU, ROOT, WINDOW_S, wadog_intervals
from ramboot_test import boot

IMAGE = ROOT / 'build/132x176-bare/fw89-132x176.img'
CABLE = ROOT / 'build/s66-ram/fw89-bare.bin'
# HWID, clock, SDRAM, expected NOR and bootcore on the emulator's stock profiles.
PROFILES = {
    's66': (333, 104, 8, '1a00', '0089:880d 32M cs2 none', 'BC65 0200'),
    's75': (400, 208, 16, '1b00', '0089:880d 32M cs2 0089:881c 32M', 'BC75 0202'),
    's68': (404, 208, 16, '1b00', '0020:8819 64M cs2 none', 'BC85 0300'),
}


def run(*cmd, **kw):
    subprocess.run(cmd, check=True, cwd=ROOT, **kw)


def exercise(board, name, flash, payload=None, reject=None):
    path = ROOT / 'build/run' / name
    device = 's65' if reject == 'straps' else board
    pattern = {'straps': 'Invalid HW: no board matches', 'crc': 'imgcheck: a stopped:',
               None: r'HB 60\r?\n'}[reject]
    run(*EMU, 'start', name, '--device', f'siemens-{device}', '--flash', flash, '--serial',
        '--rw', '--sim', 'none', '--trace-io', 'GPIO', '--trace-time',
        *(['--wait-serial'] if payload else []))
    try:
        if payload:
            failures = []
            boot(name, payload, 115200, pattern, 240, failures)
            if failures:
                raise ValueError('; '.join(failures))
        else:
            run(*EMU, 'wait', name, '--serial', pattern, '--timeout', '240')
    finally:
        run(*EMU, 'stop', name)
    if not filecmp.cmp(flash, path / 'flash.bin', shallow=False):
        raise ValueError('flash changed while running')
    log = (path / 'serial.log').read_text(errors='replace')
    if reject:
        if not re.search(pattern, log) or 'SDRAM OK' in log or 'HB 1\n' in log:
            raise ValueError(f'unexpected {reject} rejection: {log[-320:]}')
        print(f'PASS {board}: rejected {reject}')
        return
    hwid, clock, mib, chip, dies, bc = PROFILES[board]
    if payload:
        clock = 26
        for stage in ('a', 'b'):
            if f'imgcheck: {stage} ok,' not in log:
                raise ValueError(f'no CRC pass {stage}')
    expected = [f'board={board} hwid={hwid} cpu={clock} sdram={mib}', f'chip {chip} rev ',
                f'flash cs0 {dies} cs3 none', f'bootcore {bc}']
    lines = log.splitlines()
    check = [f'SDRAM OK {mib - bool(payload)}'] + [f'HB {i}' for i in range(1, 61)]
    if (not all(part in log for part in expected) or log.count('board=') != 1 or
            check[0] not in lines or lines[lines.index(check[0]):][:61] != check or
            'WARN' in log or 'FAIL' in log):
        raise ValueError(f'unexpected diagnostic: {log[:500]}')
    intervals = wadog_intervals((path / 'trace.log').read_text(errors='replace'))
    if (len(intervals) < 59 or min(intervals) < WINDOW_S[0] or max(intervals) > WINDOW_S[1]):
        raise ValueError(f'invalid PM_WADOG edges: {intervals}')
    print(f'PASS {board}: {expected[0]} HB 60, max watchdog interval {max(intervals):.3f} s')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=PROFILES, required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    board = args.board
    base = Path(os.environ['FW89_FULLFLASH_' + board.upper()]).resolve()
    if not args.no_build:
        run('os/bare/build.sh', '132x176-bare')
        if board == 's66':
            run('os/bare/build.sh', '--ram', 's66', env=dict(os.environ, FW89_BARE_HEARTBEATS='0'))
    print(f'image: {hashlib.sha256(IMAGE.read_bytes()).hexdigest()}')
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='sgold-bare-') as temp:
        flash = Path(temp) / 'flash.bin'
        package = [sys.executable, 'tools/sgold/package.py', '--board', board, '--base', base,
                   '--image', IMAGE, '--out', flash]
        run(*package)
        exercise(board, args.name, flash)
        run(*package, '--verify')
        if board == 's66':
            exercise(board, args.name + '-wrong', flash, reject='straps')
            stock = Path(temp) / 'stock.bin'
            shutil.copyfile(base, stock)
            exercise(board, args.name + '-cable', stock, CABLE)
            bad = Path(temp) / CABLE.name
            image = bytearray(CABLE.read_bytes())
            image[0x24] ^= 1  # padding after the BSP header, included in the first page's CRC
            bad.write_bytes(image)
            exercise(board, args.name + '-crc', stock, bad, 'crc')


if __name__ == '__main__':
    try:
        main()
    except (OSError, subprocess.CalledProcessError, ValueError) as e:
        sys.exit(f'FAIL {e}')
