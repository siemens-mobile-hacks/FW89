#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Automatic time on an SGOLD phone: the Osmocom network's MM INFORMATION sets its clock and zone.

  test/emu/sgold_gsmnet_time.py --board s66 [--phone c75] --name N [--no-build]

The network sends its time and the zone +3:30 at each registration. The phone's clock, set two hours back with
the radio off, is right after the next one. The ports are fixed: alone, with gsmnet stopped."""
import re
import sys
import time

from sgold_shell import FAULT, require, wait
from sgold_gsmnet import options, phone_on_network
import emu
from network_time_test import ATTEMPTS, BEHIND, NETWORK_TIME, Failure, configure_msc


def main():
    a = options(__doc__).parse_args()
    with phone_on_network(a, started=configure_msc) as con:
        def ask(line, pattern, timeout=45):
            at = len(con.text())
            emu.serial_send(a.name, f'fw89 {line}\r'.encode())
            return wait(con, pattern, at, timeout)

        def error():
            return int(ask('time', r'time: now=(\d+)')[1]) - time.time()

        for attempt in range(ATTEMPTS):  # a busy host's cell loses the link now and then before the time comes
            ask('radio off', r'radio: off 0')
            at = len(con.text())
            ask(f'time set {int(time.time()) - BEHIND}', r'time: set')
            require(error() < -BEHIND / 2, 'the clock was not set back')
            ask('radio on', r'radio: on 0')
            try:
                wait(con, NETWORK_TIME, at, 120)
                break
            except ValueError:
                print(f'{a.phone}: no network time in attempt {attempt + 1}', flush=True)
        else:
            raise ValueError('the network time never came')
        wait(con, r'clock: zone 210 by the network', 0, 10)
        wait(con, r'clock: set by the network, moved \d+ ms: 0', at, 10)
        left = error()
        print(f'{a.phone} time: {left:.1f} s off after the network set it, zone +3:30')
        require(abs(left) <= 15, 'the clock is wrong')
        require(not re.search(FAULT, con.text()), 'fault')
    print(f'PASS {a.phone.upper()}: network time')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, Failure) as exc:
        sys.exit(f'FAIL {exc!r}')
