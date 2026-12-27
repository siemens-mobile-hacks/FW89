#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FW89 starts the SGOLD phones' Bluetooth controller as their stocks do (doc/hw/bluetooth-stock.md,
"BlueMoon start"), on a copy of the S66 fullflash with the debug image in it.

The emulator has no BlueMoon: tools/emu/bluemoon_peer.py plays it, with btvirt as its radio. The test
switches Bluetooth on and off on the console and compares the writes to USART1, its pins, CLK32 and the
PMIC, and the commands, with the list that tools/re/stock_bluetooth.py --check compares the stocks
with. In between the controller sleeps, calls the phone once, sleeps again and is woken by the phone for the
switch-off, also compared with the stocks (--check --sleep). Then a controller that stays silent, refuses its settings or never restarts: five tries, an
error, and it starts once it answers.

  test/emu/sgold_bluetooth.py --board s66 --name N [--no-build]
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from sgold_shell import command, Console, EMU, FAULT, ROOT, require, run, wait

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path[:0] = [str(ROOT / 'tools/emu'), str(ROOT / 'tools/re')]
from bluemoon_peer import BlueMoon, event, phone_wire  # noqa: E402
from bt_peer import inquire, peer  # noqa: E402
import stock_bluetooth  # noqa: E402

FAULTS = {'silent': {'mute': True}, 'unanswered': {'drop': {0xfc1e}}, 'refused': {'refuse': {0xfc1e: 1}},
          'no event': {'quiet': {0xfc1f}}, 'no restart': {'quiet': {0xfc11}}}


def bt(con, what, expect):
    start = len(con.text())
    command(con, f'bt {what}', r'bt: (OK|FAIL)', 60)
    text = con.text()[start:]
    require(re.search(expect, text), f'bt {what}: {text[-600:]}')
    require(not re.search(FAULT, con.text()), con.text()[-400:])


def asleep(chip, times, seconds=60):
    end = time.monotonic() + seconds
    while not (chip.asleep and chip.sleeps >= times):
        require(time.monotonic() < end, f'the controller slept {chip.sleeps} times, not {times}')
        time.sleep(.1)


def exercise(name, flash, phone):
    trace = ROOT / 'build/run' / name / 'trace.log'
    with tempfile.TemporaryDirectory(prefix='fw89-bm-') as tmp, \
            peer(Path(tmp) / 'air', nap_pin='1234') as (radio, address), \
            BlueMoon(Path(tmp) / 'usart1', trace, radio=radio) as chip:
        chip.wake_phone = phone_wire(name)
        run(*EMU, 'start', name, '--device', 'siemens-' + phone, '--flash', flash, '--rw', '--serial', '--sim',
            'none', '--gsm', 'off', '--trace-io', 'PMIC,USART1,GPIO,CGU', '--trace-time', '--bt-serial', chip.path)
        con = Console(name)
        try:
            wait(con, 'fw89_main: ui 0', timeout=120)
            require(not chip.packets, 'the controller was used before Bluetooth was on')
            boot = trace.read_text(errors='replace')
            require(re.search(r'WRITE\[1\] 58: 02', boot) and 'WRITE[1] 58: 06' not in boot and
                    re.findall(r'F43000C4: (\w+)', boot)[-1:] == ['00000500'], 'not held in reset at the start')
            bt(con, 'on', r'bt: state ready error 0')
            seen = dict(inquire(radio))
            require('FW89 ' + phone.upper() in seen.values(), f'visible: {sorted(seen.values())}')
            asleep(chip, 1)
            chip.send(event(*stock_bluetooth.CALL))
            asleep(chip, 2)
            bt(con, 'off', r'bt: state off error 0')
            time.sleep(1)
            require(not chip.early, f'{len(chip.early)} packets for a sleeping controller')
            wait(con, r'bt: controller slept=\d+ called=1 missed=0 woken=[1-9]\d* retries=\d+ refusals=0\r?\n', timeout=5)
            # The card's bridge runs on CLK32 too, and the emulator has no card slot: its detect line calls
            # without end, and the driver keeps the bridge awake. The SK65 has no card.
            shared = phone != 'sk65'
            steps = stock_bluetooth.writes(trace.read_text(errors='replace'), shared)
            commands = [stock_bluetooth.command(p) for _, p in chip.packets if p[0] == 1]
            problems = stock_bluetooth.check(steps, commands, fw89=True, clock_shared=shared) + \
                stock_bluetooth.check_sleep(steps, commands, phone, fw89=True)
            require(not problems, '; '.join(problems))
            print('PASS start, sleep, both wakes and stop as the stocks')
            for fault, how in FAULTS.items():
                for key, value in how.items():
                    setattr(chip, key, value)
                before = con.text().count('bt: reset released')
                bt(con, 'on', r'bt: state error error -\d+')
                tries = con.text().count('bt: reset released') - before
                require(tries == 5, f'{fault}: {tries} tries')
                for key, value in how.items():
                    setattr(chip, key, type(value)())
                bt(con, 'on', r'bt: state ready error 0')
                bt(con, 'off', r'bt: state off error 0')
                print(f'PASS {fault}: five tries, an error, a start after it')
        finally:
            run(*EMU, 'stop', name)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--phone', choices=['s66', 's65', 'sp65', 'cx75', 'm75', 'sk65'], default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    fullflash = os.environ.get('FW89_FULLFLASH_' + args.phone.upper())
    if not fullflash:
        print(f'skipped: FW89_FULLFLASH_{args.phone.upper()} not set')
        sys.exit(77)
    base = Path(fullflash).read_bytes()
    image = (ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / 'test.bin'
        package(args.phone, base, image, flash)
        exercise(args.name, flash, args.phone)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
