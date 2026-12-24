#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise S66 on-screen setup and Settings on private emulator copies."""
import argparse
from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import sys
import tempfile
import time

from PIL import Image

from sgold_full import (Console, EMU, REGIONS, ROOT, SCREENS, monitor, package, require, run,
                        switched_off, wait)
from sgold_storage import RANGES, exercise
from tools.sgold.layout_plan import MAX_BLOCKS
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

PROMPT = 'ui: storage settings.drive_'


@contextmanager
def boot(name, flash):
    con = Console(name)
    run(*EMU, 'start', name, '--device', 'siemens-s66', '--flash', flash, '--rw', '--serial',
        '--sim', 'none')

    def key(code):
        offset = len(con.text())
        monitor(name, f'sendkey {code} 100')
        # The last key switches the phone off, perhaps before its release is logged.
        wait(con, r'sgold: \w+ release|power: off', offset)
        time.sleep(.2)

    try:
        wait(con, 'input: END released')
        yield con, key
    finally:
        run(*EMU, 'stop', name)
    flash.write_bytes((con.log.parent / 'flash.bin').read_bytes())


def open_setup(con):
    wait(con, PROMPT + 'missing')
    require('fw89_main: javad' not in con.text() and 'fw89_main: mediad' not in con.text(),
            'storage clients started during setup')


def confirm(con, key):
    offset = len(con.text())
    key('kp_enter')
    wait(con, PROMPT + 'confirm', offset)
    key('kp_enter')  # No repeated click or ordinary OK key can authorize this.
    require(PROMPT + 'wait' not in con.text(), 'erased without explicit confirmation')


def format_drive(con, key):
    key('kp_divide')  # #
    wait(con, PROMPT + 'wait')
    wait(con, 'ui: storage format -?\\d+', timeout=180)
    require('ui: storage format 0' in con.text(), con.text()[-500:])
    wait(con, PROMPT + 'done')
    require(con.text().count(f'sgold: format verified {len(MAX_BLOCKS)} sectors') == 1,
            'firmware failed to verify new filesystem')
    key('f2')
    switched_off(con.name)


def via_settings(name, flash):
    with boot(name, flash) as (con, key):
        wait(con, 'fw89_main: ui 0')
        home = con.log.parent / 'home.png'
        end = emu.PhoneDeadline(name, 15)
        while True:
            run(*EMU, 'shot', name, home)
            with Image.open(home) as shot:
                pixels = shot.convert('RGB').crop(REGIONS['home'])
            if hashlib.sha256(pixels.tobytes()).hexdigest() == SCREENS['home']:
                break
            require(not end.expired(), f'Home not ready, see {home}')
            time.sleep(.3)
        # Menu, # Settings (the last item), 6 Storage, Up to its last row (erase_drives_test.py).
        for code in ('kp_enter', 'kp_divide', '6', 'up', 'kp_enter'):
            key(code)
        wait(con, PROMPT + 'replace')
        confirm(con, key)
        key('f2')
        wait(con, 'ui: storage cancelled')
        offset = len(con.text())
        key('kp_enter')
        wait(con, PROMPT + 'replace', offset)
        confirm(con, key)
        format_drive(con, key)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176')
    base = Path(os.environ['FW89_FULLFLASH_S66']).read_bytes()
    image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        directory = Path(tmp)
        flash = directory / 'installed.bin'
        package('s66', base, image, flash)
        blank = bytearray(flash.read_bytes())
        # Partial stock layout must be distinguished from entirely missing media.
        start, end = RANGES[1]
        blank[start:end] = b'\xff' * (end - start)
        partial = directory / 'partial.bin'
        partial.write_bytes(blank)
        with boot(args.name, partial) as (con, key):
            wait(con, PROMPT + 'damaged')
            require('fw89_main: mediad' not in con.text(), 'media opened a partial layout')
            confirm(con, key)
            key('f2')
            switched_off(con.name)
        require(partial.read_bytes() == blank, 'changed flash on partial-layout cancel')
        for start, end in RANGES:
            blank[start:end] = b'\xff' * (end - start)
        missing = directory / 'missing.bin'
        missing.write_bytes(blank)
        with boot(args.name, missing) as (con, key):
            open_setup(con)
            # The light goes off as usual, and the key that brings it back answers nothing.
            wait(con, r'powerd: screen off', timeout=60)
            offset = len(con.text())
            key('kp_enter')
            wait(con, r'powerd: screen on', offset)
            emu.phone_sleep(con.name, 1)
            require(PROMPT + 'confirm' not in con.text(), 'a key on the dark screen answered')
            confirm(con, key)
            key('f2')
            switched_off(con.name)
        require(missing.read_bytes() == blank, 'setup cancel changed flash')
        # A missing volume need not contain erased NOR bytes.
        for start, end in RANGES:
            blank[start:end] = b'\x5a' * (end - start)
        missing.write_bytes(blank)
        with boot(args.name, missing) as (con, key):
            open_setup(con)
            confirm(con, key)
            format_drive(con, key)
        package('s66', base, image, missing, verify=True, after_run=True, pooled=True)
        via_settings(args.name, flash)
        package('s66', base, image, flash, verify=True, after_run=True, pooled=True)
        for phase in ('write', 'check', 'removed'):
            exercise(args.name, flash, directory, phase, pooled=True)
            package('s66', base, image, flash, verify=True, after_run=True, pooled=True)
    print('PASS S66 first boot, cancel, explicit erase, Settings and pooled cold-start persistence')


if __name__ == '__main__':
    main()
