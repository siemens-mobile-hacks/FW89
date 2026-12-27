#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""PC file access over the data cable (doc/obex.md) in the emulator, for one board.

Builds FW89's debug image (unless --no-build), boots it with a generated memory card and drives
the serial port as a PC tool does:
  at       AT, AT+CGMI, AT+CGMM, AT^SQWE=? answered and echoed as on the stock firmware;
  info     raw OBEX: AT^SQWE=3, CONNECT to the FlexMem target, the capacity and free-space
           queries of Data (byte counts against "fw89 fs df /data") and of \\MMCard, a
           move to the card, a file replaced and a backup put back on both, DISCONNECT, then the
           guarded "+++" back to AT;
  sieobex  the sieobex client (the owner's; $FW89_SIEOBEX or /workspace/sieobex): connect,
           status, ls of the root, Data and MMCard, push of a folder tree to /Data/obextest (its
           folders made on the way), ls -l of what came, pull and compare, rm of a missing file
           and of a folder without -r (both refused), rm -r, a file pushed to and pulled from
           the card, disconnect;
  console  after the session the debug console answers "fw89 fs ls /data" again and the log,
           muted while the PC talked, is back.
With --stock the sieobex step alone runs against the stock firmware of --base, for comparison
(doc/obex.md, "Compared with the stock firmware"). Prints "at:", "info:", "sieobex:" and
"console:" lines, then "PASS <board>: obex" or a FAIL line. The instance is stopped.

  test/emu/obex_test.py --board el71|s75 [--name N] [--no-build] [--stock] [--base FULLFLASH]
"""
import argparse
import os
import re
import select
import shutil
import struct
import subprocess
import sys
import time
import tty
from pathlib import Path

import data_image

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')
FLEXMEM = bytes.fromhex('6b01cb31410611d49a770050da3f471f')


class Failure(Exception):
    pass


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    return subprocess.run([str(c) for c in cmd], cwd=ROOT, check=True, **kw)


def emu(*args, check=True):
    r = subprocess.run(EMU + [str(a) for a in args], cwd=ROOT, capture_output=True, text=True)
    if check and r.returncode:
        raise Failure(f'emu.py {args[0]} {args[1]}: {(r.stdout + r.stderr).strip()[-300:]}')
    return r


class Port:
    """The phone's serial port as a PC sees it (build/run/NAME/serial.pty)."""

    def __init__(self, path, reply=10):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
        self.reply = reply  # seconds for an OBEX reply
        tty.setraw(self.fd)

    def close(self):
        os.close(self.fd)

    def read(self, seconds, until=None):
        out, end = b'', time.monotonic() + seconds
        while (left := end - time.monotonic()) > 0:
            if until and until(out):
                break
            r, _, _ = select.select([self.fd], [], [], min(left, 0.05))
            if r:
                out += os.read(self.fd, 65536)
        return out

    def write(self, data):
        os.write(self.fd, data)

    def at(self, line, expect=rb'\r\n(OK|ERROR)\r\n'):
        self.read(0.1)
        self.write(line.encode() + b'\r')
        return self.read(10, lambda b: re.search(expect, b))

    def obex(self, packet):
        self.write(packet)

        def whole(b):
            i = next((k for k, c in enumerate(b) if c & 0x80), None)
            return i is not None and len(b) - i >= 3 and len(b) - i >= struct.unpack('>H', b[i + 1:i + 3])[0]
        b = self.read(self.reply, whole)
        i = next((k for k, c in enumerate(b) if c & 0x80), None)
        if i is None or not whole(b):
            raise Failure(f'no OBEX response to {packet[:8].hex()}: {b[:40]!r}')
        return b[i:i + struct.unpack('>H', b[i + 1:i + 3])[0]]


def packet(op, body=b''):
    return bytes([op]) + struct.pack('>H', 3 + len(body)) + body


def header(hid, value):
    return bytes([hid]) + struct.pack('>H', 3 + len(value)) + value


def info(port, kind, partition=None):
    if partition is None:
        tlv = bytes([0x32, 1, kind])
    else:
        name = partition.encode('utf-16-be') + b'\0\0'
        tlv = bytes([0x32, len(name) + 2, kind, len(name)]) + name
    r = port.obex(packet(0x83, header(0x4C, tlv)))
    if r[0] != 0xA0 or len(r) != 12 or r[3] != 0x4C or r[6] != 0x32:
        raise Failure(f'info {kind} {partition}: {r.hex()}')
    return struct.unpack('>I', r[8:12])[0]


class Phone:
    def __init__(self, a, flash):
        self.a = a
        self.flash = flash
        self.name = a.name or f'obex-{a.board}'
        self.run_dir = ROOT / 'build/run' / self.name
        self.running = False

    def serial(self):
        p = self.run_dir / 'serial.log'
        return p.read_bytes().decode('utf-8', 'replace').replace('\r', '') if p.exists() else ''

    def wait(self, pos, pattern, timeout=120):
        end = time.monotonic() + timeout
        while not (m := re.search(pattern, self.serial()[pos:])):
            if time.monotonic() > end:
                raise Failure(f'no {pattern!r} within {timeout} s')
            time.sleep(0.2)
        return m

    def boot(self, card, stock):
        self.card = card
        emu('start', self.name, '--device', f'siemens-{self.a.board}', '--flash', self.flash,
            '--serial', '--sdcard', card)
        self.running = True
        if stock:
            # The stock firmware prints nothing: it is ready when it answers AT.
            port = Port(self.run_dir / 'serial.pty')
            try:
                end = time.monotonic() + 120
                while b'OK' not in port.at('AT', rb'OK'):
                    if time.monotonic() > end:
                        raise Failure('the stock firmware does not answer AT')
            finally:
                port.close()
            return
        self.wait(0, r'fw89_main: bus (OK|FAIL)')
        out = self.serial()
        if 'END held at start' in out and 'END released' not in out:
            emu('key', self.name, 'f4:120')
            self.wait(len(out), r'input: END released\n', 30)

    def stop(self):
        if self.running:
            emu('stop', self.name, check=False)
            self.running = False


def make_card(d):
    shutil.rmtree(d, ignore_errors=True)
    (d / 'Music').mkdir(parents=True)
    (d / 'Документы').mkdir()
    (d / 'Music/track.txt').write_bytes(bytes(range(256)) * 40)
    (d / 'Документы/записка.txt').write_text('привет\n', encoding='utf-8')


def make_upload(d):
    shutil.rmtree(d, ignore_errors=True)
    (d / 'sub/deeper').mkdir(parents=True)
    (d / 'big.bin').write_bytes(bytes((i * 7 + 3) & 0xFF for i in range(50000)))
    (d / 'sub/a.txt').write_text('hello\n')
    (d / 'sub/deeper/empty.dat').write_bytes(b'')
    (d / 'sub/Ünïcødé.txt').write_text('ü\n', encoding='utf-8')


def step_at(phone):
    port = Port(phone.run_dir / 'serial.pty')
    try:
        model = phone.a.board.upper()
        # The start's log is on the same line, and what is cut off by the first command stays in front of its echo.
        end = time.monotonic() + 60
        while port.read(2) and time.monotonic() < end:
            pass
        for line, want in (('AT', b'AT\r\r\nOK\r\n'),
                           ('AT+CGMI', b'AT+CGMI\r\r\nSIEMENS\r\n\r\nOK\r\n'),
                           ('AT+CGMM', b'AT+CGMM\r\r\n' + model.encode() + b'\r\n\r\nOK\r\n'),
                           ('AT^SQWE=?', b'AT^SQWE=?\r\r\n^SQWE: (0-3,5)\r\n\r\nOK\r\n')):
            got = port.at(line)
            if not got.endswith(want):
                raise Failure(f'{line}: {got!r}, expected {want!r}')
        print('at: AT, +CGMI, +CGMM, ^SQWE=? as on the stock firmware', flush=True)
    finally:
        port.close()


def text_header(hid, text):
    return header(hid, text.encode('utf-16-be') + b'\0\0')


def replace_file(port, root):
    """A PUT with LENGTH over an existing file (NuttX's rename refuses an existing target), and what a
    power cut between the two renames leaves: the listing puts the old file back."""
    def ask(req, want):
        if (r := port.obex(req))[0] != want:
            raise Failure(f'{root}: {req[:12].hex()}: {r.hex()}')
        return r

    def put(name, data):
        ask(packet(0x82, text_header(0x01, name) + b'\xc3' + struct.pack('>I', len(data)) + header(0x49, data)), 0xA0)

    ask(packet(0x85, bytes([2, 0]) + header(0x01, b'')), 0xA0)
    ask(packet(0x85, bytes([2, 0]) + text_header(0x01, root)), 0xA0)
    ask(packet(0x85, bytes([0, 0]) + text_header(0x01, 'obexrepl')), 0xA0)
    put('a.txt', b'old')
    put('a.txt', b'newer')
    if b'newer' not in ask(packet(0x83, text_header(0x01, 'a.txt')), 0xA0):
        raise Failure(f'{root}: a.txt was not replaced')
    put('FW89BT.BAK.lost.txt', b'kept')
    listing, r = b'', ask(packet(0x83, header(0x42, b'x-obex/folder-listing\0')), 0x90)
    while r[0] == 0x90:
        listing += r
        r = port.obex(packet(0x83))
    # The card's FAT gives short names back in capitals.
    if sorted(re.findall(rb'<file name="([^"]*)"', listing.lower())) != [b'a.txt', b'lost.txt']:
        raise Failure(f'{root}: listing after the replacement: {listing!r}')
    if b'kept' not in ask(packet(0x83, text_header(0x01, 'lost.txt')), 0xA0):
        raise Failure(f'{root}: lost.txt was not put back')
    for name in ('a.txt', 'lost.txt'):
        ask(packet(0x82, text_header(0x01, name)), 0xA0)
    ask(packet(0x85, bytes([3, 0])), 0xA0)
    ask(packet(0x82, text_header(0x01, 'obexrepl')), 0xA0)
    print(f'info: replaced a file in {root}, put a backup back', flush=True)


def step_info(phone):
    pos = len(phone.serial())
    emu('serial', phone.name, '--send', 'fw89 fs df /data\\r')
    m = phone.wait(pos, r'fs: df blocks (\d+) used (\d+) bsize (\d+)\n')
    total = int(m[1]) * int(m[3])
    time.sleep(0.5)
    port = Port(phone.run_dir / 'serial.pty')
    try:
        if b'OK' not in port.at('AT^SQWE=3'):
            raise Failure('AT^SQWE=3 refused')
        time.sleep(0.3)
        r = port.obex(packet(0x80, bytes([0x10, 0, 0x40, 0x06]) + header(0x46, FLEXMEM)))
        if r[0] != 0xA0 or r[7] != 0xCB:
            raise Failure(f'CONNECT: {r.hex()}')
        cap, free = info(port, 1), info(port, 2)
        card_cap, card_free = info(port, 1, '\\MMCard'), info(port, 2, '\\MMCard')
        if cap != total:
            raise Failure(f'capacity of Data {cap}, statfs says {total}')
        if not 0 < free <= cap or not 0 < card_free <= card_cap:
            raise Failure(f'free space: Data {free} of {cap}, MMCard {card_free} of {card_cap}')
        # The deepest path: a move across volumes is a copy and a delete.
        name = header(0x01, 'obexmv.txt'.encode('utf-16-be') + b'\0\0')
        for req, want in ((packet(0x85, bytes([2, 0]) + header(0x01, 'Data'.encode('utf-16-be') + b'\0\0')), 0xA0),
                          (packet(0x82, name + header(0x49, b'moved\n')), 0xA0)):
            if (r := port.obex(req))[0] != want:
                raise Failure(f'{req[:1].hex()}: {r.hex()}')
        tlv = b'\x34\x04move'
        for tag, path in ((0x35, '/Data/obexmv.txt'), (0x36, '/MMCard/obexmv.txt')):
            u = path.encode('utf-16-be')
            tlv += bytes([tag, len(u)]) + u
        if (r := port.obex(packet(0x82, header(0x4C, tlv))))[0] != 0xA0:
            raise Failure(f'move to the card: {r.hex()}')
        if port.obex(packet(0x82, name))[0] != 0xC4:
            raise Failure('/Data/obexmv.txt still there after the move')
        for root in ('Data', 'MMCard'):
            replace_file(port, root)
        if port.obex(packet(0x81))[0] != 0xA0:
            raise Failure('DISCONNECT refused')
        # The guard is a second of the phone's clock; the emulator's may run slower than the host's.
        time.sleep(2.5)
        port.write(b'+++')
        time.sleep(2.5)
        got = port.at('AT')
        if not got.endswith(b'AT\r\r\nOK\r\n'):
            raise Failure(f'after "+++": {got!r}')
        print(f'info: Data {cap} bytes, {free} free (statfs {total}); MMCard {card_cap}, {card_free} free; '
              'move to the card; "+++" back to AT', flush=True)
    finally:
        port.close()


def sieobex(phone, home, *args, ok=True):
    tool = Path(os.environ.get('FW89_SIEOBEX', '/workspace/sieobex')) / 'dist/index.js'
    r = subprocess.run(['node', str(tool), *[str(a) for a in args]], capture_output=True, text=True,
                       env=dict(os.environ, SIEOBEX_HOME=str(home)), timeout=300)
    out = r.stdout + r.stderr
    if ok and r.returncode:
        raise Failure(f'sieobex {" ".join(map(str, args))}: {out.strip()[-300:]}')
    if ok is False and not r.returncode:
        raise Failure(f'sieobex {" ".join(map(str, args))} should have failed: {out.strip()[-300:]}')
    return out


def names(listing):
    return {line.split()[-1] for line in listing.splitlines() if line.strip()}


def step_sieobex(phone, work):
    home = work / 'sieobex'
    shutil.rmtree(home, ignore_errors=True)
    up, down = work / 'up', work / 'down'
    make_upload(up)
    shutil.rmtree(down, ignore_errors=True)
    s = lambda *a, **k: sieobex(phone, home, *a, **k)  # noqa: E731
    s('connect', phone.run_dir / 'serial.pty')
    try:
        status = s('status')
        cap = re.search(r'capacity:\s+(\S+ \S+)', status)
        root = names(s('ls', '/'))
        if not {'Data', 'MMCard'} <= root:
            raise Failure(f'root: {sorted(root)}')
        card = names(s('ls', '/MMCard'))
        if not {'Music', 'Документы'} <= card:
            raise Failure(f'MMCard: {sorted(card)}')
        s('push', up, '/Data/obextest')
        listing = s('ls', '-l', '/Data/obextest', '/Data/obextest/sub', '/Data/obextest/sub/deeper')
        for want in (r'50000 .* big\.bin', r'\b6 .* a\.txt', r'\b0 .* empty\.dat', r'Ünïcødé\.txt',
                     r'^d\S* .* deeper'):
            if not re.search(want, listing, re.M):
                raise Failure(f'no {want!r} in\n{listing}')
        s('pull', '/Data/obextest', down)
        diff = subprocess.run(['diff', '-r', up, down], capture_output=True, text=True)
        if diff.returncode:
            raise Failure(f'pulled tree differs: {diff.stdout[-300:]}')
        if 'No such file' not in s('rm', '/Data/obextest/nosuch', ok=False):
            raise Failure('rm of a missing file: no "No such file"')
        if 'is a directory' not in s('rm', '/Data/obextest', ok=False):
            raise Failure('rm of a folder without -r: not refused')
        s('rm', '-r', '/Data/obextest')
        if 'obextest' in names(s('ls', '/Data')):
            raise Failure('/Data/obextest still there after rm -r')
        s('push', up / 'big.bin', '/MMCard/Music/big.bin')
        s('pull', '/MMCard/Music/big.bin', down / 'card.bin')
        if (down / 'card.bin').read_bytes() != (up / 'big.bin').read_bytes():
            raise Failure('the file pulled from the card differs')
        s('rm', '/MMCard/Music/big.bin')
        print(f'sieobex: status capacity {cap[1] if cap else "?"}; root {", ".join(sorted(root))}; '
              'push/ls/pull/rm of a tree in /Data and a file on the card', flush=True)
    finally:
        sieobex(phone, home, 'disconnect', ok=None)


def step_console(phone):
    # sieobex can't raise DTR on a pty and leaves without "+++": a console line takes the port back.
    time.sleep(1)
    pos = len(phone.serial())
    emu('serial', phone.name, '--send', 'fw89 fs ls /data\\r')
    phone.wait(pos, r'fs: ls done\n', 30)
    out = phone.serial()[pos:]
    if 'obextest' in out:
        raise Failure('/data/obextest still listed')
    card = phone.card / 'obexmv.txt'
    if not card.exists() or card.read_bytes() != b'moved\n':
        raise Failure('the moved file is not on the card')
    pos = len(phone.serial())
    emu('serial', phone.name, '--send', 'fw89 stack\\r')
    m = phone.wait(pos, r'fw89: stack (\d+) of (\d+)\n', 30)
    print(f'console: "fw89 fs ls /data" answered after the session; command thread (obexd) stack '
          f'peak {m[1]} of {m[2]} bytes', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: obex-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing debug image')
    p.add_argument('--stock', action='store_true', help='the sieobex step on the stock firmware')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'obex_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    work = ROOT / 'build' / f'obex-test-{a.board}{"-stock" if a.stock else ""}'
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    if a.stock:
        flash = Path(base).resolve()
    else:
        if not a.no_build:
            run(FW89 + ['build', '--board', a.board, '--debug'])
        out = ROOT / 'build' / f'{a.board}-debug'
        flash = work / 'flash.bin'
        run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base',
             Path(base).resolve(), '--image', out / f'fw89-{a.board}.img', '--out', flash,
             *data_image.args(a.board, out / 'gen/flashmap.json')], stdout=subprocess.DEVNULL)
    make_card(work / 'card')
    phone = Phone(a, flash)
    failure = None
    try:
        phone.boot(work / 'card', a.stock)
        if not a.stock:
            step_at(phone)
            step_info(phone)
        step_sieobex(phone, work)
        if not a.stock:
            step_console(phone)
    except (Failure, subprocess.SubprocessError) as e:
        failure = str(e)
    finally:
        phone.stop()
    if failure:
        print(f'FAIL {a.board}: {failure}')
        return 1
    print(f'PASS {a.board}: obex{" (stock)" if a.stock else ""}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
