#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The network and the access point chosen by hand (Settings > SIM and network) on the built-in cell.

Each way out of a search leaves a phone that is registered and calls: the network chosen from the
list, back to the automatic choice, a search cancelled. The chosen network holds over a restart, and
so do the channels it was found on.
An access point with a user and password gets a data session. Without any cell the search says so
and the phone goes on looking by itself."""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'third_party/siegsm/test/emu'))
from gsmnet_pair import Phone, Failure, check, emu, flash_for  # noqa: E402

SOFT_LEFT, SOFT_RIGHT, END, OK, DOWN = 'f1:180', 'f2:180', 'f4:180', 'kp_enter:180', 'down:180'
CHOICE = 'telephony: network choice '
SESSION = 'Rx SM Activate PDP Context Accept'


def start(args, label, flash, gsm, storage):
    phone = Phone(f'{args.name}-{label}', args.board, '1000', flash)
    check(emu, 'start', phone.name, '--device', 'siemens-' + args.board, '--flash', flash,
          '--serial', '--rw', '--sim', 'virtual', '--sim-storage', str(storage), '--gsm', gsm)
    phone.wake()
    return phone


def after(phone, action, *patterns, timeout=90):
    """The lines that follow action, in their order."""
    phone.pos = phone.log.stat().st_size
    action()
    for pattern in patterns:
        phone.await_line(pattern, timeout=timeout)


def page(phone, name):
    check(emu, 'serial', phone.name, '--send', rf'fw89 app-open settings page:phone/{name}\r',
          '--expect', 'app-open: OK', '--timeout', '20')


def calls(phone):
    """The network answers a call: this cell with a refusal."""
    phone.press(END)
    after(phone, lambda: phone.press('1:120', '0:120', '0:120', '0:120', OK),
          'telephony: call outgoing dialing 1000', 'CM SERVICE REJECT', 'telephony: call .*ended')
    phone.press(END)


def switch_off(phone, line):
    after(phone, lambda: phone.press(END), r'ui: shown home\+sheet')
    check(emu, 'serial', phone.name, '--send', r'fw89 test-cfg hold=0\r', '--expect', 'test-cfg: OK',
          '--timeout', '20')
    after(phone, lambda: phone.press(OK), 'powerd: shutdown request', line)


def exercise(args, flash, storage):
    pin = dict(pin='1234', attempts=3, puk='12345678', unblock_attempts=10)
    storage.write_text(json.dumps(dict(chv1=dict(pin, enabled=False), chv2=pin, files={})))
    phone = start(args, 'choice', flash, 'cell', storage)
    try:
        phone.await_line('telephony: registered ', timeout=180)
        phone.await_line(SESSION, timeout=240)
        page(phone, 'network')
        after(phone, lambda: phone.press('2:180'), CHOICE + 'automatic, searching', CHOICE + 'automatic, list, 1 found')
        phone.shot(phone.log.parent, 'list')
        after(phone, lambda: phone.press(OK), CHOICE + 'manual, chosen')
        phone.shot(phone.log.parent, 'chosen')
        calls(phone)

        page(phone, 'network')
        after(phone, lambda: phone.press('2:180'), CHOICE + 'manual, list, 1 found')
        after(phone, lambda: phone.press(SOFT_RIGHT), CHOICE + 'manual, idle')
        calls(phone)

        # The data session starts again with the name, the user and the password.
        page(phone, 'access')
        phone.press(DOWN, OK, '2:120', SOFT_LEFT)
        after(phone, lambda: phone.press(DOWN, OK, '2:120', SOFT_LEFT), 'telephony: access point set 0', SESSION,
              timeout=240)
        phone.shot(phone.log.parent, 'access')
    finally:
        emu('stop', phone.name)

    written = phone.log.parent / 'flash.bin'
    phone = start(args, 'kept', written, 'cell', storage)
    try:
        phone.await_line(CHOICE + 'manual, ', timeout=180)
        phone.await_line('telephony: registered ', timeout=180)
        page(phone, 'network')
        after(phone, lambda: phone.press('1:180'), CHOICE + 'automatic, idle', 'telephony: registered ')
        calls(phone)
        switch_off(phone, 'telephony: channel list saved 0')
    finally:
        emu('stop', phone.name)

    # The next start looks only where the network was, and has nothing new to save.
    written = phone.log.parent / 'flash.bin'
    phone = start(args, 'channels', written, 'cell', storage)
    try:
        phone.await_line('telephony: pm scan 1 channels=1 ', timeout=180)
        phone.await_line('telephony: registered ', timeout=180)
        switch_off(phone, 'powerd: sync')
        if 'channel list saved' in phone.log.read_text(errors='replace'):
            raise Failure(f'{phone.name}: the same channels were written again, see {phone.log}')
    finally:
        emu('stop', phone.name)

    phone = start(args, 'none', flash, 'off', storage)
    try:
        phone.await_line('telephony: summary 5 ', timeout=120)
        page(phone, 'network')
        after(phone, lambda: phone.press('2:180'), CHOICE + 'automatic, none found', timeout=300)
        phone.shot(phone.log.parent, 'none')
        phone.press(SOFT_RIGHT, END)
        text = phone.log.read_text(errors='replace')
        if re.search(r'PANIC|up_assert', text):
            raise Failure(f'{phone.name}: the phone crashed, see {phone.log}')
    finally:
        emu('stop', phone.name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'])
    parser.add_argument('--name', default='network-choice')
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--flash', type=Path)
    source.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    storage = ROOT / 'build' / f'{args.name}-{args.board}-sim.json'
    storage.parent.mkdir(exist_ok=True)
    try:
        flash = args.flash.resolve() if args.flash else flash_for(args.board, args.name)
        exercise(args, flash, storage)
    except Failure as error:
        print('FAIL', error)
        return 1
    finally:
        storage.unlink(missing_ok=True)
    print('PASS network found, chosen, left again and kept, access point with a user', args.board)
    return 0


if __name__ == '__main__':
    sys.exit(main())
