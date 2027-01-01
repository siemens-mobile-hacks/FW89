#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The S66's time survives a restart (doc/hw/rtc.md): the installed application image on a copy of
the S66 fullflash, or with --ram the cable image RAM-booted on a copy of the stock fullflash.
Settings > Date and time > Date sets 01.01.2030, the machine is reset (the emulator keeps the
RTC's registers, as the phone does with the battery in; a RAM image is booted again over the
cable), and the next start must find the clock running and read a counter on 2030-01-01. Judged
by the phone's RTC line:
  rtc: 32 kHz clock <started|running>, time <ok|not-set|reset|none> <seconds>
The installed image then loses its clock, as with the battery out, and is reset: it must go on from
dmesg.log's last write, in 2030, and the start after that still finds that time, never set.
  test/emu/sgold_rtc_test.py --board s66 --name N [--no-build] [--ram]
"""

import argparse
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

from sgold_shell import Console, EMU, ROOT, command, monitor, require, run, wait

sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

RTC = r'rtc: 32 kHz clock (started|running), time (\S+) (\d+)(?=\s)'
UI_UP = 'fw89_main: ui 0|PANIC|Assertion failed'
JAN_2030 = 1893456000
DAY = 86400
SCU_RTCIF, RTC_CTRL, RTC_CON = 0xF4400064, 0xF4700010, 0xF4700014


def press(name, con, key):
    before = len(con.text())
    monitor(name, f'sendkey {key} 100')
    wait(con, r'sgold: \w+ release', before)
    emu.phone_sleep(name, 1)


def ram_boot(name, payload):
    from ramboot_test import boot
    errors = []
    boot(name, payload, 921600, UI_UP, 180, errors)
    require(not errors, str(errors))
    emu.phone_sleep(name, 2)


def lose_clock(name):
    """Stops the RTC and its oscillator through the emulator's gdb server, and resets the phone before it
    runs again. The emulator's RTC always starts with the host's time, so a cold start can't do it."""
    path = ROOT / 'build/run' / name / 'gdb.sock'
    path.unlink(missing_ok=True)
    monitor(name, f'gdbserver unix:{path},server=on,wait=off')
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(60)
        sock.connect(str(path))

        def ask(text):
            sock.sendall(b'$%s#%02x' % (text.encode(), sum(text.encode()) & 0xFF))
            data = b''
            while not (reply := re.search(rb'\$([^#]*)#..', data)):
                chunk = sock.recv(4096)
                require(chunk, f'the gdb server closed at {text}')
                data += chunk
            sock.sendall(b'+')
            return reply[1].decode()

        ask('?')
        require(ask('Qqemu.PhyMemMode:1') == 'OK', 'no physical memory mode')
        for addr, value in ((SCU_RTCIF, 0xAA), (RTC_CON, 0), (RTC_CTRL, 0)):
            require(ask(f'M{addr:x},4:{value.to_bytes(4, "little").hex()}') == 'OK', f'no write to {addr:#x}')
        require(ask(f'm{RTC_CTRL:x},4') == '00000000', 'the oscillator still runs')
        monitor(name, 'system_reset')
        ask('Qqemu.PhyMemMode:0')
        ask('D')
    monitor(name, 'gdbserver none')
    monitor(name, 'cont')


def battery_out(name, con, before):
    wait(con, 'fw89_main: ui 0', before, timeout=90)
    command(con, 'logs flush', r'logs: flush 0')
    before = len(con.text())
    lose_clock(name)
    lost = wait(con, RTC, before, timeout=90)
    print(f'after reset without its clock: {lost.group(0)}', flush=True)
    require(lost.group(2) == 'reset', f'time state {lost.group(2)} after the clock was lost')
    wait(con, "rtc: the time was lost, on from the log's last write", before, timeout=90)
    wait(con, 'fw89_main: ui 0', before, timeout=90)
    before = len(con.text())
    monitor(name, 'system_reset')
    kept = wait(con, RTC, before, timeout=90)
    print(f'after reset with the time from the log: {kept.group(0)}', flush=True)
    require(kept.group(2) == 'not-set', f'time state {kept.group(2)}, the restored time is only a guess')
    require(JAN_2030 <= int(kept.group(3)) < JAN_2030 + 2 * DAY,
            f"counter {kept.group(3)}, expected the log's last write on 2030-01-01")


def exercise(name, flash, payload=None):
    run(*EMU, 'start', name, '--device', 'siemens-s66', '--flash', flash, '--rw', '--serial',
        '--sim', 'none', *(['--wait-serial'] if payload else []))
    con = Console(name)
    try:
        if payload:
            ram_boot(name, payload)
        first = wait(con, RTC, timeout=90)
        print(f'first start: {first.group(0)}', flush=True)
        if not payload:
            wait(con, 'input: END released', timeout=90)
            wait(con, 'fw89_main: ui 0', timeout=90)
        emu.phone_sleep(name, 3)
        press(name, con, 'kp_enter')
        emu.phone_sleep(name, 2)  # the menu ignores # until its apps are listed
        press(name, con, 'kp_divide')  # the menu's last item, Settings
        press(name, con, '5' if payload else '9')  # Date and time
        press(name, con, 'down')  # below Automatic
        press(name, con, 'kp_enter')  # Date
        for digit in '01012030':
            press(name, con, digit)
        press(name, con, 'kp_enter')
        emu.phone_sleep(name, 1)
        before = len(con.text())
        monitor(name, 'system_reset')
        if payload:
            ram_boot(name, payload)
        second = wait(con, RTC, before, timeout=90)
        print(f'after reset: {second.group(0)}', flush=True)
        seconds = int(second.group(3))
        require(second.group(1) == 'running', 'the oscillator was restarted after the reset')
        require(second.group(2) == 'ok', f'time state {second.group(2)} after the reset')
        require(JAN_2030 <= seconds < JAN_2030 + 2 * DAY,
                f'counter {seconds} after the reset, expected 2030-01-01')
        if not payload:
            battery_out(name, con, before)
    finally:
        subprocess.run([*EMU, 'stop', name], cwd=ROOT, stdout=subprocess.DEVNULL)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', choices=['s66'], required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--ram', action='store_true')
    args = parser.parse_args()
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold',
            *(['--ram'] if args.ram else []))
    base = Path(os.environ['FW89_FULLFLASH_S66'])
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as tmp:
        flash = Path(tmp) / f'{args.name}.bin'
        if args.ram:
            shutil.copyfile(base, flash)
            exercise(args.name, flash, ROOT / 'build/sgold-ram/fw89-s66.bin')
        else:
            image = (ROOT / 'build/sgold/fw89-sgold.img').read_bytes()
            package('s66', base.read_bytes(), image, flash)
            exercise(args.name, flash)
    print(f'PASS S66 {"RAM boot " if args.ram else ""}time set in Settings survives a reset')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(f'FAIL {exc}')
