#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check read-only browsing or confirmed copies on a disposable virtual SIM."""
import argparse
import json
import re
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'third_party/siegsm/test/emu'))
from gsmnet_pair import Phone, Failure, check, emu, flash_for  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline, phone_sleep  # noqa: E402

SMS = '3F00/7F10/6F3C'


def record(status, text, part=0):
    body = text.encode('utf-16-be')
    # SMS-DELIVER from +1000 with a UCS-2 payload.
    prefix = bytes.fromhex('01 81 04 04 91 01 00 00 08 62 21 61 21 30 40 00')
    if part:
        prefix = prefix[:2] + bytes([0x44]) + prefix[3:]
        body = bytes([5, 0, 3, 7, 2, part]) + body
    return (bytes([status]) + prefix + bytes([len(body)]) + body).ljust(176, b'\xff').hex()


def copy_text(phone, multipart):
    phone.await_line('telephony: registered 001-01 signal [1-9]', timeout=90)

    def command(cmd, expected):
        check(emu, 'serial', phone.name, '--send', rf'fw89 sms {cmd}\r',
              '--expect', 'sms: ' + expected, '--timeout', '15')

    # The 16-bit concatenation header consumes eight GSM-7 septets.
    first = 'A' * 152 if multipart else 'CopyMe'
    tail = 'BTailText' if multipart else ''
    text = first + tail
    send = 'send2' if multipart else 'send'
    command(f'{send} 1001 {text}', 'send 0 id=')
    deadline = PhoneDeadline(phone.name, 90)
    while not deadline.expired():
        pos = phone.log.stat().st_size
        command('get 0', 'id=')
        line = phone.log.read_bytes()[pos:].decode(errors='replace')
        match = re.search(r'sms: id=(\d+) state=([23]) error=(-?\d+) unread=0 number=1001 text=' + text, line)
        if match:
            break
        phone_sleep(phone.name, 1)
    else:
        raise Failure('outgoing SMS did not settle')
    phone.pos = phone.log.stat().st_size
    phone.press('kp_enter:180', '5:180')
    phone.await_line('ui: shown messages/messages keys', timeout=12)
    phone.press('down:180', 'kp_enter:180')
    phone.await_line('ui: shown messages/message keys', timeout=12)
    # A failed message offers "Send again" before New SMS, Delete and Copy to SIM.
    downs = ['down:180'] * (3 if match[2] == '3' else 2)
    for key in ('f2', 'f1'):
        phone.press('kp_enter:180', *downs, 'kp_enter:180')
        phone.shot(phone.log.parent, 'confirm')
        phone.press(key + ':180')
        phone_sleep(phone.name, 1)
        phone.shot(phone.log.parent, key)
        if key == 'f2':
            command('sim 2', 'get -2')
            if multipart:
                command('sim 5', 'get -2')
    prefix = f'id=0 state={match[2]} error=0 unread=0 number=1001 text='
    command('sim 2', prefix + first + r'\r?\n')
    if multipart:
        command('sim 5', prefix + tail + r'\r?\n')
        command('sim-view 0', 'slot=2 unread=0 text=' + text + r'\r?\n')
    command('get 0', re.escape(match[0][5:]))


def topics(phone):
    def expect(screen, *keys):
        phone.pos = phone.log.stat().st_size
        phone.press(*(k + ':180' for k in keys))
        phone.await_line(r'ui: shown messages/' + screen + ' keys', timeout=12)

    expect('topics', 'down', 'kp_enter')
    expect('editor', 'kp_enter')
    expect('topics', '5', '0', 'kp_enter')
    phone.shot(phone.log.parent, 'topics')
    expect('broadcast', 'down', 'kp_enter')
    phone.shot(phone.log.parent, 'broadcast')
    expect('topics', 'f2')
    expect(r'topics\+dialog', 'down', 'kp_enter')
    phone.shot(phone.log.parent, 'remove-topic')
    expect('topics', 'f1')
    # With no subscribed topics the add editor is the only available row.
    expect('editor', 'down', 'kp_enter')
    expect('topics', 'f2')
    expect('messages', 'f2')


def exercise(args, storage):
    records = ['00' + 'ff' * 175] * 20
    records[1] = record(3, 'вет', 2)
    records[3] = record(1, 'При', 1)
    records[19] = record(1, 'Last')
    if args.copy:
        records[0], records[1] = records[1], records[0]
        if args.multipart:
            records[2] = record(1, 'Keep')
    chv = dict(pin='0000', attempts=3, puk='12345678', unblock_attempts=10)
    storage.write_text(json.dumps(dict(chv1=dict(chv, enabled=False), chv2=chv,
                                      files={SMS: dict(invalidated=False, records=records)})))
    flash = args.flash.resolve() if args.flash else flash_for(args.board, args.name)
    phone = Phone(args.name, args.board, '1000', flash)
    check(emu, 'start', phone.name, '--device', 'siemens-' + args.board,
          '--flash', flash, '--serial', '--sim', 'virtual', '--sim-storage', str(storage),
          '--gsm', 'cell')
    try:
        phone.wake()
        phone.await_line('telephony: summary 5 ', timeout=120)
        if args.copy:
            copy_text(phone, args.multipart)
        else:
            for cmd, expected in [('sim 1', 'get -2'), ('sim 2', r'id=0 state=0 error=0 unread=1 number=\+1000 text=вет'),
                                  ('sim 20', r'id=0 state=0 error=0 unread=0 number=\+1000 text=Last'),
                                  ('sim 2', r'id=0 state=0 error=0 unread=1 number=\+1000 text=вет'),
                                  ('sim-view 0', 'slot=4 unread=1 text=Привет'),
                                  ('sim-view 1', 'slot=20 unread=0 text=Last'),
                                  ('sim-view 2', 'view -2'),
                                  ('get 0', 'get -2')]:
                check(emu, 'serial', phone.name, '--send', rf'fw89 sms {cmd}\r',
                      '--expect', 'sms: ' + expected, '--timeout', '15')
            phone.pos = phone.log.stat().st_size
            phone.press('kp_enter:180')
            phone.await_line('ui: shown menu keys')
            phone.press('5:180')
            phone.await_line('ui: shown messages/messages keys', timeout=12)
            phone.press('down:180')
            phone.await_line('ui: key release down', timeout=10)
            phone.press('kp_enter:180')
            phone.await_line('ui: shown messages/sim_messages keys', timeout=12)
            phone_sleep(phone.name, 2)
            phone.shot(phone.log.parent, 'first')
            phone.press('kp_enter:180')
            phone_sleep(phone.name, 1)
            phone.shot(phone.log.parent, 'last')
            phone.pos = phone.log.stat().st_size
            phone.press('f2:180')
            phone.await_line('ui: shown messages/messages keys', timeout=12)
            topics(phone)
    finally:
        emu('stop', phone.name)
    files = json.loads(storage.read_text())['files']
    actual = [s.lower() for s in files[SMS]['records']]
    if args.copy:
        for slot in ([2, 5] if args.multipart else [2]):
            if actual[slot - 1][:2] not in ('05', '07'):
                raise Failure(f'no saved SUBMIT in slot {slot}')
            records[slot - 1] = actual[slot - 1]
    if actual != records:
        raise Failure('EF-SMS changed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81'])
    parser.add_argument('--name', default='sim-sms')
    parser.add_argument('--copy', action='store_true')
    parser.add_argument('--multipart', action='store_true', help='copy two segments across occupied slots')
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--flash', type=Path)
    source.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    if args.multipart:
        args.copy = True
    try:
        with tempfile.TemporaryDirectory() as folder:
            exercise(args, Path(folder) / 'card.json')
    except Failure as error:
        print('FAIL', error)
        return 1
    print('PASS SIM SMS copy' if args.copy else 'PASS read-only SIM SMS', args.board)
    return 0


if __name__ == '__main__':
    sys.exit(main())
