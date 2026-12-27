#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""RAM-boot the SGOLD full image on a copy of an S65 fullflash: the S65 is detected as itself, has
the card driver of the display bridge and, with nothing in the slot, no card."""
import argparse
import os
import re
import shutil
import sys
from pathlib import Path

from sgold_shell import Console, EMU, ROOT, require, run
from ramboot_test import boot
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s65'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--ram')
    work = ROOT / 'build/run' / f'{args.name}-input'
    work.mkdir(parents=True, exist_ok=True)
    flash = work / 'flash.bin'
    shutil.copyfile(os.environ['FW89_FULLFLASH_S65'], flash)
    run(*EMU, 'start', args.name, '--device', 'siemens-s65', '--flash', flash, '--rw', '--serial',
        '--sim', 'none', '--wait-serial')
    try:
        con = Console(args.name)
        errors = []
        boot(args.name, ROOT / 'build/sgold-132x176-ram/fw89-s66.bin', 921600,
             'fw89_main: ui 0|PANIC|Assertion failed', 180, errors)
        require(not errors, str(errors))
        emu.phone_sleep(args.name, 3)
        log = con.text()
        require(re.search(r'board=s65 hwid=323 cpu=\d+ os=nuttx ram-boot \(full', log),
                'the S65 was not detected')
        for marker in ('storaged: no card answered', 'fw89_main: ui 0'):
            require(marker in log, f'missing {marker}')
        require('read-only' not in log, 'the card is read-only')
        require(not re.search(r'PANIC|Assertion failed', log), 'crash')
    finally:
        run(*EMU, 'stop', args.name)
    print('PASS S65 RAM boot: detected as the S65, card driver present, no card')


if __name__ == '__main__':
    main()
