#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Real FW89 shell, live log and screen over serial and native USB/IP."""
import argparse
import io
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

from PIL import Image
from keys_test import role_keys
from usb_test import (FW89, FW89IMG, Host, Phone, ROOT, console, data_image, emu, obex_test,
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
        # The native Linux client reads exactly the advertised payload on
        # a packet boundary. Its next IN request is for the next header.
        return self.transfer(self.adb_in, n)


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


def connect(port):
    # A native client writes a separate header and a multi-packet banner.
    send(port, b'CNXN', 0x1000001, 1024 * 1024,
         b'host::features=shell_v2,cmd,stat_v2,ls_v2,fixed_push_mkdir,sendrecv_v2;')
    op, _, _, data = read(port)
    assert op == b'CNXN' and b'FW89' in data, data


def control(port, command):
    names = command(60, b'shell:input keyevent --list').splitlines()
    assert len(names) == 29 and b'NUM4' in names and b'PTT' in names, names
    for key, status in [(b'--longpress NUM5', 0), (b'KEYCODE_DPAD_UP', 0), (b'19junk', 2)]:
        assert command(61, b'shell,v2,raw:input keyevent ' + key) == struct.pack('<BIB', 3, 1, status)
    send(port, b'OPEN', 62, 0, b'shell,v2,raw:fw89 adb control\0')
    op, peer, target, _ = read(port)
    assert op == b'OKAY' and target == 62
    buf = bytearray()

    def take(n):
        while len(buf) < n:
            op, source, target, data = read(port)
            assert (op, source, target) == (b'WRTE', peer, 62)
            assert struct.unpack_from('<BI', data) == (1, len(data) - 5), data[:30]
            buf.extend(data[5:])
            send(port, b'OKAY', 62, peer)
        result = bytes(buf[:n])
        del buf[:n]
        return result

    def write(data):
        send(port, b'WRTE', 62, peer, struct.pack('<BI', 0, len(data)) + data)
        assert read(port)[:3] == (b'OKAY', peer, 62)

    banner = b'FW89-CONTROL/1 ' + b' '.join(names) + b'\n'
    assert take(len(banner)) == banner
    write(b'fra')
    write(b'me\n')
    w, h, y, rows = struct.unpack('<4H', take(8))
    assert w in (132, 240) and h in (176, 320) and y == 0 and rows == h
    assert any(take(w * h * 2))
    write(b'down NUM4\nup NUM4\nframe\n')
    w2, h2, y, rows = struct.unpack('<4H', take(8))
    assert (w, h) == (w2, h2) and y + rows <= h
    take(w * rows * 2)
    write(b'down NUM5\n')
    send(port, b'CLSE', 62, peer)
    assert read(port)[0] == b'CLSE'
    assert b'ui-state:' in command(63, b'shell:fw89 ui-state')
    print('adb: key names, long press, control stream, full and partial frames passed', flush=True)


def internet(port, command):
    before = command(50, b'shell:fw89 net status')
    send(port, b'OPEN', 51, 0, b'shell,v2,raw:fw89 adb internet\0')
    op, peer, target, _ = read(port)
    assert op == b'OKAY' and target == 51

    def write(data):
        send(port, b'WRTE', 51, peer, struct.pack('<BI', 0, len(data)) + data)
        assert read(port)[:3] == (b'OKAY', peer, 51)

    buf = bytearray()

    def take(size):
        while len(buf) < size:
            op, source, target, data = read(port)
            assert (op, source, target) == (b'WRTE', peer, 51)
            assert struct.unpack_from('<BI', data) == (1, len(data) - 5), data
            buf.extend(data[5:])
            send(port, b'OKAY', 51, peer)
        result = bytes(buf[:size])
        del buf[:size]
        return result

    hello = b'FW89-INTERNET/1\n'
    write(hello[:4])
    write(hello[4:])
    assert take(len(hello)) == hello
    status = command(52, b'shell:fw89 net status')
    for line in (b'10.89.0.15/24 RUNNING', b'0.0.0.0/1 via 10.89.0.2',
                 b'128.0.0.0/1 via 10.89.0.2', b'dns 10.89.0.3'):
        assert line in status, status
    # Idle heartbeat, then a split length and a real ARP request from the gateway.
    arp = bytes.fromhex('ffffffffffff 52550a590002 0806 0001 0800 0604 0001 '
                        '52550a590002 0a590002 000000000000 0a59000f')
    write(b'\0\0\0')
    write(bytes([len(arp)]) + arp)
    reply = take(int.from_bytes(take(2), 'big'))
    assert reply[:42] == bytes.fromhex('52550a590002 02890000000f 0806 0001 0800 0604 0002 '
                                      '02890000000f 0a59000f 52550a590002 0a590002'), reply
    send(port, b'CLSE', 51, peer)
    assert read(port)[0] == b'CLSE'
    after = command(53, b'shell:fw89 net status')
    assert after == before, (before, after)
    print('adb: Internet gateway, ARP and network restoration passed', flush=True)


def check(port, screen=False, card=False, install=False):
    connect(port)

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

    if screen:
        internet(port, command)
        for index, cmd in [(4, b'exec:screencap'), (8, b'exec:screencap -p')]:
            png = command(index, cmd)
            assert png.endswith(b'\0\0\0\0IEND\xaeB\x60\x82'), len(png)
            image = Image.open(io.BytesIO(png))
            image.load()
            assert image.width and image.height and image.getbbox(), image.size
        assert b'still-connected' in command(9, b'exec:echo still-connected')
        print('adb: both screencap forms and following command passed', flush=True)

    assert b'Firmware:' in command(1, b'shell:fw89 help')
    assert b'ui-state:' in command(6, b'shell:fw89 ui-state')
    if install:
        invalid = [(b'bad.upd89', 1), (b'bad.pkg89', 1), (b'bad.bin', 2)]
        for index, (name, code) in enumerate(invalid, 40):
            failure = command(index, b'shell,v2,raw:fw89 install /data/test folder/' + name)
            assert b'install: FAIL' in failure and failure.endswith(b'\x03\x01\0\0\0' + bytes([code])), failure
        success = command(43, b"shell,v2,raw:fw89 install '/data/test folder/ssh.pkg89'")
        assert b'install: OK' in success and success.endswith(b'\x03\x01\0\0\0\0'), success
        print('adb: installed package and refused bad package and firmware', flush=True)
    # A stalled log consumer must not block another shell.
    send(port, b'OPEN', 2, 0, b'shell:fw89 dmesg -w\0')
    op, logs, _, _ = read(port)
    assert op == b'OKAY'
    op, _, _, data = read(port)
    assert op == b'WRTE' and data
    if screen and port.interfaces == 2:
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
        message = struct.pack('<4sI', tag, len(path)) + path + tail
        for offset in range(0, len(message), 4096):
            send(port, b'WRTE', 31, sync, message[offset:offset + 4096])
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
    if card:
        path = b'/card/FW89-123456789_SGOLD.upd89'
        # Fit a SYNC message in a single UART frame (1024 bytes).
        data = bytes(range(256)) * 2 + b'end'
        request(b'SEND', path + b',33188', struct.pack('<4sI', b'DATA', len(data)) +
                data + b'DONE' + bytes(4))
        assert take(8) == b'OKAY' + bytes(4)
        assert receive(path) == data
        print('adb: verified upload to the mounted FAT card passed', flush=True)
    # sieffs rejects rename over an existing file, unlike the host filesystem.
    path = b'data/adb test.bin'
    # Exercise back-to-back full USB messages and a final short packet.
    payload = bytes(range(256)) * (32 if screen else 1)
    for data in (b'original', payload, b'', b'replaced'):
        body = struct.pack('<4sI', b'DATA', len(data)) + data if data else b''
        dest = path if data == b'replaced' else b'/' + path
        request(b'SEND', dest + b',33188', body + b'DONE' + bytes(4))
        tag, size = struct.unpack('<4sI', take(8))
        assert (tag, size) == (b'OKAY', 0), (tag, take(size))
        assert receive(path) == data
    send(port, b'CLSE', 31, sync)
    assert read(port)[0] == b'CLSE'
    assert b'alive' in command(32, b'shell:echo alive')
    if screen:
        control(port, command)
        assert command(5, b'shell,v2,raw:input keyevent UP') == b'\x03\x01\0\0\0\0'


def check_saved_switches(phone, device, connector, keys):
    """Boot the same flash with disk sharing off, then with both functions off."""
    name = phone.name
    for adb in (True, False):
        emu.stop(name, quiet=True)
        shutil.copyfile(phone.run_dir / 'flash.bin', phone.flash)
        emu.start(name, device, phone.flash, serial=True, accessory='data-cable',
                  usb_ip='127.0.0.1:0', rw=True, sim=emu.sim_args('none'))
        phone.wait(0, 'fw89_main: ui 0')
        console(phone, 'fw89 adb status')
        phone.wait(0, f'adb: usb={int(adb)}', 10)
        console(phone, 'fw89 test-cfg trace=1')
        phone.wait(0, 'test-cfg: OK', 10)
        emu.monitor(name, connector + 'usb-cable')
        phone.wait(0, 'ui: shown usb/usb', 20)
        emu.phone_sleep(name, 1)
        if not adb:
            assert 'usb: pull-up requested' not in phone.serial()
            emu.key(name, keys['center'])  # re-enable ADB from charge only
        phone.wait(0, 'usb: ADB attached', 10)
        usb = USB(usb_ip_port(name), disks=False)
        try:
            usb.adb_in, usb.adb_out = usb.in_ep, usb.out_ep
            connect(usb)
            if adb:
                emu.key(name, keys['center'])
                phone.wait(0, 'usb: detached', 10)
                emu.phone_sleep(name, 2)
        finally:
            usb.sock.close()
    print('adb: ADB only and charge only survived restart, switches still usable', flush=True)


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
            tree = Path(work) / 'data'
            tree.mkdir()
            folder = tree / 'test folder'
            folder.mkdir()
            for suffix in ('upd89', 'pkg89', 'bin'):
                (folder / f'bad.{suffix}').write_bytes(b'bad')
            shutil.copy(ROOT / 'build/sgold/packages/ssh.pkg89', folder)
            # At 208 MHz the listing must still be active after the USB
            # dialog opens, the serial poll and the Down key release.
            for folder in range(16):
                path = tree / str(folder)
                path.mkdir()
                for i in range(250):
                    (path / f'item-{i}.txt').write_text('USB listing test\n')
            make_flash(a.board, base, flash, data=tree, disk=True)
        else:
            subprocess.run([FW89IMG, 'build-flash', '--flashmap', fmap, '--base', base,
                            '--image', out / f'fw89-{a.board}.img', '--out', flash,
                            *data_image.args(a.board, fmap)], check=True)
            data_image.install_default_packages(a.board, flash, fmap)
        phone = Phone(a, flash)
        card = None
        if a.board == 's75':
            card = Path(work) / 'card.img'
            subprocess.run(['mkfs.fat', '-F', '16', '-C', card, '16384'], check=True)
        try:
            emu.start(a.name, device, flash, serial=True, accessory='data-cable',
                      usb_ip='127.0.0.1:0', rw=a.board in SGOLD, sdcard=card,
                      sim=emu.sim_args('none') if a.board in SGOLD else ())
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
                check(serial, card=card is not None)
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
                if a.board in SGOLD:
                    # SET_CONFIGURATION and GET_MAX_LUN already completed. The
                    # serial wait polls at 200 ms and can miss the entire scan.
                    connect(usb)
                    phone.wait(0, 'adb: USB replied to CNXN')
                    log = phone.serial().split('adb: USB replied to CNXN', 1)[0]
                    assert 'usb: host configured' in log, 'disk listing never started'
                    assert 'usb: data ' not in log, 'ADB waited for disk listing'
                    print('adb: composite handshake during disk listing passed', flush=True)
                # A new server can connect without unplugging the cable.
                check(usb, screen=True)
            finally:
                usb.sock.close()
            if a.board in SGOLD:
                # Start another long listing, then stop sharing from its progress screen.
                connector = 'qom-set /machine/peripheral/IO_CONNECTOR accessory '
                pos = len(phone.serial())
                emu.monitor(a.name, connector + 'data-cable')
                phone.wait(pos, 'usb: detached')
                emu.phone_sleep(a.name, 2)
                console(phone, 'fw89 test-cfg trace=1')
                phone.wait(pos, 'test-cfg: OK', 10)
                pos = len(phone.serial())
                emu.monitor(a.name, connector + 'usb-cable')
                phone.wait(pos, 'usb: ADB attached')
                usb = USB(usb_ip_port(a.name), adb=True)
                try:
                    phone.wait(pos, 'ui: shown usb/usb', 10)
                    # emu.key normally waits an extra half-second after release.
                    # Press Centre before this short emulated scan can finish.
                    keys = role_keys(a.board)
                    emu.monitor(a.name, f"sendkey {keys['down']} 70")
                    emu.phone_sleep(a.name, .12)
                    emu.key(a.name, keys['center'])
                    phone.wait(pos, 'usb: detached')
                    # Stop can arrive during the pre-scan log flush or while
                    # walking /data. In both cases it never becomes a disk.
                    listing = phone.serial()[pos:]
                    assert 'usb: host configured' in listing and 'usb: data 0 sectors ro' in listing
                finally:
                    usb.sock.close()
                usb = USB(usb_ip_port(a.name), disks=False)
                try:
                    usb.adb_in, usb.adb_out = usb.in_ep, usb.out_ep
                    check(usb, screen=True, install=True)
                finally:
                    usb.sock.close()
                print('adb: stopped listing and reconnected with ADB only', flush=True)
                check_saved_switches(phone, device, connector, keys)
        finally:
            emu.stop(a.name, quiet=True)
    print('PASS ADB serial, USB, shell, logs, screen and key')


if __name__ == '__main__':
    main()
