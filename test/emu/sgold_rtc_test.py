#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The S66's time survives a restart (doc/hw/rtc.md): the installed application image on a copy of
the S66 fullflash. Settings > Date and time > Date sets 01.01.2030, the machine is reset (the
emulator keeps the RTC's registers, as the phone does with the battery in), and the next start
must find the clock running and read a counter on 2030-01-01. Judged by the phone's RTC line:
  rtc: 32 kHz clock <started|running>, time <ok|not-set|reset|none> <seconds>
  test/emu/sgold_rtc_test.py --board s66 --name N [--no-build]
"""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from sgold_shell import Console, EMU, ROOT, monitor, require, run, wait

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402

RTC = r'rtc: 32 kHz clock (started|running), time (\S+) (\d+)'
JAN_2030 = 1893456000
DAY = 86400


def press(name, con, key):
    before = len(con.text())
    monitor(name, f'sendkey {key} 100')
    wait(con, r'sgold: \w+ release', before)
    time.sleep(.3)


def exercise(name, flash):
    run(*EMU, 'start', name, '--device', 'siemens-s66', '--flash', flash, '--rw', '--serial',
        '--sim', 'none')
    con = Console(name)
    try:
        first = wait(con, RTC, timeout=90)
        print(f'first start: {first.group(0)}', flush=True)
        wait(con, 'input: END released', timeout=90)
        time.sleep(1)
        press(name, con, 'kp_enter')
        for _ in range(5):
            press(name, con, 'down')
        press(name, con, 'kp_enter')  # Settings
        for _ in range(2):
            press(name, con, 'down')
        press(name, con, 'kp_enter')  # Date and time
        press(name, con, 'kp_enter')  # Date
        for digit in '01012030':
            press(name, con, digit)
        press(name, con, 'kp_enter')
        time.sleep(1)
        before = len(con.text())
        monitor(name, 'system_reset')
        second = wait(con, RTC, before, timeout=90)
        print(f'after reset: {second.group(0)}', flush=True)
        seconds = int(second.group(3))
        require(second.group(1) == 'running', 'the oscillator was restarted after the reset')
        require(second.group(2) == 'ok', f'time state {second.group(2)} after the reset')
        require(JAN_2030 <= seconds < JAN_2030 + 2 * DAY,
                f'counter {seconds} after the reset, expected 2030-01-01')
    finally:
        subprocess.run([*EMU, 'stop', name], cwd=ROOT, stdout=subprocess.DEVNULL)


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
        flash = Path(tmp) / f'{args.name}.bin'
        package('s66', base, image, flash)
        exercise(args.name, flash)
    print('PASS S66 time set in Settings survives a reset')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
