#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the UART receiver over the emulator's serial bridge on a private flash copy."""
import argparse
import filecmp
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, ROOT / 'tools/emu/emu.py']


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--board', required=True, choices=('s66', 'el71', 's68', 's75', 'c81'))
    p.add_argument('--name', required=True)
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    if not a.no_build:
        subprocess.run(['sh', 'tools/uart_probe/build.sh'], cwd=ROOT, check=True)
    base = Path(os.environ['FW89_FULLFLASH_' + a.board.upper()]).resolve()
    folder = ROOT / 'build/run' / a.name
    for mode in ('single', 'fifo'):
        subprocess.run([*EMU, 'start', a.name, '--device', 'siemens-' + a.board, '--flash', base,
                        '--serial', '--wait-serial', '--rw', '--sim', 'none'], check=True)
        try:
            result = subprocess.run(['node', ROOT / 'tools/uart_probe/probe.mjs', '--board', a.board,
                                     '-d', folder / 'serial.pty', '--mode', mode, '--selftest',
                                     '--size', '1024', '--bursts', '0,32'], text=True,
                                    stdout=subprocess.PIPE, timeout=90)
            print(result.stdout, flush=True)
            result.check_returncode()
            rows = [json.loads(line) for line in result.stdout.splitlines() if line.startswith('{')]
            if {'selftest': 'passed'} not in rows or rows[-1] != {'completed': 10, 'failures': 0}:
                raise ValueError('Incomplete UART test')
        finally:
            subprocess.run([*EMU, 'stop', a.name], check=True)
        if not filecmp.cmp(base, folder / 'flash.bin', shallow=False):
            raise ValueError('UART probe changed the emulator flash copy')
        print(f'PASS {a.board} {mode} UART, flash unchanged')


if __name__ == '__main__':
    main()
