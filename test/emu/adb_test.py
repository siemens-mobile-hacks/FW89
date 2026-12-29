#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Real FW89 shell, live log and screen over serial and native USB/IP."""
import argparse
import io
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

from PIL import Image
from usb_test import (FW89, FW89IMG, Host, Phone, ROOT, data_image, emu, obex_test,
                      SGOLD, make_flash, stock_accessory, usb_ip_port)

sys.path.insert(0, str(ROOT / 'tools'))
import adb_bridge  # noqa: E402


class Serial:
    def __init__(self, phone):
        self.port = obex_test.Port(phone.run_dir / 'serial.pty')
        self.tx = self.rx = 0
        self.buf = bytearray()
        self.port.read(0.1)
        self.port.write(b'fw89 adb serial\r')
        banner = b'FW89-ADB/1\n'
        reply = self.port.read(10, lambda b: banner in b)
        assert reply.endswith(banner), reply[-200:]

    def send(self, payload):
        header = struct.pack('<HH', len(payload), self.tx)
        self.tx += 1
        self.port.write(header + struct.pack('<I', zlib.crc32(header + payload)) + payload)

    def take(self, n):
        while len(self.buf) < n:
            chunk = self.port.read(8, lambda b: len(b) >= n - len(self.buf))
            assert chunk, ('serial timeout', len(self.buf), n)
            self.buf.extend(chunk)
        body = bytes(self.buf[:n])
        del self.buf[:n]
        return body

    def receive(self, n):
        result = b''
        while len(result) < n:
            h = self.take(8)
            size, seq, crc = struct.unpack('<HHI', h)
            body = self.take(size)
            assert seq == self.rx and zlib.crc32(h[:4] + body) == crc
            self.rx += 1
            result += body
        assert len(result) == n
        return result


class USB(Host):
    def send(self, data):
        self.transfer(self.adb_out, data)

    def receive(self, n):
        data = self.transfer(self.adb_in, n)
        if not n % 64:
            self.transfer(self.adb_in, 0)
        return data


def send(port, op, a, b, body=b''):
    magic = int.from_bytes(op, 'little') ^ 0xffffffff
    port.send(struct.pack('<4s5I', op, a, b, len(body), sum(body), magic))
    if body:
        port.send(body)


def read(port):
    op, a, b, n, check, magic = struct.unpack('<4s5I', port.receive(24))
    assert magic == int.from_bytes(op, 'little') ^ 0xffffffff and n <= 4096
    data = port.receive(n) if n else b''
    assert check == sum(data)
    return op, a, b, data


def check(port, screen=False):
    send(port, b'CNXN', 0x1000000, 4096, b'host::features=shell_v2;')
    op, _, _, data = read(port)
    assert op == b'CNXN' and b'FW89' in data, data

    def command(index, cmd):
        send(port, b'OPEN', index, 0, cmd + b'\0')
        op, peer, target, _ = read(port)
        assert op == b'OKAY' and target == index, (op, peer, target)
        output = bytearray()
        while True:
            op, source, target, data = read(port)
            assert source == peer and target == index
            if op == b'CLSE':
                send(port, b'CLSE', index, peer)
                return bytes(output)
            assert op == b'WRTE'
            output.extend(data)
            send(port, b'OKAY', index, peer)

    assert b'Firmware:' in command(1, b'shell:fw89 help')
    assert b'ui-state:' in command(6, b'shell:fw89 ui-state')
    # A stalled log consumer must not block another shell.
    send(port, b'OPEN', 2, 0, b'shell:fw89 dmesg -w\0')
    op, logs, _, _ = read(port)
    assert op == b'OKAY'
    op, _, _, data = read(port)
    assert op == b'WRTE' and data
    if screen:
        port.ready(0)
        assert len(port.command(0, bytes.fromhex('28000000000000000100'), 512)) == 512
    result = command(3, b'shell:echo adb-ready')
    assert b'adb-ready' in result, result
    send(port, b'CLSE', 2, logs)
    assert read(port)[0] == b'CLSE'
    if not screen:
        assert b'listening' in command(7, b'shell:fw89 httpd start 8989')
        assert b'running' in command(8, b'shell:fw89 httpd status')
        assert b'stopped' in command(9, b'shell:fw89 httpd stop')
        for index in range(10, 30):
            assert b'alive' in command(index, b'shell:echo alive')

    send(port, b'OPEN', 31, 0, b'sync:\0')
    op, sync, target, _ = read(port)
    assert op == b'OKAY' and target == 31
    response = bytearray()

    def take(n):
        while len(response) < n:
            op, source, target, body = read(port)
            assert (op, source, target) == (b'WRTE', sync, 31)
            response.extend(body)
            send(port, b'OKAY', 31, sync)
        result = bytes(response[:n])
        del response[:n]
        return result

    def request(tag, path, tail=b''):
        send(port, b'WRTE', 31, sync, struct.pack('<4sI', tag, len(path)) + path + tail)
        assert read(port)[:3] == (b'OKAY', sync, 31)

    for path in (b'data/fw89var', b'/data/fw89var'):
        request(b'STAT', path)
        tag, mode, _, _ = struct.unpack('<4sIII', take(16))
        assert tag == b'STAT' and mode & 0o40000, (tag, mode)
        request(b'LIST', path)
        names = []
        while True:
            tag, _, _, _, size = struct.unpack('<4sIIII', take(20))
            if tag == b'DONE':
                break
            assert tag == b'DENT'
            names.append(take(size))
        assert b'logs' in names, names

    def receive(path):
        request(b'RECV', path)
        content = bytearray()
        while True:
            tag, size = struct.unpack('<4sI', take(8))
            if tag == b'DONE':
                return content
            data = take(size)
            assert tag == b'DATA', data
            content.extend(data)

    assert b'fw89_main:' in receive(b'data/fw89var/logs/dmesg.log')
    # sieffs rejects rename over an existing file, unlike the host filesystem.
    path = b'data/adb test.bin'
    for data in (b'original', bytes(range(256)), b'', b'replaced'):
        body = struct.pack('<4sI', b'DATA', len(data)) + data if data else b''
        request(b'SEND', b'/' + path + b',33188', body + b'DONE' + bytes(4))
        tag, size = struct.unpack('<4sI', take(8))
        assert (tag, size) == (b'OKAY', 0), (tag, take(size))
        assert receive(path) == data
    send(port, b'CLSE', 31, sync)
    assert read(port)[0] == b'CLSE'
    assert b'alive' in command(32, b'shell:echo alive')
    if screen:
        image = Image.open(io.BytesIO(command(4, b'exec:screencap -p')))
        image.load()
        assert image.width and image.height and image.getbbox(), image.size
        assert command(5, b'shell,v2,raw:input keyevent UP') == b'\x03\x01\0\0\0\0'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--board', required=True)
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    a = parser.parse_args()
    if not a.no_build:
        target = 'sgold' if a.board in SGOLD else a.board
        subprocess.run(FW89 + ['build', '--board', target], check=True)
    out = ROOT / 'build' / a.board
    fmap = out / 'gen/flashmap.json'
    with tempfile.TemporaryDirectory(prefix=a.name, dir=ROOT / 'build') as work:
        flash = Path(work) / 'flash.bin'
        device = stock_accessory.device_of(a.board, work)
        base = os.environ['FW89_FULLFLASH_' + a.board.upper()]
        if a.board in SGOLD:
            make_flash(a.board, base, flash, disk=True)
        else:
            subprocess.run([FW89IMG, 'build-flash', '--flashmap', fmap, '--base', base,
                            '--image', out / f'fw89-{a.board}.img', '--out', flash,
                            *data_image.args(a.board, fmap)], check=True)
            data_image.install_default_packages(a.board, flash, fmap)
        phone = Phone(a, flash)
        try:
            emu.start(a.name, device, flash, serial=True, accessory='data-cable', usb_ip='127.0.0.1:0')
            phone.wait(0, 'fw89_main: ui 0')
            if a.board in SGOLD:
                with adb_bridge.serial.Serial(str(phone.run_dir / 'serial.pty'), 115200, timeout=.02) as port:
                    adb_bridge.negotiate(port, None, 460800, chunk_size=63)
                    port.write(adb_bridge.frame(0, b''))
                    assert adb_bridge.exact(port, 8, 3) == adb_bridge.frame(0, b'')
                    port.write(b'\xff' * 8)
                    port.flush()
                emu.phone_sleep(a.name, 0.3)
                print('adb: UART v2 negotiation and heartbeat passed', flush=True)
            serial = Serial(phone)
            try:
                check(serial)
                print('adb: UART shell and log passed', flush=True)
                serial.port.write(b'\xff' * 8)
                emu.phone_sleep(a.name, 0.3)
                serial.port.write(b'fw89 adb status\r')
                phone.wait(0, 'adb: usb=1')
            finally:
                serial.port.close()
            emu.monitor(a.name, 'qom-set /machine/peripheral/IO_CONNECTOR accessory usb-cable')
            phone.wait(0, 'usb: ADB attached')
            usb = USB(usb_ip_port(a.name), adb=True)
            try:
                check(usb, screen=True)
            finally:
                usb.sock.close()
        finally:
            emu.stop(a.name, quiet=True)
    print('PASS ADB serial, USB, shell, logs, screen and key')


if __name__ == '__main__':
    main()
