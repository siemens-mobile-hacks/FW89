#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run a kit's real BSP and ram89 Node loaders against a synthetic serial peer."""

import argparse
import hashlib
import os
from pathlib import Path
import pty
import select
import struct
import subprocess
import tempfile
import time
import tty
import zlib


def read(fd, count):
    data = bytearray()
    while len(data) < count:
        if not select.select([fd], [], [], 5)[0]:
            raise RuntimeError(f'timed out after {len(data)} of {count} bytes')
        data.extend(os.read(fd, count - len(data)))
    return data


def send(fd, data):
    while data:
        data = data[os.write(fd, data):]


def image(path):
    data = bytearray(256)
    struct.pack_into('<8sI', data, 4, b'PMB8876', 0xb0000000)
    data[64:68] = b'FW89'
    data[0x50] = 4
    struct.pack_into('<I', data, 0x5c, len(data))
    data[0x64:0x84] = hashlib.sha256(data).digest()
    path.write_bytes(data)


def reply(fd, mode, ack):
    assert read(fd, 2) == b'AT'
    send(fd, b'\xc0')
    start = read(fd, 1)
    while start == b'A':
        assert read(fd, 1) == b'T'
        start = read(fd, 1)
    assert start == b'0'
    read(fd, int.from_bytes(read(fd, 2), 'little') + 1)
    if mode == 'bsl':
        send(fd, b'Bsl error\0tail')
        return
    info = struct.pack('<BBH', 2, 0, 8192)
    send(fd, b'\xc1' + info + struct.pack('<I', zlib.crc32(info)))
    for i in range(5):
        packet = read(fd, 25)
        assert packet[:2] == b'\x89W'
        read(fd, int.from_bytes(packet[3:5], 'little'))
        if mode == 'write' or (i == 0 and mode == 'recovered'):
            send(fd, b'first\x00write' if not i else b'later')
        else:
            send(fd, b'\xc1')
            break
    else:
        return
    assert read(fd, 25)[:2] == b'\x89G'
    if mode == 'execute':
        send(fd, b'crash')
        time.sleep(.04)
        send(fd, b'\0\xff\x1bextra')
        return
    send(fd, b'\xc1')
    if mode == 'ready':
        send(fd, b'wrong frame!trailing')
    elif mode == 'short':
        send(fd, b'part')
    elif mode.startswith('ram-'):
        send(fd, ack[0])
        for i in range(5):
            packet = read(fd, 8)
            assert packet[:4] == b'V\x890\x01'
            read(fd, int.from_bytes(packet[4:], 'little') + 4)
            if mode == 'ram-block' or (i == 0 and mode == 'ram-recovered'):
                send(fd, b'first error!\0tail' if not i else b'another nack')
            else:
                send(fd, ack[1])
                break
        else:
            return
        assert read(fd, 20)[:4] == b'V\x891\x02'
        if mode == 'ram-go':
            send(fd, b'invalid ack!\x00tail')
        else:
            send(fd, ack[2] + b'done\n\0')
    elif mode == 'command':
        send(fd, b'# HOST-C')
        time.sleep(.04)
        send(fd, b'MD: UNKNOWN\n# HOST-CMD: WAIT 9000\n')
    elif mode == 'split':
        send(fd, b'prior\npartial')
        time.sleep(.04)
        send(fd, b' line\x00bad')
        time.sleep(.04)
        send(fd, b'\xff\x1bmore')
    elif mode == 'trickle':
        send(fd, b'bad\x00')
    elif mode == 'cap':
        send(fd, b'a\0' + b'z' * 10238 + b'NO-OVERFLOW')
    elif mode == 'utf8':
        send(fd, 'тест\0'.encode())
    else:
        send(fd, b'done\n\0')


def check(kit, payload, mode, expected, ack):
    wire, serial = pty.openpty()
    tty.setraw(serial)
    ram = mode.startswith('ram-') or mode in ('ready', 'short')
    script = kit / ('ram89/ram89.mjs' if ram else 'bsp/boot.sh')
    proc = subprocess.Popen([script, '-d', os.ttyname(serial), '--speed', '115200', payload],
                            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        reply(wire, mode, ack)
        if mode == 'trickle':
            start = time.monotonic()
            while proc.poll() is None and time.monotonic() - start < 4:
                send(wire, b'.')
                time.sleep(.08)
            assert 1.8 <= time.monotonic() - start < 3.5, 'unbounded or premature capture'
        out, err = proc.communicate(timeout=5)
        assert proc.returncode == (1 if expected else 0), (mode, out, err[:700])
        if expected:
            assert expected in err and err.count(b'Unexpected payload (') == 1, (mode, err[:700])
            assert b'NO-OVERFLOW' not in err and b'\0' not in err and b'\x1b' not in err
            if mode == 'cap':
                assert b'(10240 bytes,' in err and b'z' * 10239 not in err
        else:
            assert out == b'done\n' and b'Unexpected payload' not in err, (out, err[:700])
        print('PASS', mode, flush=True)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(wire)
        os.close(serial)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kit', type=Path, required=True)
    kit = parser.parse_args().kit.resolve()
    xxh = kit / 'bsp/host/node_modules/@sie-js/serial/dist/src/xxh32.js'
    js = """import {xxh32} from './xxh32.js';
        for (let i = 0; i < 3; ++i) {
            const b = Buffer.from([86,137,128,i,0,0,0,0,0,0,0,0]);
            b.writeUInt32LE(xxh32(Buffer.alloc(0), xxh32(b.subarray(0,8))),8);
            console.log(b.toString('hex'));
        }"""
    ack = [bytes.fromhex(line) for line in subprocess.check_output(
        ['node', '--input-type=module', '-e', js], cwd=xxh.parent, text=True).splitlines()]
    cases = {
        'clean': None, 'recovered': None, 'ram-recovered': None,
        'bsl': rb'Bsl error\x00tail', 'write': rb'first\x00write',
        'execute': rb'crash\x00\xff\x1bextra', 'ready': b'wrong frame!trailing',
        'short': b'(4 bytes, limit 10240):\npart\n', 'ram-block': rb'first error!\x00tail',
        'ram-go': rb'invalid ack!\x00tail', 'command': b'# HOST-CMD: UNKNOWN\n# HOST-CMD: WAIT 9000',
        'split': rb'partial line\x00bad\xff\x1bmore', 'utf8': 'тест'.encode() + rb'\x00',
        'trickle': rb'bad\x00...', 'cap': rb'a\x00' + b'z' * 10238,
    }
    with tempfile.TemporaryDirectory() as tmp:
        payload = Path(tmp) / 'test.bin'
        image(payload)
        for mode, expected in cases.items():
            check(kit, payload, mode, expected, ack)


if __name__ == '__main__':
    main()
