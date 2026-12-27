#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The dialler's codes for the SIM's PINs, against the simulated card, which counts the tries.

The first start changes the PIN and PIN2, blocks PIN2 and unblocks it with PUK2, and spends the
PIN's tries until the PUK is asked for. The second finds the PIN off: the card gives no code a try.
What is wrong in form costs nothing, and the console shows none of the codes."""
import argparse
import json
import re
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'third_party/siegsm/test/emu'))
from gsmnet_pair import Phone, Failure, check, emu, flash_for  # noqa: E402

PIN, NEW_PIN, WRONG = '7391', '64825', '9173'
PIN2, NEW_PIN2, LAST_PIN2 = '2846', '395174', '58203'
PUK, PUK2 = '12345678', '86420975'
KEYS = {'*': 'kp_multiply', '#': 'kp_divide'}


def start(args, label, flash, storage):
    phone = Phone(f'{args.name}-{label}', args.board, '1000', flash)
    check(emu, 'start', phone.name, '--device', 'siemens-' + args.board, '--flash', flash,
          '--serial', '--sim', 'virtual', '--sim-storage', str(storage), '--gsm', 'cell')
    return phone


def keys(phone, text):
    phone.press(*(KEYS.get(c, c) + ':120' for c in text))


def code(phone, text, pattern):
    phone.pos = phone.log.stat().st_size
    keys(phone, text)
    phone.await_line(pattern, timeout=30)
    if not pattern.endswith(' ok') and 'pin change blocked' not in pattern:
        phone.press('kp_enter:180')  # closes the error


def refused(phone, text, form=False):
    """An error over the dialler, at the last # or, wrong in form, at Send. The service hears nothing."""
    phone.pos = phone.log.stat().st_size
    keys(phone, text)
    if form:
        phone.press('kp_enter:180')
    phone.press('kp_enter:180')
    phone.press('f4:180')
    time.sleep(1)
    told = phone.log.read_bytes()[phone.pos:].decode(errors='replace')
    if re.search(r'telephony: (pin|puk|ussd|dial|call)', told):
        raise Failure(f'{phone.name}: {text[:5]} left the dialler, see {phone.log}')


def no_secrets(phone):
    text = phone.log.read_text(errors='replace')
    for secret in (PIN, NEW_PIN, WRONG, PIN2, NEW_PIN2, LAST_PIN2, PUK, PUK2):
        dump = r'\s*'.join(f'{ord(c):02x}' for c in secret)
        if re.search(rf'(?<![0-9a-fA-F]){secret}(?![0-9a-fA-F])|{dump}', text, re.I):
            raise Failure(f'{phone.name}: a PIN or PUK is on the console, see {phone.log}')


def card(storage):
    state = json.loads(storage.read_text())
    return state['chv1'], state['chv2']


def exercise(args, flash, storage):
    chv1 = dict(enabled=True, pin=PIN, attempts=3, puk=PUK, unblock_attempts=10)
    chv2 = dict(pin=PIN2, attempts=3, puk=PUK2, unblock_attempts=10)
    storage.write_text(json.dumps(dict(chv1=chv1, chv2=chv2, files={})))

    phone = start(args, 'codes', flash, storage)
    try:
        phone.wake()
        phone.await_line('telephony: pin required')
        phone.await_line('telephony: summary 5 ', timeout=90)
        keys(phone, PIN)
        phone.press('kp_enter:180')
        phone.await_line('telephony: pin ok')
        phone.await_line('telephony: registered ', timeout=180)
        code(phone, f'**04*{WRONG}*{NEW_PIN}*{NEW_PIN}#', r'telephony: pin change wrong \(2 tries\)')
        code(phone, f'**04*{PIN}*{NEW_PIN}*{NEW_PIN}#', 'telephony: pin change ok')
        phone.shot(phone.log.parent, 'changed')
        refused(phone, f'**04*{NEW_PIN}*{PIN}*{WRONG}#')
        refused(phone, f'**04*{NEW_PIN}*{PIN}#', form=True)
        code(phone, f'**042*{PIN2}*{NEW_PIN2}*{NEW_PIN2}#', 'telephony: pin2 change ok')
        for tries, result in ((2, 'wrong'), (1, 'wrong'), (0, 'blocked')):
            code(phone, f'**042*{PIN2}*{WRONG}*{WRONG}#',
                 rf'telephony: pin2 change {result} \({tries} tries\)')
        code(phone, f'**052*{PUK}*{LAST_PIN2}*{LAST_PIN2}#', r'telephony: pin2 unblock wrong \(9 tries\)')
        code(phone, f'**052*{PUK2}*{LAST_PIN2}*{LAST_PIN2}#', 'telephony: pin2 unblock ok')
        for tries in (2, 1):
            code(phone, f'**04*{WRONG}*{PIN}*{PIN}#', rf'telephony: pin change wrong \({tries} tries\)')
        code(phone, f'**04*{WRONG}*{PIN}*{PIN}#', r'telephony: pin change blocked \(0 tries\)')
        phone.await_line(r'telephony: puk asked \(10 tries\)')
        phone.shot(phone.log.parent, 'blocked')
        no_secrets(phone)
    finally:
        emu('stop', phone.name)
    one, two = card(storage)
    if one['pin'] != NEW_PIN or one['attempts'] or one['unblock_attempts'] != 10:
        raise Failure('the PIN on the card is not as the codes left it')
    if two['pin'] != LAST_PIN2 or two['attempts'] != 3 or two['unblock_attempts'] != 10:
        raise Failure('the PIN2 on the card is not as the codes left it')

    chv1['enabled'] = False
    storage.write_text(json.dumps(dict(chv1=chv1, chv2=chv2, files={})))
    phone = start(args, 'off', flash, storage)
    try:
        phone.wake()
        phone.await_line('telephony: registered ', timeout=180)
        refused(phone, f'**04*{PIN}*{NEW_PIN}*{NEW_PIN}#')
        refused(phone, f'**05*{PUK}*{NEW_PIN}*{NEW_PIN}#')
        no_secrets(phone)
    finally:
        emu('stop', phone.name)
    one, _ = card(storage)
    if one != dict(chv1, **{k: one[k] for k in one if k not in chv1}):
        raise Failure('the card with the PIN off was changed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'])
    parser.add_argument('--name', default='sim-code')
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
    print('PASS PIN and PIN2 changed, blocked and unblocked by code, nothing sent elsewhere', args.board)
    return 0


if __name__ == '__main__':
    sys.exit(main())
