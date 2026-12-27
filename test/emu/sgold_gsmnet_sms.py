#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Messages of an emulated SGOLD phone on the Osmocom network (doc/gsm.md).

  test/emu/sgold_gsmnet_sms.py --board s66 [--phone c75] --name N [--no-build]

The phone sends its own number a GSM-7 and a Cyrillic text and must get each back by paging, then one
from a sender with a name, which finds the phone asleep. Every text must be in the phone's store with its state, and the network must
have acknowledged each in both directions. Its ports are fixed: alone, with gsmnet stopped."""
from types import SimpleNamespace
import sys

from sgold_shell import ROOT, require, wait
from sgold_full import ffs
from sgold_gsmnet import options, phone_on_network
import emu
import gsmnet_call
import gsmnet_sms
from gsmnet import msisdn


def empty_store(flash):
    """A used phone's store can be full, and then nothing is sent: the copy starts with none."""
    store = '/System/SMS/SMS.dat'
    if store in ffs(flash, 'FFS', 'ls'):
        ffs(flash, 'FFS', 'rm', store, write=True)


def main():
    a = options(__doc__).parse_args()
    # ffs() knows the S66's volumes only.
    with phone_on_network(a, prepare=empty_store if a.phone == 's66' else lambda flash: None) as con:
        # What gsmnet_sms.py asks of a phone.
        me = SimpleNamespace(name=a.name, board=a.phone, number=msisdn(gsmnet_call.IMSI),
                             log=ROOT / 'build/run' / a.name / 'serial.log')
        for text in ('Hello^[]{}~', 'Привет'):
            after, seen = gsmnet_sms.watermark(), len(con.text())
            emu.serial_send(a.name, f'fw89 sms send {me.number} {text}\r'.encode())
            wait(con, 'sms: send 0 id=', seen)
            gsmnet_sms.verify(me, me, text, 0)     # the one that came back, the newest
            gsmnet_sms.verify(me, me, text, 2, 1)  # the one sent
            gsmnet_sms.acknowledged(after, me.number, me.number, 1)
        # The page of the last one finds the phone in its sleep between paging blocks.
        wait(con, r'sleep: first deep sleep', 0, 300)
        gsmnet_sms.named_exchange(me, 'Привет')
        require('PANIC' not in con.text() and 'up_assert' not in con.text(), 'a crash in the log')
    print(f'PASS {a.phone}: messages in both directions on the Osmocom network')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, gsmnet_sms.Failure) as exc:
        sys.exit(f'FAIL {exc!r}')
