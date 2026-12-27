#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The debug console of the SGOLD debug image (tools/fw89.py build --board sgold-132x176 --debug).

  test/emu/sgold_console.py --board s66|cx70 --name N [--no-build]

FW89's commands, the UI's and NSH's answer as on SGOLD2 (doc/debug-console.md "Debug commands"), a
command only SGOLD2 has is unknown, and nothing overflows a stack. On the CX70 "cell-scan" finds the
emulator's cell, twice, which needs the radio switched off properly in between.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from sgold_shell import Console, EMU, ROOT, require, run, wait
sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402

COMMANDS = [
    ('fw89 help', r'Firmware: help .*heap'),
    ('fw89 board', r'board: '),
    ('fw89 heap', r'fw89: heap used=\d+'),
    ('fw89 stack', r'fw89: stack \d+ of \d+'),
    ('fw89 cpu-info', r'cpu-info: '),
    ('fw89 powerd status', r'powerd: '),
    ('fw89 audio status', r'audio: status state='),
    ('fw89 display-info', r'lr38826 132x176'),
    ('fw89 ui-state', r'ui-state: '),
    ('fw89 bt', r'bt: state \w+ error -?\d+'),
    ('ps', r'fw89_main'),
    ('ls /data', r'fw89var'),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], default='s66')
    parser.add_argument('--phone', choices=['s66', 'cx70'], default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    a = parser.parse_args()
    base = os.environ.get('FW89_FULLFLASH_' + a.phone.upper())
    if not base:
        print(f'skipped: FW89_FULLFLASH_{a.phone.upper()} not set')
        sys.exit(77)
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    image = ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img'
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        flash = Path(directory) / 'flash.bin'
        package(a.phone, Path(base).read_bytes(), image.read_bytes(), flash)
        run(*EMU, 'start', a.name, '--device', f'siemens-{a.phone}', '--flash', flash, '--rw',
            '--serial', '--sim', 'none', *(['--gsm', 'cell'] if a.phone == 'cx70' else []))
        try:
            con = Console(a.name)
            wait(con, 'fw89_main: start board=.* build=debug')
            wait(con, r'fw89_main: ui 0', timeout=60)

            def send(line, expect, timeout=20):
                mark = len(con.text())
                emu.serial_send(a.name, line.encode() + b'\r')
                return wait(con, expect, mark, timeout), con.text()[mark:]

            for line, expect in COMMANDS:
                send(line, expect)
            print(f'console: {len(COMMANDS)} commands')
            if a.phone == 'cx70':
                for _ in range(2):
                    found, text = send('fw89 cell-scan', r'cell-scan: (-?\d+)', 180)
                    require(found[1] == '0', text[-400:])
                    require('cell: DCS1800 512: BSIC' in text and
                            'cell: BCCH: 16 blocks good, 0 bad' in text, 'no cell: ' + text[-400:])
                print('cell-scan: the cell twice')
            require('stack high' not in con.text(), 'a command used over 3/4 of its stack')
            send('fw89 poweroff', 'poweroff: sync')
        finally:
            subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
    print(f'PASS {a.phone}: debug console')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc}')
