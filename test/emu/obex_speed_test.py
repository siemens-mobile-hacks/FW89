#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""OBEX speed negotiation (doc/obex.md "Speed", D128, D129) in the emulator, for one board.

Boots FW89 (el71: the debug image; s66: the SGOLD image packaged into the stock flash) and talks
to the serial port through the bridge's serial-io.sock, a socket that, unlike the pty, takes DTR,
so sieobex negotiates as on a cable:
  at        AT+IPR=? lists the speeds (the stock NewSGold list and D129's faster ones), AT+IPR?
            is 0, AT+IPR=1000000 is ERROR;
  fallback  AT+IPR=<fastest> and then silence: back at 115200 (AT+IPR? 0) after 3 s;
  escape    a session at the fastest speed, CONNECT and DISCONNECT, "+++": ^SQWE: 0, +IPR: 0;
  unplug    (el71) the speed set, the data cable out and in again: ^SQWE: 2, +IPR: 0;
  sieobex   sieobex ($FW89_SIEOBEX or /workspace/sieobex, a version with speed negotiation)
            connects at 115200 and then at the fastest speed, each time pushing and pulling the
            same file; status shows the negotiated speed; afterwards AT+IPR? is 0 again.
The emulator paces the phone's side of the port at the programmed speed, but not the host's side
(doc/emu-gaps/2026-12-18-host-serial-speed-not-modelled.md): a wrong speed can't be made here, so
"fallback" uses silence. Prints "at:", "fallback:", "escape:", "unplug:" and "sieobex:" lines,
then "PASS <board>: obex speed" or a FAIL line. The instance is stopped.

  test/emu/obex_speed_test.py --board el71|s66 [--name N] [--no-build] [--base FULLFLASH]
"""
import argparse
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path

import data_image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')
FLEXMEM = bytes.fromhex('6b01cb31410611d49a770050da3f471f')

# The stock NewSGold list and the faster speeds of D129, on both families
FW89_SPEEDS = (1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 200000, 230400, 400000, 460800,
               526600, 614400, 737300, 812500, 921600, 1228800, 1500000, 1625000, 2000000,
               3000000, 3250000)
SPEEDS = {'el71': FW89_SPEEDS, 's66': FW89_SPEEDS}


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
    """The phone's serial port through serial-io.sock."""

    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX)
        self.s.connect(str(path))
        self.s.settimeout(0.05)

    def close(self):
        self.s.close()

    def read(self, seconds, until=None):
        out, end = b'', time.monotonic() + seconds
        while time.monotonic() < end and not (until and until(out)):
            try:
                out += self.s.recv(65536)
            except socket.timeout:
                pass
        return out

    def write(self, data):
        self.s.sendall(data)

    def at(self, line, expect=rb'\r\n(OK|ERROR)\r\n'):
        self.read(0.1)
        self.write(line.encode() + b'\r')
        got = self.read(10, lambda b: re.search(expect, b))
        # The phone switches after its answer: the next line waits until it has.
        time.sleep(0.3)
        return got

    def expect(self, line, *want):
        got = self.at(line)
        for w in want:
            if w.encode() not in got:
                raise Failure(f'{line}: {got!r}, expected {w!r}')
        return got

    def obex(self, packet):
        self.write(packet)
        got = self.read(10, lambda b: len(b) >= 3 and len(b) >= struct.unpack('>H', b[1:3])[0])
        if len(got) < 3:
            raise Failure(f'no OBEX response to {packet[:4].hex()}: {got!r}')
        return got


def packet(op, body=b''):
    return bytes([op]) + struct.pack('>H', 3 + len(body)) + body


class Phone:
    def __init__(self, a, flash):
        self.a = a
        self.flash = flash
        self.name = a.name or f'obex-speed-{a.board}'
        self.run_dir = ROOT / 'build/run' / self.name
        self.running = False

    def serial(self):
        p = self.run_dir / 'serial.log'
        return p.read_bytes().decode('utf-8', 'replace').replace('\r', '') if p.exists() else ''

    def wait(self, pattern, timeout=180):
        end = time.monotonic() + timeout
        while not (m := re.search(pattern, self.serial())):
            if time.monotonic() > end:
                raise Failure(f'no {pattern!r} within {timeout} s')
            time.sleep(0.2)
        return m

    def boot(self):
        extra = ['--rw', '--sim', 'none'] if self.a.board == 's66' else []
        emu('start', self.name, '--device', f'siemens-{self.a.board}', '--flash', self.flash,
            '--serial', *extra)
        self.running = True
        if self.a.board == 's66':
            self.wait(r'fw89_main: ui \d')
        else:
            self.wait(r'fw89_main: bus (OK|FAIL)')
            out = self.serial()
            if 'END held at start' in out and 'END released' not in out:
                emu('key', self.name, 'f4:120')
                self.wait(r'input: END released\n', 30)
        time.sleep(2)

    def port(self):
        return Port(self.run_dir / 'serial-io.sock')

    def stop(self):
        if self.running:
            emu('stop', self.name, check=False)
            self.running = False


def step_at(port, speeds):
    want = '+IPR: (0,' + ','.join(map(str, speeds)) + ')'
    port.expect('AT+IPR=?', want, 'OK')
    port.expect('AT+IPR?', '+IPR: 0', 'OK')
    port.expect('AT+IPR=1000000', 'ERROR')
    print(f'at: AT+IPR=? lists {len(speeds)} speeds up to {speeds[-1]}, AT+IPR? 0', flush=True)


def step_fallback(port, top):
    port.expect(f'AT+IPR={top}', 'OK')
    time.sleep(8)
    port.expect('AT+IPR?', '+IPR: 0', 'OK')
    print(f'fallback: AT+IPR={top}, then silence: AT+IPR? 0', flush=True)


def step_escape(port, top):
    port.expect(f'AT^SQWE=0;+IPR={top}', 'OK')
    port.expect('AT+IPR?', f'+IPR: {top}', 'OK')
    port.expect('AT^SQWE=3', 'OK')
    r = port.obex(packet(0x80, bytes([0x10, 0, 0x40, 0x06]) + bytes([0x46, 0, 19]) + FLEXMEM))
    if r[0] != 0xA0:
        raise Failure(f'CONNECT at {top}: {r.hex()}')
    if port.obex(packet(0x81))[0] != 0xA0:
        raise Failure(f'DISCONNECT at {top}')
    time.sleep(2.5)
    port.write(b'+++')
    time.sleep(2.5)
    port.expect('AT^SQWE?;+IPR?', '^SQWE: 0', '+IPR: 0', 'OK')
    print(f'escape: CONNECT and DISCONNECT at {top}, "+++": ^SQWE: 0, +IPR: 0', flush=True)


def step_unplug(phone, port, top):
    if phone.a.board == 's66':
        print('unplug: skipped, the SGOLD images read no accessory lines (sgold-parity.md P12)',
              flush=True)
        return
    port.expect(f'AT+IPR={top}', 'OK')
    port.expect('AT+IPR?', f'+IPR: {top}', 'OK')
    accessory = '/machine/peripheral/IO_CONNECTOR'
    emu('mon', phone.name, f'qom-set {accessory} accessory none')
    time.sleep(4)
    emu('mon', phone.name, f'qom-set {accessory} accessory data-cable')
    time.sleep(2)
    port.expect('AT^SQWE?;+IPR?', '^SQWE: 2', '+IPR: 0', 'OK')
    print(f'unplug: at {top}, the cable out and in: ^SQWE: 2, +IPR: 0', flush=True)


SIEOBEX = Path(os.environ.get('FW89_SIEOBEX', '/workspace/sieobex')) / 'dist/index.js'


def sieobex(home, *args, check=True):
    r = subprocess.run(['node', str(SIEOBEX), *[str(a) for a in args]], capture_output=True,
                       text=True, env=dict(os.environ, SIEOBEX_HOME=str(home)), timeout=600)
    out = r.stdout + r.stderr
    if check and r.returncode:
        raise Failure(f'sieobex {" ".join(map(str, args))}: {out.strip()[-300:]}')
    return out


def transfer(phone, work, top, negotiate):
    home = work / ('sieobex-fast' if negotiate else 'sieobex-slow')
    shutil.rmtree(home, ignore_errors=True)
    up, down = work / 'up.bin', work / 'down.bin'
    down.unlink(missing_ok=True)
    s = lambda *a: sieobex(home, *a)  # noqa: E731
    s('connect', f'unix://{phone.run_dir / "serial-io.sock"}',
      *([] if negotiate else ['--no-negotiate']))
    try:
        status = s('status')
        want = f'({top} baud, negotiated from 115200)' if negotiate else '(115200 baud)'
        if want not in status:
            raise Failure(f'status: no {want!r} in\n{status}')
        t0 = time.monotonic()
        s('push', up, '/Data/speedtest.bin')
        t1 = time.monotonic()
        s('pull', '/Data/speedtest.bin', down)
        t2 = time.monotonic()
        if down.read_bytes() != up.read_bytes():
            raise Failure('the pulled file differs')
        s('rm', '/Data/speedtest.bin')
    finally:
        sieobex(home, 'disconnect', check=False)
    return t1 - t0, t2 - t1


def step_sieobex(phone, work, top):
    if '--max-baudrate' not in sieobex(work, 'connect', '--help', check=False):
        print(f'sieobex: skipped, {SIEOBEX} has no speed negotiation (set FW89_SIEOBEX)',
              flush=True)
        return
    size = 256 * 1024
    (work / 'up.bin').write_bytes(bytes((i * 131 + (i >> 9)) & 0xFF for i in range(size)))
    slow = transfer(phone, work, top, False)
    time.sleep(1)
    fast = transfer(phone, work, top, True)
    time.sleep(1)
    port = phone.port()
    try:
        port.expect('AT+IPR?', '+IPR: 0', 'OK')
    finally:
        port.close()
    kb = size / 1024
    print(f'sieobex: {kb:.0f} KB push/pull at 115200 {slow[0]:.1f}/{slow[1]:.1f} s, at {top} '
          f'{fast[0]:.1f}/{fast[1]:.1f} s (host clock); AT+IPR? 0 after the session', flush=True)


def flash_image(a, work, base):
    flash = work / 'flash.bin'
    if a.board == 's66':
        from tools.sgold.full import package
        if not a.no_build:
            run(FW89 + ['build', '--board', 'sgold-132x176'])
        image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
        package('s66', Path(base).read_bytes(), image, flash)
        return flash
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    out = ROOT / 'build' / f'{a.board}-debug'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base',
         Path(base).resolve(), '--image', out / f'fw89-{a.board}.img', '--out', flash,
         *data_image.args(a.board, out / 'gen/flashmap.json')], stdout=subprocess.DEVNULL)
    return flash


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=sorted(SPEEDS))
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: obex-speed-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'obex_speed_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    work = ROOT / 'build' / f'obex-speed-test-{a.board}'
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    speeds = SPEEDS[a.board]
    top = speeds[-1]
    phone = Phone(a, flash_image(a, work, base))
    failure = None
    try:
        phone.boot()
        port = phone.port()
        try:
            step_at(port, speeds)
            step_fallback(port, top)
            step_escape(port, top)
            step_unplug(phone, port, top)
        finally:
            port.close()
        step_sieobex(phone, work, top)
    except (Failure, OSError, subprocess.SubprocessError) as e:
        failure = str(e)
    finally:
        phone.stop()
    if failure:
        print(f'FAIL {a.board}: {failure}')
        return 1
    print(f'PASS {a.board}: obex speed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
