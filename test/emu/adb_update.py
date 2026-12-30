#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""RAM uploads over a real FW89 USB shell. Run with CHECK_TESTS=adb-update."""
import argparse
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

from adb_test import (FW89, Phone, ROOT, SGOLD, USB, connect, emu, make_flash, read, send,
                      stock_accessory, usb_ip_port)
import upd89
from sgold import contract, update
from update_test import NEW, OLD


def transfer(port, index, data, raw=b'', fault=None, direct=False):
    cmd = b'install -' if direct else b'install-ram'
    send(port, b'OPEN', index, 0, b'shell,v2,raw:fw89 ' + cmd + b'\0')
    op, peer, target, _ = read(port)
    assert (op, target) == (b'OKAY', index)
    output = bytearray()

    def receive():
        op, source, target, body = read(port)
        assert (source, target) == (peer, index)
        if op == b'WRTE':
            kind, length = struct.unpack_from('<BI', body)
            assert length == len(body) - 5
            if kind == 1:
                output.extend(body[5:])
            send(port, b'OKAY', index, peer)
        return op

    def expect(text):
        while text not in output:
            assert receive() == b'WRTE', output
        output.clear()

    def write(part, kind=0):
        send(port, b'WRTE', index, peer, struct.pack('<BI', kind, len(part)) + part)
        while (op := receive()) != b'OKAY':
            assert op == b'WRTE', output

    if direct:
        for i in range(0, len(data), 4091):
            write(data[i:i+4091])
        write(b'', 4)  # shell-v2 CLOSE_STDIN, as sent by adb shell -T with redirected input
    else:
        expect(b'FW89-INSTALL/1\n')
        write(struct.pack('<4I', len(data), zlib.crc32(data) ^ (fault == 'crc'), len(raw), zlib.crc32(raw)))
        expect(b'READY\n')
        if fault == 'disconnect':
            write(data[:5])
            send(port, b'CLSE', index, peer)
            assert receive() == b'CLSE'
            return
        for pos in range(0, len(data), 131072):
            if pos:
                expect(b'NEXT\n')
            part = data[pos:pos+131072]
            for i in range(0, len(part), 4091):
                write(part[i:i+4091])
        if fault != 'crc':
            expect(b'RECEIVED\n')
            write(b'NO!\n' if fault == 'cancel' else b'GO!\n')
    if not fault:
        expect(b'install: update starting')
        return
    while receive() != b'CLSE':
        pass
    assert b'install: FAIL' in output, output


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--name', required=True)
    ap.add_argument('--board', choices=['s66', 's75', 'el71'], required=True)
    ap.add_argument('--stdin', action='store_true')
    ap.add_argument('--no-build', action='store_true')
    a = ap.parse_args()
    sgold = a.board in SGOLD
    if not a.no_build:
        subprocess.run(FW89 + ['build', '--board', 'sgold' if sgold else a.board], check=True)
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as work:
        path = Path(work) / 'flash.bin'
        make_flash(a.board, os.environ['FW89_FULLFLASH_' + a.board.upper()], path)
        phone = Phone(a, path)
        device = stock_accessory.device_of(a.board, work)
        if sgold:
            full = (ROOT / 'build/sgold/fw89-sgold.img').read_bytes()
            at = contract.BODY
            image = contract.seal(full[at-contract.START:-16].replace(OLD, NEW))
        else:
            at = contract.START
            image = bytearray((ROOT / f'build/{a.board}/fw89-{a.board}.img').read_bytes().replace(OLD, NEW))
            image[100:132] = bytes(32)
            image[100:132] = hashlib.sha256(image).digest()
        archive = Path(work) / 'update.upd89'
        raw = b''
        if a.stdin and a.board != 'el71':
            packed = bytes(image) + b'\xff' * 64
        elif sgold:
            update.pack(archive, contract.image(full[:contract.SECTOR], image), 'test')
            packed = archive.read_bytes()
        elif a.stdin:
            upd89.pack(archive, 'FW89', 'test', '', [], [(at, bytes(image))])
            packed = archive.read_bytes()
        else:
            compressor = zlib.compressobj(9, wbits=-15)
            packed, raw = compressor.compress(image) + compressor.flush(), image
        assert NEW in image
        try:
            emu.start(a.name, device, path, serial=True, accessory='data-cable', rw=True,
                      usb_ip='127.0.0.1:0', battery=4000, sim=emu.sim_args('none') if sgold else ())
            phone.wait(0, 'fw89_main: ui 0')
            emu.monitor(a.name, 'qom-set /machine/peripheral/IO_CONNECTOR accessory usb-cable')
            phone.wait(0, 'usb: ADB attached')
            usb = USB(usb_ip_port(a.name), adb=True)
            try:
                connect(usb)
                for i, fault in enumerate(('disconnect', 'cancel', 'crc', 'format'), 1):
                    transfer(usb, i, b'invalid archive', fault=fault)
                print('adb: interrupted, cancelled, bad CRC and invalid archive rejected', flush=True)
                if a.stdin:
                    transfer(usb, 5, image[:1024], fault='short', direct=True)
                    transfer(usb, 6, b'PK\x03\x04' + bytes(260), fault='format', direct=True)
                    bad = bytearray(image[:1024])
                    struct.pack_into('<I', bad, 4, contract.BASE + at + 256)
                    struct.pack_into('<I', bad, 92, len(bad))
                    transfer(usb, 7, bad, fault='digest', direct=True)
                    print('adb: raw truncated, invalid and damaged images rejected', flush=True)
                transfer(usb, 10, packed, raw, direct=a.stdin)
                print('adb: RAM update accepted', flush=True)
                phone.wait(0, 'updater: done')
                phone.wait(0, NEW.decode())
            finally:
                usb.sock.close()
            flashed = (phone.run_dir / 'flash.bin').read_bytes()
            assert flashed[at:at+len(image)] == image
            if sgold:
                contract.check_start(flashed[contract.START:contract.START+contract.SECTOR])
        finally:
            emu.stop(a.name, quiet=True)
    print('PASS RAM update, flash readback and restart')


if __name__ == '__main__':
    main()
