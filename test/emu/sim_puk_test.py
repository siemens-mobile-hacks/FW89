#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A SIM blocked with three wrong PINs is unblocked with its PUK, typed on the keypad.

The first start blocks the PIN and spends one PUK try. The second start finds the SIM already
blocked and unblocks it. In between the line loses answers (fw89 sim lose): the dialog goes on with
the tries read again, and no entry is sent a second time, or the card would count more tries than
were typed. The console must show no PIN and no PUK."""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'third_party/siegsm/test/emu'))
from gsmnet_pair import Phone, Failure, check, emu, flash_for  # noqa: E402

PIN, NEW_PIN, WRONG_PIN = '7391', '64825', '9173'
PUK, WRONG_PUK = '12345678', '86420975'


def start(args, label, flash, storage):
    phone = Phone(f'{args.name}-{label}', args.board, '1000', flash)
    check(emu, 'start', phone.name, '--device', 'siemens-' + args.board, '--flash', flash,
          '--serial', '--sim', 'virtual', '--sim-storage', str(storage), '--gsm', 'cell')
    return phone


def enter(phone, digits):
    phone.press(*(d + ':120' for d in digits), 'kp_enter:180')


def answer(phone, pattern, *fields):
    phone.pos = phone.log.stat().st_size
    for digits in fields:
        enter(phone, digits)
    phone.await_line(pattern, timeout=30)


def lose(phone, commands):
    check(emu, 'serial', phone.name, '--send', rf'fw89 sim lose {commands}\r',
          '--expect', 'sim: lose 0', '--timeout', '20')


def no_secrets(phone):
    text = phone.log.read_text(errors='replace')
    for secret in (PIN, NEW_PIN, WRONG_PIN, PUK, WRONG_PUK):
        dump = r'\s*'.join(f'{ord(c):02x}' for c in secret)
        if re.search(rf'(?<![0-9a-fA-F]){secret}(?![0-9a-fA-F])|{dump}', text, re.I):
            raise Failure(f'{phone.name}: a PIN or PUK is on the console, see {phone.log}')


def card(storage):
    return json.loads(storage.read_text())['chv1']


def exercise(args, flash, storage):
    chv = dict(pin=PIN, attempts=3, puk=PUK, unblock_attempts=10)
    storage.write_text(json.dumps(dict(chv1=dict(chv, enabled=True), chv2=chv, files={})))

    phone = start(args, 'block', flash, storage)
    try:
        phone.wake()
        phone.await_line('telephony: pin required')
        # The emulator releases the power key at five seconds of guest time.
        phone.await_line('telephony: summary 5 ', timeout=90)
        # The line loses the card's first answer byte, so this card never gets the PIN itself.
        lose(phone, 1)
        answer(phone, r'telephony: pin not judged \(3 tries\)', WRONG_PIN)
        phone.shot(phone.log.parent, 'no-answer')
        for tries in (2, 1):
            answer(phone, rf'telephony: pin wrong \({tries} tries\)', WRONG_PIN)
        # Silent also to STATUS and to its resets.
        lose(phone, 100)
        answer(phone, r'telephony: pin not judged \(0 tries\)', WRONG_PIN)
        phone.shot(phone.log.parent, 'silent')
        lose(phone, 0)
        answer(phone, r'telephony: puk asked \(10 tries\)', WRONG_PIN)
        phone.shot(phone.log.parent, 'blocked')
        lose(phone, 1)
        answer(phone, r'telephony: puk not judged \(10 tries\)', WRONG_PUK, NEW_PIN, NEW_PIN)
        answer(phone, r'telephony: puk wrong \(9 tries\)', WRONG_PUK, NEW_PIN, NEW_PIN)
        phone.shot(phone.log.parent, 'wrong')
        no_secrets(phone)
    finally:
        emu('stop', phone.name)
    state = card(storage)
    if state['attempts'] or state['unblock_attempts'] != 9:
        raise Failure('the card counted other tries than the phone sent')

    phone = start(args, 'unblock', flash, storage)
    try:
        phone.wake()
        phone.await_line(r'telephony: puk asked \(9 tries\)')
        phone.await_line('telephony: summary 5 ', timeout=90)
        phone.shot(phone.log.parent, 'at-boot')
        answer(phone, r'telephony: puk ok', PUK, NEW_PIN, NEW_PIN)
        phone.await_line(r'telephony: registered ', timeout=180)
        phone.shot(phone.log.parent, 'unblocked')
        no_secrets(phone)
    finally:
        emu('stop', phone.name)
    state = card(storage)
    if state['pin'] != NEW_PIN or state['attempts'] != 3 or state['unblock_attempts'] != 10:
        raise Failure('the card does not have the new PIN and all tries back')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'])
    parser.add_argument('--name', default='sim-puk')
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
    print('PASS PIN blocked, answers lost, wrong PUK, blocked at start, unblocked with a new PIN', args.board)
    return 0


if __name__ == '__main__':
    sys.exit(main())
