#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A SIM with fixed dialling on: the simulated card invalidates its IMSI and location at the start.
The phone registers all the same, calls what the card's list allows, and refuses the rest."""
import argparse
import json
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'third_party/siegsm/test/emu'))
from gsmnet_pair import Phone, Failure, check, emu, flash_for  # noqa: E402

KEYS = {'*': 'kp_multiply', '#': 'kp_divide'}


def entry(number):
    """EF-FDN: 14 bytes of name, the number's length, type unknown, ten bytes of digits."""
    digits = number + 'F' * (20 - len(number))
    bcd = ''.join(digits[i + 1] + digits[i] for i in range(0, 20, 2))
    return 'FF' * 14 + f'{1 + (len(number) + 1) // 2:02X}81' + bcd + 'FFFF'


def dial(phone, text):
    phone.pos = phone.log.stat().st_size
    phone.press(*(KEYS.get(c, c) + ':120' for c in text), 'kp_enter:180')


def exercise(args, flash, storage):
    records = [entry('1000')] + ['FF' * 28] * 9
    storage.write_text(json.dumps(dict(
        chv1=dict(enabled=False, pin='0000', attempts=3, puk='12345678', unblock_attempts=10),
        chv2=dict(pin='0000', attempts=3, puk='12345678', unblock_attempts=10),
        files={'3F00/7F10/6F3A': dict(invalidated=True, records=['FF' * 28] * 250),
               '3F00/7F10/6F3B': dict(records=records)})))
    phone = Phone(args.name, args.board, '1000', flash)
    try:
        check(emu, 'start', phone.name, '--device', 'siemens-' + args.board, '--flash', flash,
              '--serial', '--sim', 'virtual', '--sim-storage', str(storage), '--gsm', 'cell')
        phone.wake()
        phone.await_line('telephony: fixed dialling: 1 numbers', timeout=120)
        phone.await_line('telephony: registered ', timeout=180)
        dial(phone, '1002')
        phone.await_line(r'telephony: dial refused -13 \(fixed dialling\)')
        phone.shot(phone.log.parent, 'refused')
        phone.press('kp_enter:180', 'f4:180')
        dial(phone, '*100#')
        time.sleep(2)
        phone.shot(phone.log.parent, 'code')
        phone.press('kp_enter:180', 'f4:180')
        dial(phone, '1000')
        phone.await_line('telephony: call outgoing dialing 1000')
    finally:
        emu('stop', phone.name)
    # The IMSI is usable again only if the phone rehabilitated it.
    files = json.loads(storage.read_text())['files']
    if files['3F00/7F20/6F7E'].get('invalidated') or not files['3F00/7F10/6F3A']['invalidated']:
        raise Failure('the card was not left with its location usable and fixed dialling on')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'])
    parser.add_argument('--name', default='sim-fixed')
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
    print('PASS a card with fixed dialling registers, and only its number is called', args.board)
    return 0


if __name__ == '__main__':
    sys.exit(main())
