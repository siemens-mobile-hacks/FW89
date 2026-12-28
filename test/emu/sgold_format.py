#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise S66 on-screen setup and Settings on private emulator copies.

--unread takes the S66 for a phone no board knows (its stock's model renamed), whose battery FW89 can't
read: the questions must ask for a full charge and then go on, and the UI must show no level."""
import argparse
from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import sys
import tempfile
import time

from PIL import Image

from sgold_full import (Console, EMU, REGIONS, ROOT, SCREENS, but_exit, monitor, package, require, run,
                        switched_off, wait)
from sgold_storage import RANGES, exercise
from erase_drives_test import put_above
from tools.sgold.layout_plan import MAX_BLOCKS
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

PROMPT = 'ui: storage settings.drive_'
MODEL_AT = 0x210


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


def confirm(con, key, turn=None, times=0):
    """Next, the sizes (D154) TIMES places to one side, Next, and OK, which must not erase."""
    offset = len(con.text())
    key('kp_enter')
    wait(con, PROMPT + 'sizes', offset)
    for _ in range(times):
        key(turn)
    offset = len(con.text())
    key('kp_enter')
    wait(con, PROMPT + 'confirm', offset)
    key('kp_enter')  # No repeated click or ordinary OK key can authorize this.
    require(PROMPT + 'wait' not in con.text(), 'erased without explicit confirmation')


def format_drive(con, key, sectors=len(MAX_BLOCKS)):
    key('kp_divide')  # #
    wait(con, PROMPT + 'wait')
    wait(con, 'ui: storage format -?\\d+', timeout=180)
    require('ui: storage format 0' in con.text(), con.text()[-500:])
    wait(con, PROMPT + 'done')
    emu.phone_sleep(con.name, 1)  # a key from before the screen is drawn answers nothing
    require(con.text().count(f'sgold: format verified {sectors} sectors') == 1,
            'firmware failed to verify new filesystem')
    key('f2')
    switched_off(con.name)


def via_settings(name, flash, turn=None, times=0, sectors=len(MAX_BLOCKS)):
    with boot(name, flash) as (con, key):
        wait(con, 'fw89_main: ui 0')
        home = con.log.parent / 'home.png'
        end = emu.PhoneDeadline(name, 15)
        # An empty drive's Home says that there is no music: only the stock drives' is known.
        while turn != 'left':
            run(*EMU, 'shot', name, home)
            with Image.open(home) as shot:
                pixels = shot.convert('RGB').crop(REGIONS['home'])
            if hashlib.sha256(pixels.tobytes()).hexdigest() == SCREENS['home']:
                break
            require(not end.expired(), f'Home not ready, see {home}')
            time.sleep(.3)
        if turn == 'left':
            wait(con, 'input: END released')
            emu.phone_sleep(name, 10)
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
        confirm(con, key, turn, times)
        format_drive(con, key, sectors)
        return con.text()


def unread(name, base, image, directory):
    """Setup's erase and Drive sizes on a phone whose battery can't be read."""
    data = bytearray(base)
    data[MODEL_AT:MODEL_AT + 8] = b'X66'.ljust(8, b'\0')
    flash = directory / 'unread.bin'
    package('generic', bytes(data), image, flash)
    data = bytearray(flash.read_bytes())
    for start, end in RANGES:
        data[start:end] = b'\xff' * (end - start)
    flash.write_bytes(data)
    with boot(name, flash) as (con, key):
        require('board: detected-generic' in con.text(), 'the phone was recognised')
        open_setup(con)
        confirm(con, key)
        require(PROMPT + 'confirm_charge' in con.text(), 'the question names no full charge')
        format_drive(con, key)
    resize(name, flash, 'right', 2, len(MAX_BLOCKS) - 32, 'settings.resize_confirm_charge', 0)
    with boot(name, flash) as (con, key):
        wait(con, 'fw89_main: ui 0')
        emu.phone_sleep(name, 10)
        require('powerd: no battery reading' in con.text(), 'powerd reads the battery')
        run(*EMU, 'shot', name, con.log.parent / 'home.png')
        with Image.open(con.log.parent / 'home.png') as shot:
            corner = shot.convert('L').crop((shot.width - 24, 0, shot.width, 12))
        # The clock's corner of the status bar: no battery, no percentage.
        require(corner.getextrema()[1] < 128, 'the status bar shows a battery level')
    print('PASS a phone without a battery reading: erase and new sizes after a question for a full charge')


def resize(name, flash, turn, times, sectors, question='settings.resize_confirm',
           modules=2):
    """Settings > Storage > Drive sizes (D155), the row above Erase drives: the files stay."""
    with boot(name, flash) as (con, key):
        wait(con, 'fw89_main: ui 0')
        emu.phone_sleep(name, 10)
        offset = len(con.text())
        for code in ('kp_enter', 'kp_divide', '6', 'up', 'up', 'kp_enter'):
            key(code)
        wait(con, PROMPT + 'sizes', offset)
        for _ in range(times):
            key(turn)
        key('kp_enter')
        wait(con, f'ui: storage {question}\\b', offset)
        key('kp_divide')
        wait(con, r'ui: storage format -?\d+', offset, timeout=180)
        log = con.text()[offset:]
        require('ui: storage format 0' in log and 'sgold: resized from' in log, log[-500:])
        print(next(line for line in log.splitlines() if 'sgold: resized from' in line), flush=True)
        wait(con, 'ui: storage settings.resize_done', offset)
        emu.phone_sleep(name, 1)
        key('f2')
        switched_off(con.name)
    with boot(name, flash) as (con, key):
        wait(con, f'sgold: FW89 disk {sectors} sectors')
        wait(con, f'store: {modules} modules')
        wait(con, 'fw89_main: ui 0')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--unread', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176')
    base = Path(os.environ['FW89_FULLFLASH_S66']).read_bytes()
    image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        directory = Path(tmp)
        if args.unread:
            unread(args.name, base, image, directory)
            return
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
        require(but_exit(partial.read_bytes()) == but_exit(blank), 'changed flash on partial-layout cancel')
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
        require(but_exit(missing.read_bytes()) == but_exit(blank), 'setup cancel changed flash')
        # A missing volume need not contain erased NOR bytes.
        for start, end in RANGES:
            blank[start:end] = b'\x5a' * (end - start)
        missing.write_bytes(blank)
        with boot(args.name, missing) as (con, key):
            open_setup(con)
            confirm(con, key)
            format_drive(con, key)
        package('s66', base, image, missing, verify=True, after_run=True, pooled=True)
        # Two sizes up: 4 MiB of the disk become the apps area's, 32 sectors.
        smaller = len(MAX_BLOCKS) - 32
        via_settings(args.name, flash, 'right', 2, smaller)
        package('s66', base, image, flash, verify=True, after_run=True, pooled=True)
        # Two packages in the part the apps area gained, as if installed there.
        data = bytearray(flash.read_bytes())
        folder = ROOT / 'build/sgold-132x176'
        put_above(data, folder, folder / 'fw89-sgold-132x176.elf', 0xA1800000, 0x200000, 0x20000)
        flash.write_bytes(data)
        for phase in ('write', 'check', 'removed'):
            exercise(args.name, flash, directory, phase, pooled=smaller)
            package('s66', base, image, flash, verify=True, after_run=True, pooled=True)
        require('store: packed below a1800000' in via_settings(args.name, flash, 'left', 3),
                'the packages were not moved')
        with boot(args.name, flash) as (con, key):
            wait(con, f'sgold: FW89 disk {len(MAX_BLOCKS)} sectors')
            wait(con, r'store: 2 modules')
            wait(con, 'fw89_main: ui 0')
        full = len(MAX_BLOCKS)
        exercise(args.name, flash, directory, 'write', pooled=full)
        resize(args.name, flash, 'right', 2, smaller)
        resize(args.name, flash, 'left', 2, full)
        for phase in ('check', 'removed'):
            exercise(args.name, flash, directory, phase, pooled=full)
        package('s66', base, image, flash, verify=True, after_run=True, pooled=True)
    print('PASS S66 first boot, cancel, explicit erase, Settings, new sizes with the files kept and pooled cold-start persistence')


if __name__ == '__main__':
    main()
