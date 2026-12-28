#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Automatic time: the local Osmocom network's MM INFORMATION sets the clock and the zone.

The MSC sends its time and the zone +3:30 when the phone registers. The phone's clock, set two
hours back, is right afterwards. With Automatic time off it stays wrong."""
import argparse
import re
import shutil
import socket
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'third_party/siegsm/test/emu'))
from gsmnet_call import SIEGSM, SKIP, net  # noqa: E402
from gsmnet_pair import Phone, Failure, check, emu, flash_for  # noqa: E402

sys.path.insert(0, str(SIEGSM / 'tools/gsmnet'))
from gsmnet import VTY_PORTS  # noqa: E402

BEHIND = 7200
ATTEMPTS = 5
NETWORK_TIME = r'telephony: network time \d+ zone 210\b'
NETWORK_TIME_RE = re.compile(NETWORK_TIME)


def configure_msc():
    with socket.create_connection(('127.0.0.1', VTY_PORTS['msc']), timeout=10) as vty:
        for command in ('', 'enable', 'configure terminal', 'network', 'mm info 1',
                        'timezone 3 30 0', 'end', 'show running-config'):
            vty.sendall(command.encode() + b'\r\n')
            time.sleep(0.3)
        text = vty.recv(1 << 20).decode(errors='replace')
    if 'mm info 1' not in text.split('show running-config')[-1]:
        raise Failure('the MSC did not take "mm info 1"')


def serial(phone, command, expect):
    phone.pos = phone.log.stat().st_size
    check(emu, 'serial', phone.name, '--send', f'fw89 {command}\r', '--expect', expect,
          '--timeout', '45')


def clock_error(phone):
    serial(phone, 'time', 'time: now=')
    return int(phone.await_line(r'time: now=(\d+)', timeout=10)[1]) - time.time()


def register_again(phone, behind=0):
    """GSM off and on until the network's time comes: on a busy host the emulated cell loses the
    link now and then before the MSC sends it."""
    for attempt in range(ATTEMPTS):
        serial(phone, 'radio off', 'radio: off 0')
        if behind:
            serial(phone, f'time set {int(time.time()) - behind}', 'time: set')
        serial(phone, 'radio on', 'radio: on 0')
        try:
            return phone.await_line(NETWORK_TIME, timeout=120)
        except Failure:
            print(f'{phone.board} no network time in attempt {attempt + 1}', flush=True)
    raise Failure(f'{phone.name}: the network time never came, see {phone.log}')


def exercise(phone):
    phone.wake()
    phone.await_line('telephony: summary 30 ', timeout=150)
    phone.pos = 0
    if not NETWORK_TIME_RE.search(phone.log.read_text(errors='replace')):
        register_again(phone)
    phone.await_line(r'clock: zone 210 by the network', timeout=10)
    register_again(phone, BEHIND)
    phone.await_line(r'clock: set by the network, moved \d+ ms: 0', timeout=10)
    error = clock_error(phone)
    if abs(error) > 15:
        raise Failure(f'the clock is {error:.0f} s off after the network set it')

    # Settings > Date and time > Automatic time
    phone.pos = phone.log.stat().st_size
    phone.press('kp_enter:180')
    phone.await_line('ui: shown menu keys', timeout=15)
    phone.press('kp_divide:180')
    phone.await_line('ui: shown settings/settings keys', timeout=15)
    phone.press('9:180')
    phone.await_line('ui: shown settings/date-time keys', timeout=15)
    phone.press('kp_enter:180')
    serial(phone, 'sys', r'sys: OK')
    phone.await_line(r'time_auto=0', timeout=10)
    phone.shot(phone.log.parent, 'off')
    register_again(phone, BEHIND)
    time.sleep(3)
    error = clock_error(phone)
    if abs(error + BEHIND) > 60:
        raise Failure(f'the clock is {error:.0f} s off, though Automatic time is off')
    phone.press('kp_enter:180')  # on again: the last network time is used now
    phone.await_line(r'clock: set by the network, moved \d+ ms: 0', timeout=15)
    error = clock_error(phone)
    if abs(error) > 15:
        raise Failure(f'the clock is {error:.0f} s off after Automatic time was turned on')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    parser.add_argument('--name', default='network-time')
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--flash', type=Path)
    source.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    if not shutil.which('osmo-msc'):
        print('skipped: no Osmocom network programs')
        return SKIP
    if net('status').returncode == 0:
        print('FAIL run alone, a GSM network is already running')
        return 1
    phone = None
    try:
        flash = args.flash.resolve() if args.flash else flash_for(args.board, args.name)
        check(net, 'start', '--cells', '1')
        try:
            configure_msc()
            phone = Phone(args.name, args.board, '1000', flash)
            check(net, 'subscriber', phone.imsi)
            phone.start(False)
            exercise(phone)
        finally:
            if phone:
                emu('stop', phone.name)
            net('stop')
    except Failure as error:
        print('FAIL', error)
        return 1
    print('PASS the network set the clock and the zone, and not with Automatic time off', args.board)
    return 0


if __name__ == '__main__':
    sys.exit(main())
