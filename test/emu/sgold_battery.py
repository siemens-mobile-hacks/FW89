#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The SGOLD phones' battery protection in the emulator (doc/powerd.md, "SGOLD battery
protection"). Runs the full image on a disposable copy of the phone's stock
(FW89_FULLFLASH_<PHONE>) and moves the emulator's battery voltage and charger. The voltages below are
the phone's readings: each phone's calibration differs, so the emulator's voltage is scaled by the
first reading at its default 3800 mV.

  1. 3800 mV: no alert.
  2. 3630 mV: "alert low" once.
  3. 3100 mV: "alert empty" (the floor, at any load); a charger in time cancels the switch-off.
  4. Unplugged at 3300 mV: empty again once the screen has been dark for 30 s, then the phone
     switches itself off: PMIC POWER = 14, or, where the board's stock was never traced doing that
     (tools/boardgen/r65_stock.py R65_POWEROFF), the PMIC's watchdog: there the test checks only
     the log's "power: off".
"""
import argparse
import os
from pathlib import Path
import re
import sys
import tempfile
import time

from sgold_shell import Console, EMU, FAULT, ROOT, monitor, require, run, wait

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(ROOT / 'tools/boardgen'))
import emu  # noqa: E402
from r65_stock import R65_CHARGE_ENABLED, R65_POWEROFF  # noqa: E402

PHONES = R65_CHARGE_ENABLED
CHARGER = '/machine/peripheral/PMIC'
BATTERY = '/machine/peripheral/BATTERY'
DEFAULT_MV = 3800  # the emulator's battery
LOW, EMPTY = r'powerd: alert low percent=\d+ mv=(\d+)\s', r'powerd: alert empty percent=\d+ mv=(\d+)\s'
OFF = re.compile(r'\[PMIC\] WRITE\[1\] 0E: 14')


def exercise(name, flash, phone):
    con = Console(name)
    run(*EMU, 'start', name, '--device', 'siemens-' + phone, '--flash', flash, '--rw', '--serial',
        '--sim', 'none', '--trace-io', 'PMIC')
    try:
        first = int(wait(con, r'powerd: S66 battery mv=(\d+)\s', timeout=150).group(1))

        def battery(mv):
            monitor(name, f'qom-set {BATTERY} voltage {mv * DEFAULT_MV // first}')

        battery(DEFAULT_MV)
        emu.phone_sleep(name, 14)
        require('powerd: alert' not in con.text(), 'an alert at the default voltage')

        start = len(con.text())
        battery(3630)
        print('low at', wait(con, LOW, start, timeout=40).group(1), 'mV', flush=True)

        start = len(con.text())
        battery(3100)
        print('empty at', wait(con, EMPTY, start, timeout=60).group(1), 'mV', flush=True)
        require(len(re.findall(LOW, con.text())) == 1, 'low came more than once')
        start = len(con.text())
        monitor(name, f'qom-set {CHARGER} charger true')
        wait(con, r'powerd: charge state=active', start, timeout=20)
        emu.phone_sleep(name, 18)
        require('powerd: sync' not in con.text(), 'switched off with a charger in')
        print('charger: the switch-off cancelled', flush=True)

        start = len(con.text())
        battery(3300)
        monitor(name, f'qom-set {CHARGER} charger false')
        print('empty in the dark at', wait(con, EMPTY, start, timeout=150).group(1), 'mV', flush=True)
        # The power goes before the console's last lines are out, so the PMIC's trace decides.
        if phone in R65_POWEROFF:
            deadline = time.monotonic() + 240
            trace = con.log.parent / 'trace.log'
            while not OFF.search(trace.read_text(errors='replace')):
                require(time.monotonic() < deadline, 'no POWER = 14 in the PMIC trace')
                time.sleep(.3)
        else:
            wait(con, r'power: off\s', start, timeout=40)
            print('switched off by the watchdog only', flush=True)
        require(not re.search(FAULT, con.text()), 'guest fault')
        print(f'PASS {phone.upper()} battery: low, empty, cancelled by the charger, switched off')
    finally:
        run(*EMU, 'stop', name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--phone', choices=PHONES, default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176')
    if not os.environ.get('FW89_FULLFLASH_' + args.phone.upper()):
        print(f'skipped: FW89_FULLFLASH_{args.phone.upper()} not set')
        sys.exit(77)
    base = Path(os.environ['FW89_FULLFLASH_' + args.phone.upper()]).read_bytes()
    image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / 'test.bin'
        package(args.phone, base, image, flash)
        exercise(args.name, flash, args.phone)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc}')
