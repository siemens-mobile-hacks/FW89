#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""SGOLD backlight brightness, timeout fade and power-off in the PMIC trace (doc/hw/backlight.md
facts 10, 11; doc/hw/pmic-stock-writes.md). Runs the full image on a disposable copy of the
phone's stock (FW89_FULLFLASH_<PHONE>) on its emulator device; no screen goldens."""
import argparse
import os
from pathlib import Path
import re
import sys
import tempfile
import time

from sgold_full import switched_off
from sgold_shell import Console, EMU, FAULT, ROOT, command, monitor, require, run, wait

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

# display.c's levels 1..5 (backlight_pwm.h): the stocks' 0x50 scale, 0x40 at the top.
PWM = {1: 0x08, 2: 0x10, 3: 0x1C, 4: 0x28, 5: 0x40}
LIGHT = (0x07, 0x0C, 0x12, 0x13, 0x14)
WRITE = re.compile(r'\[\s*([\d.]+)\] \[PMIC\] WRITE\[1\] ([0-9A-F]{2}): ([0-9A-F]{2})')


def pmic(path):
    text = (path / 'trace.log').read_text(errors='replace')
    return [(float(t), int(r, 16), int(v, 16)) for t, r, v in WRITE.findall(text)]


def light(writes):
    """(register, value) of the light's own: telephony switches the SIM's supply (06, 0A) in between."""
    return [(r, v) for _, r, v in writes if r in LIGHT]


def exercise(name, flash, phone):
    con = Console(name)
    path = con.log.parent

    def press(key, ms=100):
        before = len(con.text())
        monitor(name, f'sendkey {key} {ms}')
        wait(con, r'sgold: \w+ release', before)
        time.sleep(.3)

    def level(key, expect):
        before = len(con.text())
        press(key)
        wait(con, rf'powerd: screen on level={expect}\b', before)

    run(*EMU, 'start', name, '--device', 'siemens-' + phone, '--flash', flash, '--rw', '--serial',
        '--sim', 'none', '--trace-io', 'PMIC', '--trace-time')
    try:
        wait(con, 'input: END released', timeout=120)
        wait(con, 'light: read 07=0d 12=40 13=40 14=20', timeout=60)
        emu.phone_sleep(name, 4)
        require('powerd: screen on level=5' in con.text(), 'not lit at the default level')
        if phone == 's66':
            ringer_start = len(pmic(path))
            command(con, 'crash-beep', r'crash-beep: 0')
        # Menu, Settings (the grid's last cell), Display (row 3); the brightness slider has the focus.
        press('kp_enter')
        press('kp_divide')
        press('down')
        press('down')
        press('kp_enter')
        mark = len(pmic(path))
        for n in (4, 3, 2, 1):
            level('left', n)
        for n in (2, 3, 4, 5):
            level('right', n)
        steps = light(pmic(path)[mark:])
        expected = [(reg, PWM[n]) for n in (4, 3, 2, 1, 2, 3, 4, 5) for reg in (0x12, 0x13)]
        require(steps == expected, f'brightness writes {steps}, expected {expected}')
        press('f4')
        # The timeout: dim at the 10 % step, a fade one step at a time, then off as the stock's.
        before = len(con.text())
        wait(con, 'powerd: screen dim', before, timeout=90)
        wait(con, 'powerd: screen off level=0', before, timeout=30)
        emu.phone_sleep(name, 1)
        fade = light(pmic(path))
        fade = fade[len(fade) - fade[::-1].index((0x12, 8)) - 1:]
        pwm = [v for r, v in fade if r == 0x12]
        # Off runs the whole sequence (ID, LIGHT_ENABLE), then the sinks and the step-up.
        require(fade[:2] == [(0x12, 8), (0x13, 8)] and pwm == list(range(8, -1, -1)) and
                fade[-4:] == [(0x0C, 0x06), (0x12, 0), (0x13, 0), (0x07, 0x09)],
                f'fade writes {fade}')
        before = len(con.text())
        press('down')
        wait(con, r'powerd: screen on level=5', before)
        mark = len(pmic(path))
        press('f4')  # End at home: the power dialog.
        press('kp_enter')
        switched_off(name)
        if phone == 's66':
            # The last write can still be buffered when the command returns.
            sound = [(r, v) for _, r, v in pmic(path)[ringer_start:] if r in (0x40, 0x42, 0x46)]
            require(sound[:5] == [(0x40, 0x39), (0x42, 4), (0x40, 0x2a), (0x42, 0), (0x40, 0x39)],
                    f'crash ringer route and restore: {sound[:5]}')
        writes = pmic(path)[mark:]
        require([(r, v) for _, r, v in writes if r == 0x0E] == [(0x0E, 0x14)] and
                writes[-1][1:] == (0x0E, 0x14), f'power-off writes {writes[-6:]}')
        require(not re.search(FAULT, con.text()), 'fault')
        print(f'PASS {phone.upper()} brightness levels, timeout fade and power-off')
    finally:
        run(*EMU, 'stop', name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--phone', choices=['s66', 's65'], default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold')
    if not os.environ.get('FW89_FULLFLASH_' + args.phone.upper()):
        print(f'skipped: FW89_FULLFLASH_{args.phone.upper()} not set')
        sys.exit(77)
    base = Path(os.environ['FW89_FULLFLASH_' + args.phone.upper()]).read_bytes()
    image = (ROOT / 'build/sgold/fw89-sgold.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / 'test.bin'
        package(args.phone, base, image, flash)
        exercise(args.name, flash, args.phone)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc}')
