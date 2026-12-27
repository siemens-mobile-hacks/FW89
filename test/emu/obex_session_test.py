#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A PC's whole OBEX session while the phone is in use (doc/obex.md, "One port, three users"), for one
board. GSM is off, so that the phone sleeps between two commands whenever nothing holds it, the
cable's code is one the EL71 doesn't know, and keys are pressed all the time, so that the console writes. The
client goes through node-sie-serial's steps with its pauses:
  sleep     before a session the phone does sleep with a code that is no UART peer's;
  session   handshake, AT^SQWE=3, CONNECT, free space with a path, folder, PUT, GET, listing, a
            replaced file, a PUT aborted in the middle, move, delete, DISCONNECT, "+++": every answer is
            exactly the expected bytes, so none of the console's came in between, and the phone's own
            line about the session says no sleep, no overrun and no framing error;
  console   the console writes before and after the session, and the log has the line about it;
  reopen    the client gone in the middle of a PUT, and the next one gets its session.
The sessions run once with a cable that holds AC_RX up and once with a code that lets the phone sleep.

  test/emu/obex_session_test.py --board el71|s75 [--name N] [--no-build]
"""
import argparse
import hashlib
import os
import re
import struct
import sys
import threading
import time

import data_image
from obex_test import (EMU, FLEXMEM, FW89, FW89IMG, ROOT, Failure, Phone, Port, emu, header, packet, run,
                       text_header)

sys.path.insert(0, str(ROOT / 'tools/emu'))
from emu import emulator_boards, phone_sleep  # noqa: E402

LISTING = header(0x42, b'x-obex/folder-listing\0')
CONNECT = packet(0x80, bytes([0x10, 0, 0x40, 0x06]) + header(0x46, FLEXMEM))
CONNECTED = re.compile(rb'\xa0\x00\x1f\x10\x00..\xcb.{4}\x4a\x00\x13' + re.escape(FLEXMEM), re.S)
# AC_RX, AC_CTS, AC_RTS, AC_DCD. "cable" holds RX up as an idle PC does: on the EL71 a code its table
# lacks (the S75's knows them all: the data cable's). "silent" is unknown to both and says nothing
# about a peer: only the session itself keeps the phone awake.
CABLES = {'el71': {'cable': (1, 1, 1, 1), 'silent': (0, 1, 1, 1)},
          's75': {'cable': (1, 0, 0, 0), 'silent': (0, 0, 1, 1)}}


def board_file(board, path):
    base = os.path.relpath(emulator_boards() / f'siemens-{board}.toml', path.parent)
    lines = ['[board]', f'extends = "{base}"', '', '[peripheral.IO_CONNECTOR]', 'accessories = {']
    for name, code in CABLES[board].items():
        rx, cts, rts, dcd = code
        lines.append(f'\t{name} = {{ AC_RX = {rx}, AC_CTS = {cts}, AC_RTS = {rts}, AC_DCD = {dcd} }},')
    path.write_text('\n'.join(lines + ['}', '']))
    return path


class Client:
    """node-sie-serial's exchange, strict: an answer is exactly the expected bytes."""

    def __init__(self, phone):
        self.phone = phone
        self.port = Port(phone.run_dir / 'serial.pty', reply=30)

    def close(self):
        self.port.close()

    def pause(self, seconds):
        phone_sleep(self.phone.name, seconds)

    def at(self, line, want):
        self.port.write(line.encode() + b'\r')
        got = self.port.read(20, lambda b: len(b) >= len(want))
        got += self.port.read(0.05)
        if got != want:
            raise Failure(f'{line}: {got!r}, expected {want!r}')

    def ask(self, request, want=0xA0):
        self.port.write(request)
        r = self.port.read(30, lambda b: len(b) >= 3 and len(b) >= struct.unpack('>H', b[1:3])[0])
        if len(r) < 3 or r[0] != want or len(r) != struct.unpack('>H', r[1:3])[0]:
            raise Failure(f'{request[:16].hex()}: {r[:80]!r}, expected {want:02x}')
        return r

    def connect(self, model):
        self.port.write(b'\xff\x00\x03')
        self.pause(0.5)
        self.port.read(0.2)
        # The first command turns the echo off; its own echo comes only if the last client hadn't.
        self.port.write(b'ATQ0 V1 E0\r')
        got = self.port.read(20, lambda b: b.endswith(b'\r\nOK\r\n'))
        # The console may still be ending a line, which comes out before the answer.
        if not re.fullmatch(rb'(?:[^\r\n]*\r\n)?(?:ATQ0 V1 E0\r)?\r\nOK\r\n', got):
            raise Failure(f'ATQ0 V1 E0: {got!r}')
        self.pause(0.45)
        self.at('AT+CGMI', b'\r\nSIEMENS\r\n\r\nOK\r\n')
        self.at('AT+CGMM', b'\r\n' + model.encode() + b'\r\n\r\nOK\r\n')
        self.at('AT+CGMR', b'\r\nFW89\r\n\r\nOK\r\n')
        self.at('AT^SQWE=0', b'\r\nOK\r\n')
        self.pause(0.2)
        self.at('AT^SQWE=3', b'\r\nOK\r\n')
        self.pause(0.3)
        r = self.ask(CONNECT)
        if not CONNECTED.fullmatch(r):
            raise Failure(f'CONNECT: {r.hex()}')

    def cd(self, *folders):
        self.ask(packet(0x85, bytes([2, 0]) + header(0x01, b'')))
        for f in folders:
            self.ask(packet(0x85, bytes([2, 0]) + text_header(0x01, f)))

    def put(self, name, data, chunk=8000, stop=None):
        head = text_header(0x01, name) + b'\xc3' + struct.pack('>I', len(data))
        at = 0
        while True:
            body = data[at:at + chunk]
            at += len(body)
            last = at == len(data)
            self.ask(packet(0x82 if last else 0x02, head + header(0x49 if last else 0x48, body)),
                     0xA0 if last else 0x90)
            head = b''
            if last or stop is not None and at >= stop:
                return

    def body(self, request):
        out, r = b'', None
        while r is None or r[0] == 0x90:
            self.port.write(request)
            r = self.port.read(30, lambda b: len(b) >= 3 and len(b) >= struct.unpack('>H', b[1:3])[0])
            if len(r) < 3 or r[0] not in (0x90, 0xA0) or len(r) != struct.unpack('>H', r[1:3])[0]:
                raise Failure(f'{request[:16].hex()}: {r[:80]!r}')
            at = 3
            while at < len(r):
                n = {0xC0: 5, 0x80: 2}.get(r[at] & 0xC0) or struct.unpack('>H', r[at + 1:at + 3])[0]
                if r[at] in (0x48, 0x49):
                    out += r[at + 3:at + n]
                at += n
            request = packet(0x83)
        return out

    def names(self):
        return sorted(re.findall(rb'<(?:file|folder) name="([^"]*)"', self.body(packet(0x83, LISTING))))

    def move(self, src, dst):
        tlv = b'\x34\x04move'
        for tag, path in ((0x35, src), (0x36, dst)):
            u = path.encode('utf-16-be')
            tlv += bytes([tag, len(u)]) + u
        self.ask(packet(0x82, header(0x4C, tlv)))

    def free(self, path):
        name = path.encode('utf-16-be') + b'\0\0'
        tlv = bytes([0x32, len(name) + 2, 2, len(name)]) + name
        return struct.unpack('>I', self.ask(packet(0x83, header(0x4C, tlv)))[8:12])[0]

    def leave(self):
        self.ask(packet(0x81))
        self.pause(1.1)
        self.port.write(b'+++')
        self.pause(1.1)


def files(c, model):
    """What a file explorer does."""
    data = b''.join(hashlib.sha256(struct.pack('>I', i)).digest() for i in range(1000))
    c.connect(model)
    if c.free('/Data') <= 0:
        raise Failure('no free space')
    c.cd('Data')
    c.ask(packet(0x85, bytes([0, 0]) + text_header(0x01, 'obexses')))
    c.put('a.bin', data)
    if c.body(packet(0x83, text_header(0x01, 'a.bin'))) != data:
        raise Failure('a.bin came back changed')
    c.put('a.bin', data[:100])
    if c.body(packet(0x83, text_header(0x01, 'a.bin'))) != data[:100]:
        raise Failure('a.bin was not replaced')
    c.put('cut.bin', data, stop=16000)
    c.ask(b'\xff\x00\x03')
    # The stock keeps what came.
    if (n := c.names()) != [b'a.bin', b'cut.bin']:
        raise Failure(f'after the ABORT: {n}')
    c.ask(packet(0x82, text_header(0x01, 'cut.bin')))
    c.move('/Data/obexses/a.bin', '/Data/obexses.bin')
    c.ask(packet(0x83, text_header(0x01, 'a.bin')), 0xC4)
    c.cd('Data')
    c.ask(packet(0x82, text_header(0x01, 'obexses.bin')))
    c.ask(packet(0x82, text_header(0x01, 'obexses')))
    # The page left open for a while: the phone would sleep now, and the next request wakes nothing.
    c.pause(5)
    c.cd('Data')
    c.leave()


def keys(name, stop):
    try:
        while not stop.is_set():
            for k in ('down', 'up', 'right', 'left'):
                emu('key', name, f'{k}:60')
    except Failure as e:
        if not stop.is_set():
            print(f'keys: {e}', flush=True)


def slept(phone):
    """The SCCU sleeps so far and the veto."""
    pos = len(phone.serial())
    emu('serial', phone.name, '--send', 'fw89 sleep\\r')
    m = phone.wait(pos, r'sleep: on veto=(\S+) [\s\S]*?sleeps=(\d+) early=(\d+)[\s\S]*?sleep: l1 [^\n]*\n')
    return int(m[2]) + int(m[3]), m[1]


def session(phone, cable, model):
    emu('mon', phone.name, f'qom-set /machine/peripheral/IO_CONNECTOR accessory {cable}')
    if cable == 'silent':
        before = slept(phone)[0]
        for _ in range(20):
            phone_sleep(phone.name, 4)
            if (now := slept(phone))[0] > before:
                break
        else:
            raise Failure(f'{cable}: the phone never slept without a session, veto {now[1]}')
        print(f'sleep: {cable}: {now[0] - before} sleeps before the session', flush=True)
    pos = len(phone.serial())
    stop = threading.Event()
    presser = threading.Thread(target=keys, args=(phone.name, stop), daemon=True)
    presser.start()
    try:
        # Each key that changes the screen writes a line: until the client comes, and once it is gone.
        phone.wait(pos, 'ui-stats: key')
        c = Client(phone)
        try:
            files(c, model)
            print(f'session: {cable}: all answers exact', flush=True)
        finally:
            c.close()
        pos += phone.wait(pos, r'obex: port free after').start()
        line = phone.wait(pos, r'obex: port free after (\d+) ms, lines=\S+ rx=(\d+) tx=(\d+) overrun=(\d+) '
                               r'framing=(\d+) sleeps=(\d+)\n')
        if line.group(4, 5, 6) != ('0', '0', '0'):
            raise Failure(f'{cable}: {line[0].strip()}')
        phone.wait(pos, 'ui-stats: key')
    finally:
        stop.set()
        presser.join()
    pos = len(phone.serial())
    emu('serial', phone.name, '--send', 'fw89 dmesg\\r')
    phone.wait(pos, r'up=[\d.]+ obex: port free after')
    print(f'console: {cable}: the key lines are back, the session is in the log', flush=True)


def reopen(phone, model):
    c = Client(phone)
    try:
        c.connect(model)
        c.cd('Data')
        c.put('left.bin', bytes(20000), stop=8000)
        c.port.write(packet(0x02, header(0x48, bytes(8000)))[:3000])
    finally:
        c.close()
    c = Client(phone)
    try:
        # As node-sie-serial does: a DISCONNECT and the escape when no AT command is answered.
        c.port.write(b'\xff\x00\x03')
        c.pause(1.5)
        c.port.write(b'+++')
        c.pause(1.5)
        c.port.read(0.2)
        c.connect(model)
        c.cd('Data')
        if b'left.bin' not in c.names():
            raise Failure('what came of the file cut off in the middle is gone')
        c.leave()
        print('reopen: a new session after a client gone in the middle of a PUT', flush=True)
    finally:
        c.close()


def check(a):
    build = ROOT / 'build' / f'{a.board}-debug'
    name = a.name or f'obex-session-{a.board}'
    flash = build / f'{name}.flash.bin'
    work = ROOT / 'build' / f'{name}-work'
    work.mkdir(parents=True, exist_ok=True)
    base = os.environ[f'FW89_FULLFLASH_{a.board.upper()}']
    flashmap = build / 'gen/flashmap.json'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    run([FW89IMG, 'build-flash', '--flashmap', flashmap, '--base', base, '--image',
         build / f'fw89-{a.board}.img', '--out', flash, *data_image.args(a.board, flashmap)])
    a.name = name
    phone = Phone(a, flash)
    try:
        emu('start', name, '--device', board_file(a.board, work / 'board.toml'), '--flash', flash, '--serial',
            '--accessory', 'cable')
        phone.running = True
        phone.wait(0, r'fw89_main: bus (OK|FAIL)')
        if 'END held at start' in phone.serial() and 'END released' not in phone.serial():
            emu('key', name, 'f4:120')
            phone.wait(0, r'input: END released\n', 30)
        phone.wait(0, r'fw89_main: ui 0')
        phone_sleep(name, 6)
        emu('key', name, 'f4:200')  # to the idle screen
        pos = len(phone.serial())
        emu('serial', name, '--send', 'fw89 radio off\\r')
        phone.wait(pos, r'radio: off 0')
        # A dark screen locks the keys; the phone sleeps with it on as well.
        emu('serial', name, '--send', 'fw89 powerd set backlight 600\\r')
        phone.wait(pos, r'powerd: set')
        for cable in ('cable', 'silent'):
            session(phone, cable, a.board.upper())
        emu('mon', name, 'qom-set /machine/peripheral/IO_CONNECTOR accessory cable')
        reopen(phone, a.board.upper())
        return None
    except Failure as e:
        return str(e)
    finally:
        phone.stop()
        flash.unlink(missing_ok=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--board', required=True, choices=('el71', 's75', 'c81'))
    parser.add_argument('--name')
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    failure = check(args)
    print(f'FAIL {args.board}: {failure}' if failure else f'PASS {args.board}: OBEX session on a phone in use')
    sys.exit(bool(failure))
