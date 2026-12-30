#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A PC initiates an encrypted OBEX FTP session over the private virtual radio."""

import argparse
from contextlib import ExitStack
from concurrent.futures import ThreadPoolExecutor
import os
import re
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from bluetooth_test import check_screen
from uidemo import EMU, ROOT, Phone, emu_ok, run

sys.path.insert(0, str(ROOT / 'tools/emu'))
from bt_nap import Nap  # noqa: E402
from bluemoon_peer import SGOLD, make_flash, put_files, start_args  # noqa: E402
from bt_peer import command, controller, peer, phone_address, read  # noqa: E402
import emu  # noqa: E402


def words(*values):
    return struct.pack('<' + 'H' * len(values), *values)


def be(value):
    return struct.pack('>H', value)


def be32(value):
    return value.to_bytes(4, 'big')


def frame(addr, kind, data=b''):
    length = bytes([len(data)*2+1]) if len(data) < 128 else words(len(data)*2)
    header = bytes([addr, kind]) + length
    crc = 255
    for b in header[:2] if kind & 0xef == 0xef else header:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ (0xe0 if crc & 1 else 0)
    return header + data + bytes([255 - crc])


class PC(Nap):
    key = None
    disconnecting = False
    reuse = False
    defer_pin = False
    pin_request = None
    early = ()
    remote = None
    bitpool = 53  # the highest that the phone offers as a speaker

    def serve(self, clock, until):
        """Answers the phone; what it sends else waits for whoever expects it."""
        while True:
            while select.select([self.sock], [], [], 0)[0]:
                if packet := self.pump():
                    self.early.append(packet)
            if clock.elapsed() >= until:
                return
            time.sleep(.01)

    def event(self, code, data):
        if code in (3, 5, 6, 8, 15, 22, 23):
            print(f'peer: HCI event {code:#04x} at {time.monotonic():.3f}', flush=True)
        if code == 0x16 and self.defer_pin:
            self.pin_request = data
            return
        if code == 0x18:
            self.key = data[6:22]
        if self.reuse:
            assert code != 0x16, 'unexpected PIN request on bonded reconnect'
            if code == 0x17:
                self.command(0x040b, data[:6] + self.key)
                return
        super().event(code, data)

    def pump(self):
        kind = read(self.sock, 1)[0]
        if kind == 4:
            code, n = read(self.sock, 2)
            data = read(self.sock, n)
            if code == 15 and len(data) == 4 and data[0]:
                opcode = int.from_bytes(data[2:], 'little')
                raise RuntimeError(f'HCI command {opcode:#06x} failed with status {data[0]:#04x}')
            if code in (3, 5, 8) and (data[0] or (code == 5 and not self.disconnecting)):
                raise RuntimeError(f'HCI event {code}: {data.hex()}')
            self.event(code, data)
        elif kind == 2:
            flags, n = struct.unpack('<HH', read(self.sock, 4))
            part = read(self.sock, n)
            if flags & 0xfff != self.handle:
                raise RuntimeError('wrong ACL handle')
            self.buffer.extend(part)
            if len(self.buffer) >= 4:
                length, cid = struct.unpack_from('<HH', self.buffer)
                if len(self.buffer) == 4 + length:
                    payload = bytes(self.buffer[4:])
                    self.buffer.clear()
                    if cid == 67 and self.remote and self.remote.asks(payload):
                        return None
                    return cid, payload
        else:
            raise RuntimeError(f'unknown H4 type {kind}')

    def recv(self, cid):
        while True:
            packet = self.early.pop(0) if self.early else self.pump()
            if packet:
                assert packet[0] == cid, packet
                return packet[1]

    def channel(self, psm, local, during_pairing=False):
        request_id = 37 if during_pairing else 1
        self.signal(2, request_id, words(psm, local))
        remote = None
        if during_pairing:
            pending = self.recv(1)
            remote = struct.unpack_from('<H', pending, 4)[0]
            assert pending == bytes([3, request_id]) + words(8, remote, local, 1, 1), pending
            assert not self.encrypted and self.pin_request
            self.defer_pin = False
            self.event(0x16, self.pin_request)
        done = set()
        while len(done) < 2:
            packet = self.recv(1)
            while packet:
                code, ident, size = struct.unpack_from('<BBH', packet)
                data, packet = packet[4:4+size], packet[4+size:]
                if code == 3:
                    dest, source, result, status = struct.unpack('<HHHH', data)
                    assert result == status == 0 and source == local and ident == request_id
                    if during_pairing:
                        assert self.encrypted and remote == dest
                    remote = dest
                    self.signal(4, 2, words(remote, 0, 0x0201, 1691))
                elif code == 4:
                    self.signal(5, ident, words(remote, 0, 0))
                    done.add(4)
                elif code == 5:
                    assert data == words(local, 0, 0)
                    done.add(5)
                else:
                    raise RuntimeError(f'L2CAP signal {code}')
        return remote

    def accept_channel(self, psm, local):
        req = self.recv(1)
        assert req[0] == 2 and req[4:] == words(psm, local)
        self.signal(3, req[1], words(local, local, 0, 0))
        self.signal(4, 30, words(local, 0, 0x0201, 672))
        cfg = self.recv(1)
        assert cfg[0] == 4
        self.signal(5, cfg[1], words(local, 0, 0))
        assert self.recv(1)[0] == 5

    def profiles(self, records):
        self.accept_channel(1, 65)
        assert self.encrypted
        assert self.recv(65) == bytes.fromhex('060001000d 3503191002 ffff 3503090001 00')
        self.send(65, bytes.fromhex('070001') + be(len(records) + 3) + be(len(records)) + records + bytes(1))

    def search_speaker(self):
        """Android reads the services while it pairs and offers only those later."""
        sdp = self.channel(1, 64)
        self.send(sdp, bytes.fromhex('060001000f 350319110b ffff 35050a0000ffff 00'))
        assert bytes.fromhex('190019090102') in self.recv(64)
        self.signal(6, 3, words(sdp, 64))
        assert self.recv(1)[0] == 7
        print('PASS the speaker is found while pairing')

    def receive_file(self):
        while not self.encrypted:
            self.pump()
        self.accept_channel(1, 65)
        query = self.recv(65)
        assert query == bytes.fromhex('060001000d 3503191105 ffff 3503090004 00'), query
        # Exercise a continued ProtocolDescriptorList, with a non-default RFCOMM channel.
        record = bytes.fromhex('3518 3516 090004 3511 3503190100 3505190003080c 3503190008')
        for data, token in ((record[:9], b'xx'), (record[9:], b'')):
            body = be(len(data)) + data + bytes([len(token)]) + token
            self.send(65, b'\x07' + query[1:3] + be(len(body)) + body)
            if token:
                assert self.recv(65)[5:] == query[5:-1] + b'\x02xx'
        self.accept_channel(3, 66)
        assert self.recv(66) == frame(3, 0x3f)
        self.send(66, frame(3, 0x73))
        pn = self.recv(66)
        assert pn[3:7] == bytes([0x83, 17, 24, 0xf0])
        self.send(66, frame(1, 0xef, bytes.fromhex('811118e0070000020007')))
        assert self.recv(66) == frame(99, 0x3f)
        self.send(66, frame(99, 0x73))
        assert self.recv(66)[3:7] == bytes.fromhex('e305638d')
        self.send(66, frame(1, 0xef, bytes.fromhex('e105638d')))
        assert self.recv(66) == frame(99, 0xef, bytes.fromhex('80000710001000'))
        self.send(66, frame(97, 0xef, bytes.fromhex('a0000710000200')))
        body = name('ReadOnly.txt') + b'\xc3' + struct.pack('>I', 9) + hdr(0x49, b'unchanged')
        assert self.recv(66) == frame(99, 0xef, b'\x82' + be(3 + len(body)) + body)
        self.send(66, frame(97, 0xef, bytes.fromhex('a00003')))

    def headphones(self, fallback, preferred=False):
        self.sock.settimeout(30)
        while not self.encrypted:
            self.pump()
        self.accept_channel(25, 65)

        def answer(signal, response='', rejected=False):
            req = self.recv(65)
            assert req[1:] == bytes.fromhex(signal), req
            if signal.startswith('03 '):
                # BlueZ also discovers our endpoints before answering SetConfiguration.
                self.send(65, bytes.fromhex('0001'))
                endpoints = self.recv(65)
                assert endpoints[:2] == bytes.fromhex('0201') and len(endpoints) == 6
                self.send(65, bytes.fromhex('100204'))
                assert self.recv(65)[:4] == bytes.fromhex('12020100')
            self.send(65, bytes([req[0] | (3 if rejected else 2), req[1]]) + bytes.fromhex(response))

        # Offer AAC first. The handset should still choose SBC to save CPU.
        answer('01', '1008 0c08')
        raw = getattr(self, 'raw', None)
        answer('02 10', '010007080002400184850000' if raw else '01000708000280018403e800')
        answer('02 0c', '010007060000ffff0235')
        if not preferred:
            answer('03 0c 04 01000706000021150235', '0729' if fallback else '', fallback)
        if fallback or preferred:
            answer('03 10 08 010007080002400104850000' if raw else '03 10 08 010007080002800104036b00')
        endpoint = '10' if fallback or preferred else '0c'
        answer('06' + endpoint)
        self.accept_channel(25, 66)
        answer('07' + endpoint)
        print('PASS headset negotiation', 'AAC preference' if preferred else 'AAC fallback' if fallback else 'SBC')

    def wait_disconnect(self):
        self.disconnecting = True
        while self.handle is not None:
            self.pump()
        self.disconnecting = False
        self.reuse = True
        self.pin_request = None

    def drop_link(self):
        self.command(0x0406, words(self.handle) + b'\x13')
        self.wait_disconnect()

    def connect(self, address, network=False, reconnect=False, gamepad=False, audio=None,
                during_pairing=False):
        self.sock.settimeout(20)
        self.defer_pin = during_pairing
        if audio == 'speaker':
            # The phone calls and opens AVDTP; the sender does the rest.
            while not self.encrypted:
                self.pump()
            self.accept_channel(25, 65)
            self.av = 65
            for ask, answer in (('0001', '02010408'), ('100c04', f'120c0100070600003fff02{self.bitpool:02x}'),
                                (f'2003040c010007060000221502{self.bitpool:02x}', '2203')):
                self.send(self.av, bytes.fromhex(ask))
                assert self.recv(65) == bytes.fromhex(answer)
            return
        if self.handle is None:
            self.command(0x0405, address + bytes.fromhex('18cc0100000001'))
        if gamepad:
            while self.handle is None:
                self.pump()
            self.command(0x0411, words(self.handle))
        while not self.encrypted and not self.pin_request:
            self.pump()
        sdp = self.channel(1, 64)
        if audio:
            self.send(sdp, bytes.fromhex('060001000f 350319110a ffff 35050a0000ffff 00'))
            assert bytes.fromhex('190019090102') in self.recv(64)
            self.send(sdp, bytes.fromhex('060002000f 350319110c ffff 35050a0000ffff 00'))
            assert bytes.fromhex('190017090103') in self.recv(64)
            self.av = self.channel(25, 65)
            self.send(self.av, bytes.fromhex('0001'))
            assert self.recv(65) == bytes.fromhex('020104000800')
            endpoint = '04' if audio == 'sbc' else '08'
            self.send(self.av, bytes.fromhex('1002' + endpoint))
            caps = self.recv(65)
            # Like PipeWire, select 48 kHz SBC for the 44.1 kHz source file.
            config = '01000706000011150223' if audio == 'sbc' else '01000708000280010401f400'
            assert caps[:8] == bytes.fromhex('1202' + config[:12])
            self.send(self.av, bytes.fromhex('2003' + endpoint + '0c' + config))
            assert self.recv(65) == bytes.fromhex('2203')
            self.send(self.av, bytes.fromhex('3006' + endpoint))
            assert self.recv(65) == bytes.fromhex('3206')
            self.channel(25, 66)
            if audio == 'aac':
                self.send(self.av, bytes.fromhex('4007' + endpoint))
            assert self.recv(65) == bytes.fromhex('10070c')
            if audio == 'aac':
                assert self.recv(65) == bytes.fromhex('4207')
                self.send(self.av, bytes.fromhex('13070c31'))
            else:
                self.send(self.av, bytes.fromhex('1207'))
            return
        if gamepad:
            self.send(sdp, bytes.fromhex('060001000f 3503191124 ffff 35050a0000ffff 00'))
            assert bytes.fromhex('190011') in self.recv(64)
            self.channel(17, 65)
            self.channel(19, 66)
            assert self.recv(66) == bytes.fromhex('a1000000')
            return
        if network:
            self.send(sdp, bytes.fromhex('060001000f 3503191116 ffff 35050a0000ffff 00'))
            assert bytes.fromhex('19000f090100') in self.recv(64)
            self.remote = self.channel(15, 65)
            self.send(self.remote, bytes.fromhex('01010211161115'))
            assert self.recv(65) == bytes.fromhex('01020000')
            return
        # Public Browse Group: the File Transfer and the Object Push records.
        self.send(sdp, bytes.fromhex('0200020008 3503191002 ffff 00'))
        assert self.recv(64) == bytes.fromhex('030002000d 0002 0002 00010001 00010007 00')
        service = bytes.fromhex('19 1106')
        dlci = 2
        info = bytes([0x35, len(service)]) + service + bytes.fromhex('ffff 35050a0000ffff 00')
        self.send(sdp, bytes.fromhex('060001') + be(len(info)) + info)
        response = self.recv(64)
        assert response[:3] == bytes.fromhex('070001')
        assert bytes.fromhex('19000308') + bytes([dlci // 2]) in response
        if reconnect:
            assert self.key
            self.drop_link()
            self.command(0x0405, address + bytes.fromhex('18cc0100000001'))
            while not self.encrypted:
                self.pump()
            print('PASS separate SDP connection and bonded reconnect')
        self.addr = (dlci << 2) | 3
        self.rf = self.channel(3, 65, during_pairing)
        if during_pairing:
            print('PASS RFCOMM pending during PIN entry, accepted after encryption')
        self.send(self.rf, frame(3, 0x3f))
        assert self.recv(65) == frame(3, 0x73)
        self.send(self.rf, frame(0x13, 0x3f))
        assert self.recv(65) == frame(0x13, 0x1f)
        self.send(self.rf, frame(3, 0xef, bytes([0x83, 17, dlci]) + bytes.fromhex('f00700bc020007')))
        pn = self.recv(65)
        assert pn[3:7] == bytes([0x81, 17, dlci, 0xe0]), pn
        self.credit = pn[-2]
        self.send(self.rf, frame(self.addr, 0x3f))
        assert self.recv(65) == frame(self.addr, 0x73)
        assert self.recv(65)[3] == 0xe3
        self.send(self.rf, frame(3, 0xef, bytes([0xe1, 5, self.addr, 0x8d])))

    def push_file(self, filename, data, beside=None):
        """Sends a file as "Share > Bluetooth" does: Object Push, and nothing else asked for."""
        self.sock.settimeout(20)
        while not self.encrypted:
            self.pump()
        if beside:
            self.channel(beside, 70)
        sdp = self.channel(1, 64)
        self.send(sdp, bytes.fromhex('060001000f 3503191105 0200 35050a0000ffff 00'))
        record = self.recv(64)
        assert bytes.fromhex('1900030807') in record and bytes.fromhex('0903033502 08ff') in record, record
        self.addr = (14 << 2) | 3
        self.rf = self.channel(3, 65)
        self.send(self.rf, frame(3, 0x3f))
        assert self.recv(65) == frame(3, 0x73)
        self.send(self.rf, frame(3, 0xef, bytes([0x83, 17, 14]) + bytes.fromhex('f00700bc020007')))
        pn = self.recv(65)
        assert pn[3:7] == bytes([0x81, 17, 14, 0xe0]), pn
        self.credit = pn[-2]
        self.send(self.rf, frame(self.addr, 0x3f))
        assert self.recv(65) == frame(self.addr, 0x73)
        assert self.recv(65)[3] == 0xe3
        self.send(self.rf, frame(3, 0xef, bytes([0xe1, 5, self.addr, 0x8d])))
        assert self.obex(0x80, b'\x10\x00\x10\x00')[0] == 0xa0
        for i in range(0, len(data), 4000):
            final = i + 4000 >= len(data)
            head = name(filename) + b'\xc3' + struct.pack('>I', len(data)) if not i else b''
            answer = self.obex(0x82 if final else 2, head + hdr(0x49 if final else 0x48, data[i:i+4000]))
            assert answer[0] == (0xa0 if final else 0x90), answer
        assert self.obex(0x81)[0] == 0xa0

    def receive_rf(self):
        packet = self.recv(65)
        assert packet[0] == self.addr - 2 and packet[1] in (0xef, 0xff)
        pos = 3 if packet[2] & 1 else 4
        if packet[1] == 0xff:
            self.credit += packet[pos]
            pos += 1
        return packet[pos:-1]

    def obex(self, op, data=b''):
        request = bytes([op]) + be(3 + len(data)) + data
        for i in range(0, len(request), 700):
            if not self.credit:
                assert not self.receive_rf()
            self.send(self.rf, frame(self.addr, 0xef, request[i:i+700]))
            self.credit -= 1
        response = bytearray()
        while len(response) < 3 or len(response) < int.from_bytes(response[1:3], 'big'):
            part = self.receive_rf()
            if part:
                response.extend(part)
                header = frame(self.addr, 0xff)
                self.send(self.rf, header[:-1] + b'\x01' + header[-1:])
        return response

    def get(self, headers, expected_size=None, phone=None):
        data = bytearray()
        while True:
            response = self.obex(0x83, headers)
            assert response[0] in (0x90, 0xa0), response[:10]
            body = response[3:]
            if expected_size is not None and not data:
                assert body[:5] == b'\xc3' + struct.pack('>I', expected_size), body[:5]
            while body:
                kind = body[0]
                size = 5 if kind >= 192 else int.from_bytes(body[1:3], 'big')
                assert 3 <= size <= len(body)
                if kind in (0x48, 0x49):
                    data.extend(body[3:size])
                body = body[size:]
            if phone and headers and response[0] == 0x90:
                percent = 100 * len(data) // expected_size
                assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                              '--expect', f'bt: download={percent}%')
            if response[0] == 0xa0:
                return data
            headers = b''


def hdr(kind, value):
    return bytes([kind]) + be(len(value)+3) + value


def name(value):
    return hdr(1, (value + '\0').encode('utf-16-be'))


def check_local_aac(ref, source, units, data, rate, seconds, buttons):
    import numpy as np

    # Each unaligned 8-bit gain field can affect at most two bytes per channel.
    def close(a, b):
        return len(a) == len(b) and sum(x != y for x, y in zip(a, b)) <= 4

    start = next((i for i in (0, 1) if len(source) >= i + len(units) and
                  all(close(a, b) for a, b in zip(source[i:], units))), None)
    assert start is not None and units

    def decode(raw, fmt):
        out = subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-xerror', '-f', fmt, '-i', '-',
                              '-t', str(seconds + 1), '-f', 'f32le', '-'], input=raw,
                             stdout=subprocess.PIPE, check=True)
        return np.frombuffer(out.stdout, '<f4').reshape(-1, 2)

    # Start both decoders on the same access unit. Decoding even a discarded
    # priming frame advances the generator for perceptual noise substitution.
    offset = sum(7 + len(au) for au in source[:start])
    x = decode(ref[offset:], 'aac')
    y = decode(data, 'loas')
    # Q15 levels 12, 11 and 12 again, rounded to quarter octaves.
    for sec, steps in [(2, 11), (8, 12 if buttons else 11), (11, 11)]:
        if sec + 1 > seconds:
            continue
        part = slice(sec * rate, (sec + 1) * rate)
        correct = x[part] * 2 ** (-steps / 4)
        err = np.sum((correct - y[part]) ** 2)
        assert err < 1e-4 * np.sum(correct ** 2), (sec, steps, err)
    print('PASS rejected volume uses local AAC gain', len(units))


def listen(phone, pc, codec, seconds, rate=44100, music=False, camera=False, midi=False):
    assert b'bt: tx irq' not in phone.log.read_bytes()
    remote = pc.channel(23, 67)
    assert pc.encrypted
    def register():
        while True:
            cid, packet = pc.pump() or (None, None)
            if cid is None or cid == 66:
                continue
            assert cid == 67 and packet[1:] == bytes.fromhex('110e034800001958310000050d00000000'), packet
            return packet[0] | 2

    def report(label, response, value):
        pc.send(remote, bytes([label, 17, 14, response]) + bytes.fromhex('4800001958310000020d') + bytes([value]))

    subscription = register()
    # Silent until the phone sets a level, as a headset may be that leaves the volume to its source.
    report(subscription, 15, 0)
    pc.send(remote, bytes.fromhex('100e00'))
    assert pc.recv(67) == bytes.fromhex('130e00')
    pc.send(remote, bytes.fromhex('20110e01487c4800'))
    assert pc.recv(67) == bytes.fromhex('22110e08487c4800')
    offset = phone.size()
    if music:
        # Exercise the foreground player's progress updates too. The test card
        # has just one visible music file at its root.
        if err := phone.key('end'):
            raise RuntimeError(err)
        if phone.path == 'switcher':  # the E71's END
            if err := phone.key('end'):
                raise RuntimeError(err)
        for key in ('center', '0', 'up', 'center'):
            if key == '0':
                assert phone.path == 'menu', phone.path
            if err := phone.key(key):
                raise RuntimeError(err)
        assert phone.path == 'files/folder', phone.path
        assert emu_ok('serial', phone.name, '--send', r'fw89 wdt reset\r', '--expect', 'wdt: reset')
        if err := phone.key('center'):
            raise RuntimeError(err)
        assert phone.path == 'music/now-playing', phone.path
    else:
        tone = 'tone.mid' if midi else 'tone.wav'
        assert emu_ok('serial', phone.name, '--send', rf'fw89 audio play /data/{tone}\r',
                      '--expect', 'audio: play 0', '--timeout', 10)
    data = bytearray()
    frame = bytearray()
    timestamp = seq = 0
    arrivals = []
    opened = False
    buttons = [(6, 'volume_down'), (10, 'volume_up'), (20, 'soft_right')] if music and not camera else []
    buttons = [b for b in buttons if b[1] in phone.keys]  # the SGOLD phones have no volume keys here
    levels = []
    units = []
    while timestamp < seconds * rate:
        if buttons and timestamp >= buttons[0][0] * rate:
            _, button = buttons.pop(0)
            emu.monitor(phone.name, f"sendkey {phone.keys[button]} 120")
        if camera and not opened and timestamp >= 15 * rate:
            # emu.key() sleeps through the press and another 500 ms. Drain
            # RTP throughout and check viewfinder readiness in the log below.
            emu.monitor(phone.name, f"sendkey {phone.keys['camera']} 120")
            opened = True
        packet = pc.pump()
        if not packet:
            continue
        cid, packet = packet
        if cid == 67:
            assert len(packet) == 14 and packet[1:13] == bytes.fromhex('110e00480000195850000001')
            levels.append(packet[-1])
            reject = getattr(pc, 'reject', False)
            pc.send(remote, bytes([packet[0] | 2, 17, 14, 10 if reject else 9]) + packet[4:])
            continue
        assert cid == 66
        arrivals.append(time.monotonic())
        assert packet[0] == 128 and packet[1] & 127 == 96
        assert struct.unpack_from('>HI', packet, 2) == (seq, timestamp)
        seq += 1
        if codec == 'sbc':
            count = packet[12]
            # An SGOLD phone's controller is a program here: when it is late the phone packs more into a
            # packet, at a lower rate.
            assert 1 <= count <= (6 if phone.board in SGOLD else 3)
            size, remainder = divmod(len(packet) - 13, count)
            assert not remainder and size > 0 and packet[13::size] == b'\x9c' * count
            data.extend(packet[13:])
            timestamp += count * 128
        else:
            frame.extend(packet[12:])
            if packet[1] & 128:
                data.extend(b'\x56' + be(0xe000 | len(frame)) + frame)
                if getattr(pc, 'raw', None):
                    # Skip the fixed 45-bit LATM config, then the length octets.
                    bits = ''.join(f'{b:08b}' for b in frame)[45:]
                    length = 0
                    while True:
                        part = int(bits[:8], 2)
                        length += part
                        bits = bits[8:]
                        if part < 255:
                            break
                    units.append(int(bits[:8 * length], 2).to_bytes(length, 'big'))
                frame.clear()
                timestamp += 1024
    # Host scheduling affects arrival times. Check the phone's own counter.
    gap = max(b - a for a, b in zip(arrivals, arrivals[1:]))
    print(f'bluetooth: {seconds}s audio, largest host packet gap {gap * 1000:.1f} ms')
    # The source keeps playing during serial queries and decoding. Keep servicing
    # the virtual peer so queued audio cannot crowd out Disconnect Complete.
    with ThreadPoolExecutor(1) as pool:
        result = pool.submit(check_playback, phone, codec, seconds, rate, music, camera, opened,
                             offset, data, timestamp, seq)
        while not result.done():
            if select.select([pc.sock], [], [], .05)[0]:
                pc.pump()
        result.result()
    print('AVRCP absolute levels', levels)
    assert levels and levels[0] == 76
    print('PASS headset volume set')
    if getattr(pc, 'raw', None):
        log = phone.log.read_bytes()[offset:]
        assert b'bluetooth: AAC passthrough rate=' in log and b'direct=1' in log
        ref = subprocess.check_output(['ffmpeg', '-v', 'error', '-i', pc.raw,
                                       '-c:a', 'copy', '-f', 'adts', '-'])
        source = []
        pos = 0
        while pos < len(ref):
            size = (int.from_bytes(ref[pos + 3:pos + 6], 'big') >> 5) & 8191
            assert 7 < size <= len(ref) - pos
            source.append(ref[pos + 7:pos + size])
            pos += size
        if pc.reject:
            assert b'audiod: AAC local volume' in log
            check_local_aac(ref, source, units, data, rate, seconds, 'volume_down' in phone.keys)
        else:
            assert units and any(units == source[i:i+len(units)] for i in (0, 1))
            if seconds >= 12:
                assert levels == [76, 70, 76]
            print('PASS bit-exact AAC passthrough', len(units))
            # A sample-domain effect must switch back to decoded audio
            # on the same Bluetooth link. Keep draining RTP during serial I/O.
            if 12 <= seconds < 60:
                check = phone.size()
                def enable_eq():
                    assert emu_ok('serial', phone.name, '--send', r'fw89 audio eq bass\r',
                                  '--expect', 'audio: eq 0', '--timeout', 12)
                    emu.phone_sleep(phone.name, 2)
                    assert emu_ok('serial', phone.name, '--send', r'fw89 audio status\r',
                                  '--expect', 'audio: status 0', '--timeout', 12)
                with ThreadPoolExecutor(1) as pool:
                    result = pool.submit(enable_eq)
                    count = 0
                    while not result.done():
                        if select.select([pc.sock], [], [], .05)[0]:
                            packet = pc.pump()
                            if packet and packet[0] == 66:
                                count += 1
                    result.result()
                status = phone.log.read_bytes()[check:]
                assert count > 10 and re.search(
                    rb'audio: status state=playing .*output=bluetooth .*eq=bass .*underruns=0 direct=0',
                    status), status[-500:]
                print('PASS EQ switched to PCM on the same link')
    if not music:
        def press(key):
            for edge in (key, key | 128):
                pc.send(remote, bytes.fromhex('50110e00487c') + bytes([edge, 0]))
            for edge in (key, key | 128):
                while True:
                    packet = pc.pump()
                    if packet and packet[0] != 66:
                        assert packet == (67, bytes.fromhex('52110e09487c') + bytes([edge, 0])), packet
                        break

        press(0x46)
        assert emu_ok('serial', phone.name, '--send', 'fw89 audio status\r',
                      '--expect', 'audio: status state=paused', '--timeout', 10)
        def volume():
            start = phone.size()
            assert emu_ok('serial', phone.name, '--send', 'fw89 audio status\r',
                          '--expect', 'audio: status 0', '--timeout', 10)
            return int(re.search(rb'output=bluetooth volume=(\d+)', phone.log.read_bytes()[start:])[1])

        level = volume()
        press(0x42)
        assert volume() == level - 1
        press(0x41)
        assert volume() == level
        for value in (53, 76):
            report(subscription, 13, value)
            subscription = register()
            report(subscription, 15, value)
            assert volume() == (value * 20 + 63) // 127
        print('PASS headset absolute volume and re-registration')
        press(0x44)
        assert emu_ok('serial', phone.name, '--send', 'fw89 audio status\r',
                      '--expect', 'audio: status state=playing', '--timeout', 10)
        assert pc.recv(66)[0] == 128
        print('PASS AVRCP pause, volume and resume')


def check_playback(phone, codec, seconds, rate, music, camera, opened, offset, data, timestamp, seq):
    assert emu_ok('serial', phone.name, '--send', 'fw89 audio stats\r',
                  '--expect', 'audio: stats 0', '--timeout', 10)
    assert b'audio: stats underruns=0 ' in phone.log.read_bytes()[offset:]
    assert b'bt: tx irq' not in phone.log.read_bytes()[offset:]
    assert emu_ok('serial', phone.name, '--send', 'fw89 audio status\r',
                  '--expect', 'output=bluetooth ', '--timeout', 15)
    pcm = subprocess.run(['ffmpeg', '-v', 'error', '-f', 'sbc' if codec == 'sbc' else 'loas',
                          '-i', '-', '-ac', '1', '-f', 's16le', '-'], input=data,
                         stdout=subprocess.PIPE, check=True).stdout
    if codec == 'sbc':
        assert len(pcm) == timestamp * 2 and seq < timestamp // 128
    if codec == 'sbc' and phone.board not in SGOLD:  # the SGOLD's DSP has no part in it
        start = phone.size()
        assert emu_ok('serial', phone.name, '--send', 'fw89 dsp-info\r',
                      '--expect', 'dsp-info: sbc ', '--timeout', 15)
        stats = phone.wait(re.compile(rb'dsp-info: sbc frames=(\d+) fallback=(\d+) errors=(\d+) '
                                      rb'elapsed_us=(\d+) max_us=(\d+) reused=(\d+) busy=(\d+)\r?\n'), start)
        assert stats and 0 < int(stats[6]) < int(stats[1]) and int(stats[3]) == 0, stats
        assert int(stats[7]) <= int(stats[2]), stats
        print(stats[0].decode().strip())
    assert len(pcm) >= seconds * rate * 2
    if music:
        for sec in range(1, seconds):
            assert any(pcm[sec * rate * 2:(sec + 1) * rate * 2]), f'silence at {sec}s'
        start = phone.size()
        assert emu_ok('serial', phone.name, '--send', 'fw89 wdt\r', '--expect', 'wdt: done')
        log = phone.log.read_bytes()[offset:]
        if camera:
            assert opened and b'camera: viewfinder ready' in log
        if not camera:
            for when, button in ((6, b'volume_down'), (10, b'volume_up'), (20, b'soft_right')):
                if seconds <= when or button.decode() not in phone.keys:
                    continue
                match = re.search(rb'ui-stats: key ' + button + rb' handle ([\d.]+)', log)
                assert match and float(match[1]) < 500, (button, match)
                print(match[0].decode())
        status = re.search(rb'audio: status state=playing pos=(\d+)', log)
        assert status and int(status[1]) >= (seconds - 1) * 1000, status
        print(f'bluetooth: Music position {int(status[1])} ms')
        watchdog = phone.log.read_bytes()[start:]
        for client in (b'ui', b'powerd'):
            beat = re.search(rb'wdt: ' + client + rb' longest (\d+) of (\d+)', watchdog)
            assert beat and int(beat[1]) < 2000, beat
            print(beat[0].decode())
        print(f'PASS {codec} A2DP {seq} packets of music playback, camera={camera}')
        return
    # Skip codec priming, then check every quarter second for missing audio.
    window = rate // 4
    for start in range(window, seconds * rate, window):
        samples = struct.unpack_from(f'<{window}h', pcm, start * 2)
        crossings = sum(a <= 0 < b for a, b in zip(samples, samples[1:]))
        assert max(samples) > 50 and 107 <= crossings <= 113, (start, max(samples), crossings)
    print(f'PASS {codec} A2DP {seq} RTP packets decoded at {rate} Hz, 440 Hz tone')


def send_selected(phone, keys):
    start = phone.size()
    assert emu_ok('serial', phone.name, '--send', r'fw89 files option /data/ReadOnly.txt files.info\r',
                  '--expect', 'files: OK', '--timeout', 20)
    assert phone.wait(re.compile(rb'ui: shown files/file-info(?:\+hud)? keys '), start)
    keys('soft_right', 'soft_left', 'up', 'up', 'up')  # Send via Bluetooth, before Select and Select all
    assert emu_ok('shot', phone.name, phone.log.parent / 'send-option.png')
    keys('center')
    assert phone.path == 'files/bt-send', phone.path
    keys('center')


def interrupt_and_send(phone, keys, pc, known=None):
    start = phone.size()
    send_selected(phone, keys)
    assert emu_ok('shot', phone.name, phone.log.parent / 'confirm-send.png')
    if known:
        keys('soft_right')
        assert pc.get(known) == b'unchanged'
        print('PASS cancel keeps FTP connected')
        keys('center')
    sending = phone.size()
    keys('soft_left')
    pc.wait_disconnect()
    pc.receive_file()
    pc.wait_disconnect()
    assert phone.wait(re.compile(rb'ui: shown files/folder\+toast keys '), sending)
    assert emu_ok('shot', phone.name, phone.log.parent / 'sent.png')
    assert b'ui: shown bt-incoming' not in phone.log.read_bytes()[start:]
    print('PASS switch to encrypted Object Push without a PIN')


def receive_files(phone, keys, pc, page):
    """A paired device sends files to the phone: let in for that, for another service, unasked."""
    data = bytes(range(256)) * 160
    folder = '/card/Bluetooth'

    def send(filename, ask, label, beside=None):
        start = phone.size()
        pc.command(0x0405, page)
        while pc.handle is None:
            pc.pump()
        if ask is not None:
            assert phone.wait(re.compile(rb'ui: shown bt-incoming(?:\+toast)? keys '), start)
            assert emu_ok('shot', phone.name, phone.log.parent / f'{label}-request.png')
            keys(*ask, 'center')
        pc.push_file(filename, data, beside)
        assert phone.wait(re.compile(rb'bluetooth: received %d bytes' % len(data)), start)
        assert phone.wait(re.compile(rb'ui: shown \S+\+error'), start)
        assert emu_ok('shot', phone.name, phone.log.parent / f'{label}-done.png')
        keys('center')  # the notice
        if ask is None:
            assert b'ui: shown bt-incoming' not in phone.log.read_bytes()[start:]
        pc.drop_link()

    send('From PC.bin', (), 'inbox')
    print('PASS "Receive files" takes a file by Object Push')
    send('From PC.bin', ('right', 'right', 'right'), 'inbox-network')
    print('PASS a peer let in for the network sends a file')
    send('Ещё.bin', None, 'inbox-saved')
    print('PASS and again without a prompt')
    send('Beside.bin', None, 'inbox-beside', 15)
    print('PASS and beside an open network channel')
    start = phone.size()
    assert emu_ok('serial', phone.name, '--send', f'fw89 fs ls {folder}\\r', '--expect', 'fs: ls done')
    listing = phone.log.read_bytes()[start:].decode('utf-8', 'replace')
    for want in ('From PC.bin', 'From PC (2).bin', 'Ещё.bin', 'Beside.bin'):
        assert want in listing, listing
    assert '.fw89-receiving-' not in listing
    print('PASS the files are in', folder)


def incoming_pair(phone, keys, pc, address, connect):
    pc.sock.settimeout(25)
    page = address + bytes.fromhex('18cc0100000001')

    def request(caller=pc):
        start = phone.size()
        caller.command(0x0405, page)
        while caller.handle is None:
            caller.pump()
        assert phone.wait(re.compile(rb'ui: shown bt-incoming(?:\+toast)? keys '), start)
        assert not caller.encrypted

    def closed(caller=pc):
        caller.disconnecting = True
        while caller.handle is not None:
            caller.pump()
        caller.disconnecting = False

    keys('end')
    # Rejecting an address mutes it for five minutes, so another device than the PC gets it.
    with controller(pc.sock.getpeername()) as sock:
        sock.settimeout(25)
        other = PC(sock, command(sock, 0x1009), '1234')
        request(other)
        other.signal(2, 19, words(1, 64))
        assert other.recv(1) == bytes([3, 19]) + words(8, 0, 64, 1, 2)
        assert emu_ok('shot', phone.name, phone.log.parent / 'incoming-empty.png')
        keys('soft_right')
        closed(other)
        assert other.key is None
        print('PASS incoming request rejected before pairing')
        start = phone.size()
        try:
            other.command(0x0405, page)
            while other.handle is None:
                other.pump()
        except RuntimeError as exc:
            assert str(exc).startswith('HCI event 3: 0f'), exc
        else:
            raise AssertionError('a rejected address got through')
        emu.phone_sleep(phone.name, 1)
        assert b'ui: shown bt-incoming' not in phone.log.read_bytes()[start:]
        print('PASS rejected address stays muted')
    request()
    # Initiate authentication on the PC while the phone is still awaiting consent.
    pc.defer_pin = True
    pc.command(0x0411, words(pc.handle))
    while pc.pin_request is None:
        pc.pump()
    pc.defer_pin = False
    pc.event(0x16, pc.pin_request)
    pc.pin_request = None
    keys('center')  # Approve pairing before supplying the requested PIN.
    keys(*'1234')
    assert phone.path == 'bt-incoming'
    assert emu_ok('shot', phone.name, phone.log.parent / 'incoming-pin.png')
    keys('center')
    records = bytes.fromhex('3514 3508 090001 3503191116 3508 090001 3503191105')
    if connect == 'connect':
        # Multiple supported modes make Connect open the picker.
        records = bytes.fromhex('351e 3508 090001 350319110b') + records[2:]
    pc.profiles(records)
    closed()
    assert pc.key
    print('PASS pair only from idle without search')
    pc.reuse = True
    assert phone.wait(re.compile(rb'ui: shown bt-paired'), 0)
    assert emu_ok('shot', phone.name, phone.log.parent / 'paired.png')
    if connect == 'inbox':
        keys('soft_right')
        receive_files(phone, keys, pc, page)
        return
    if connect == 'direct':
        keys('soft_left')
        req = pc.recv(1)
        assert pc.encrypted and req[0] == 2 and req[4:] == words(15, 64), req
        print('PASS incoming Connect starts the detected network mode')
        return
    if connect == 'connect':
        keys('soft_left')
        assert phone.path == 'settings/bt-device', phone.path
        assert emu_ok('shot', phone.name, phone.log.parent / 'connect-picker.png')
        print('PASS incoming Connect opens mode picker')
        return
    keys('center')
    assert phone.path == 'settings/bt-device', phone.path
    keys('down', 'center')
    assert emu_ok('shot', phone.name, phone.log.parent / 'automatic-profiles.png')
    keys('up', 'center')
    assert emu_ok('shot', phone.name, phone.log.parent / 'other-modes.png')
    keys('soft_right', 'down', 'center')
    while not pc.encrypted:
        pc.pump()
    pc.profiles(records)
    closed()
    assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                  '--expect', 'link disconnected link_error 0', '--timeout', 10)
    keys('down')
    assert phone.path == 'settings/bt-device'
    assert emu_ok('shot', phone.name, phone.log.parent / 'reported-profiles.png')
    keys('end')
    print('PASS encrypted discovery of a saved peer without a second pairing')
    send_selected(phone, keys)
    start = phone.size()
    pc.receive_file()
    closed()
    assert phone.wait(re.compile(rb'ui: shown files/folder'), start)
    print('PASS Files to encrypted Object Push on the saved bond')
    keys('end')
    request()
    # Saved peers start on "Receive files". Wrap through the last service.
    keys('left')
    assert emu_ok('shot', phone.name, phone.log.parent / 'incoming-last.png')
    keys('right')
    assert emu_ok('shot', phone.name, phone.log.parent / 'incoming-saved.png')
    keys('right')
    keys('right')
    assert emu_ok('shot', phone.name, phone.log.parent / 'incoming-write.png')
    keys('left')
    keys('center')
    pc.connect(address)
    assert pc.encrypted
    print('PASS switch from pairing to read-only files without another PIN')


def joint_stereo(hz, pool, seconds):
    """What Android sends: joint stereo at the highest bitpool offered. FFmpeg's encoder can't."""
    sbc = ROOT / 'third_party/libsbc'
    with tempfile.TemporaryDirectory(prefix='bt-sbc-') as tmp:
        tool, wav = Path(tmp) / 'esbc', Path(tmp) / 'tone.wav'
        subprocess.run(['cc', '-w', '-O2', '-I', sbc / 'include', '-o', tool, sbc / 'tools/esbc.c',
                        sbc / 'tools/wave.c', sbc / 'src/sbc.c', sbc / 'src/bits.c', '-lm'], check=True)
        subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i',
                        f'sine=frequency={hz}:sample_rate=44100:duration={seconds}', '-ac', '2', '-bitexact', wav], check=True)
        return subprocess.check_output([tool, '-j', '-b', str(pool), wav], stderr=subprocess.DEVNULL)


class Remote:
    """Android's side of the remote control: the absolute volume, which it reads from INTERIM only,
    and its player, which the phone's keys control."""

    def __init__(self, phone, pc):
        self.phone, self.pc, self.label = phone, pc, 0
        self.plays, self.asked = False, {}
        self.at, self.length = 61000, 245000
        self.song = {1: 'Песня с довольно длинным названием', 2: 'Some Artist', 3: 'The Album', 4: '3', 5: '12',
                     6: 'Electronic', 7: '245000'}
        sdp = pc.channel(1, 64)
        pc.send(sdp, bytes.fromhex('0600010013 350319110e 0200 3509090001 090009 090311 00'))
        records = pc.recv(64)
        for record in ('350319110c 090009 35083506 19110e 090104 090311 090002',
                       '350619110e19110f 090009 35083506 19110e 090104 090311 090001'):
            assert bytes.fromhex(record) in records, records.hex()
        pc.signal(6, 3, words(sdp, 64))
        assert pc.recv(1)[0] == 7
        self.remote = pc.channel(0x17, 67)
        pc.remote = self
        assert self.ask(1, 0x10, b'\x03') == (12, b'\x03\x01\x0d')

    def send(self, ctype, pdu, params):
        self.label = (self.label + 1) % 15
        self.pc.send(self.remote, bytes([self.label << 4, 0x11, 0x0e, ctype, 0x48, 0, 0, 0x19, 0x58, pdu, 0]) +
                     be(len(params)) + params)
        return self.label

    def asks(self, got):
        """Answers what the phone asks the player: the song, its times, and to be told of changes."""
        if got[0] & 15 or got[5] == 0x7c:
            return False
        pdu, params = got[9], got[13:]
        if got[3] == 3 and pdu == 0x31 and params[0] in (1, 2, 5):
            self.asked[params[0]] = got[0]
            self.tell(params[0], 15)
        elif got[3] == 1 and pdu == 0x30:
            self.answer(got[0], 12, pdu, struct.pack('>IIB', self.length, self.at, 1 if self.plays else 2))
        elif got[3] == 1 and pdu == 0x20:
            assert params == bytes(8) + bytes([7]) + b''.join(map(be32, range(1, 8))), got.hex()
            texts = [(number, text.encode()) for number, text in self.song.items()]
            self.answer(got[0], 12, pdu, bytes([len(texts)]) + b''.join(
                struct.pack('>IHH', number, 106, len(text)) + text for number, text in texts))
        else:
            raise AssertionError(got.hex())
        return True

    def answer(self, label, ctype, pdu, params):
        self.pc.send(self.remote, bytes([label | 2, 0x11, 0x0e, ctype, 0x48, 0, 0, 0x19, 0x58, pdu, 0]) +
                     be(len(params)) + params)

    def tell(self, event, ctype=13):
        value = {1: bytes([1 if self.plays else 2]), 2: bytes(8), 5: be32(self.at)}[event]
        while event not in self.asked:
            self.pc.pump()
        label = self.asked.pop(event) if ctype == 13 else self.asked[event]
        self.answer(label, ctype, 0x31, bytes([event]) + value)
        if ctype == 13:
            self.pc.serve(emu.PhoneClock(self.phone.name), .7)

    def turn(self, plays):
        self.plays = plays
        self.tell(1)

    def track(self, title, artist, album, number, count, length):
        self.song = {1: title, 2: artist, 3: album, 4: str(number), 5: str(count), 6: '', 7: str(length)}
        self.at, self.length = 0, length
        self.tell(2)

    def key_event(self, key):
        """A press (False) or the release (True) of a key from the phone."""
        got = self.pc.recv(67)
        assert not got[0] & 15 and got[1:6] == bytes([0x11, 0x0e, 0, 0x48, 0x7c]) and got[6] & 127 == key, got.hex()
        self.pc.send(self.remote, bytes([got[0] | 2, 0x11, 0x0e, 9]) + got[4:])
        return bool(got[6] & 128)

    def key(self, key):
        assert [self.key_event(key), self.key_event(key)] == [False, True]

    def recv(self, label, pdu):
        got = self.pc.recv(67)
        assert got[0] == label << 4 | 2 and got[9] == pdu and got[12] == len(got) - 13, got.hex()
        return got[3], got[13:]

    def ask(self, ctype, pdu, params):
        return self.recv(self.send(ctype, pdu, params), pdu)

    def register(self):
        ctype, params = self.ask(3, 0x31, bytes.fromhex('0d00000000'))
        assert ctype == 15 and params[0] == 13, params
        self.registered = self.label
        return params[1]

    def changed(self):
        """The phone's own change, and the level that a new registration reads."""
        ctype, params = self.recv(self.registered, 0x31)
        assert ctype == 13 and params[0] == 13, params
        assert self.register() == params[1]
        return params[1]

    def level(self):
        """The player's."""
        start = self.phone.size()
        assert emu_ok('serial', self.phone.name, '--send', 'fw89 audio status\r', '--expect',
                      r'audio: status .*volume=\d+ ', '--timeout', 12)
        return int(re.search(rb'audio: status .*volume=(\d+) ', self.phone.log.read_bytes()[start:])[1])

    def check(self, serial):
        own = self.level()
        # Together, so that a busy host can't stretch the moment in which the phone keeps its level.
        first = self.send(3, 0x31, bytes.fromhex('0d00000000'))
        push = self.send(0, 0x50, b'\x7f')
        value = (own * 127 + 10) // 20
        assert self.recv(first, 0x31) == (15, bytes([13, value]))
        assert self.recv(push, 0x50) == (9, bytes([value]))
        self.registered = first
        assert self.changed() == value and self.level() == own
        print('PASS the phone keeps its volume', own, value)
        emu.phone_sleep(self.phone.name, 2.2)
        serial('audio vol 16', 'audio: vol 0')
        assert self.changed() == 102
        for value in (127, 0, 93):
            assert self.ask(0, 0x50, bytes([value])) == (9, bytes([value]))
        assert self.phone.wait(re.compile(rb'sender set volume 93, level 15'), 0)
        emu.phone_sleep(self.phone.name, .3)
        assert self.level() == 15
        print('PASS the sender sets the volume')
        for key, way in (('volume_down', -1), ('volume_up', 1)):
            if key not in self.phone.keys:
                continue
            before = self.level()
            if err := self.phone.key(key):
                raise RuntimeError(err)
            # The next message is the key's: the sender's own levels made none.
            value = self.changed()
            level = self.level()
            assert (level - before) * way > 0 and (value * 20 + 63) // 127 == level, (before, level, value)
            print('PASS', key, 'reaches the sender', value)


def check_player(phone, remote, serial, signal, stream, accessory):
    """The sender's player: in Music and on the idle screen, by the phone's keys, and beside the phone's
    own songs. A phone without a play key has them all in Music."""
    play, pause, following, forward, rewind = 0x44, 0x46, 0x4b, 0x49, 0x48
    shots = phone.log.parent

    def press(*keys):
        for key in keys:
            if err := phone.key(key):
                raise RuntimeError(err)

    def shot(name):
        emu.phone_sleep(phone.name, .3)
        assert emu_ok('shot', phone.name, shots / f'{name}.png')

    def icon(state, icon, start):
        assert phone.wait(re.compile(rb'ui: sender %d, play icon %d' % (state, icon)), start), (state, icon)

    def front(path, start):
        assert (err := phone.await_path(path, start)) is None, err

    def toggle():
        press('play_pause' if 'play_pause' in phone.keys else 'center')

    def turn(plays):
        start = phone.size()
        remote.turn(plays)
        icon(plays, plays, start)

    def hold(key, sent):
        """Presses of the sender's key while the phone's is held, and one release."""
        emu.monitor(phone.name, f'sendkey {phone.keys[key]} 2500')
        phone.releases += 1
        presses = 0
        while not (up := remote.key_event(sent)):
            presses += 1
        assert up and presses >= 2, presses

    accessory('none')
    press('end')
    if phone.path == 'switcher':  # the E71's END
        press('end')
    turn(True)
    serial('bt sender', r'title=.Песня с довольно длинным названием. artist=.Some Artist. album=.The Album.')
    shot('idle-sender')
    press('right')
    remote.key(following)
    remote.track('Second Song', 'Other Artist', 'Next Album', 4, 12, 200000)
    serial('bt sender', r'song=4/12 at=\d+ of=200000 timed=1')
    shot('idle-sender-next')
    print('PASS the idle screen has the song, and next')

    press('soft_left')
    assert phone.path == 'music/sender', phone.path
    shot('sender-plays')
    before = time.monotonic()
    remote.at = 90000
    remote.tell(5)
    emu.phone_sleep(phone.name, 2)
    start = phone.size()
    serial('bt sender', r'bt: title')
    at = int(re.search(rb'song=4/12 at=(\d+)', phone.log.read_bytes()[start:])[1])
    # The STM stands still while the phone sleeps: the host's time is the other limit.
    assert 92000 <= at <= 90100 + (time.monotonic() - before) * 1000, at
    shot('sender-later')
    print('PASS Music shows the sender, its position goes on', at)
    press('center')
    remote.key(pause)
    remote.at = at
    turn(False)
    shot('sender-paused')
    press('center')
    remote.key(play)
    turn(True)
    press('left')
    remote.key(following + 1)
    remote.track('Не указан исполнитель', '', '', 1, 1, 0)
    serial('bt sender', r'song=1/1 at=\d+ of=0 timed=1')
    shot('sender-title-only')
    remote.at, remote.length = 0xffffffff, 0
    remote.song = {1: 'Not Provided', 2: '', 3: '', 4: '1', 5: '1'}
    remote.tell(2)
    serial('bt sender', r'timed=0')
    serial('bt sender', r'bt: title=\[\] artist')
    shot('sender-no-song')
    remote.at = 0
    remote.track('Песня с довольно длинным названием', 'Some Artist', 'The Album', 3, 12, 245000)
    print('PASS play, pause, previous and the songs in Music')
    hold('right', forward)
    hold('left', rewind)
    print('PASS a held key seeks')
    start = phone.size()
    press('soft_left')
    shot('sender-options')
    press('down', 'center')
    assert phone.path in ('music/library', 'music/now-playing'), phone.path
    press('soft_right')
    assert phone.path == 'music/sender', phone.path
    print("PASS the phone's own music is in the options")

    toggle()
    remote.key(pause)
    turn(False)
    toggle()
    remote.key(play)
    signal('100704')
    stream(.5)
    turn(True)
    serial('audio status', 'audio: status state=playing')
    print('PASS the sender starts by the play key')

    start = phone.size()
    accessory('headset-stereo')
    for _ in range(20):
        stream(.5)
        if b'audiod: a headset is plugged in' in phone.log.read_bytes()[start:]:
            break
    stream(.5)
    if phone.board not in SGOLD:
        serial('audio status', 'audio: status state=playing .*output=headset')
    accessory('none')
    remote.key(pause)
    turn(False)
    toggle()
    remote.key(play)
    turn(True)
    stream(.5)
    serial('audio status', 'audio: status state=playing .*output=speaker')
    print('PASS unplugging the headset pauses the sender')

    start = phone.size()
    serial('files open /data/music/tone.wav', 'files: OK opened')
    for _ in range(20):  # it is paused by its next sound after the file has the output
        stream(.3)
        if b'bluetooth: key 46 ' in phone.log.read_bytes()[start:]:
            break
    remote.key(pause)
    icon(-1, 1, start)
    remote.turn(False)
    signal('200904')
    front('music/now-playing', start)
    shot('local-song')
    toggle()
    emu.phone_sleep(phone.name, .5)
    serial('audio status', 'audio: status state=paused')
    toggle()
    emu.phone_sleep(phone.name, .5)
    serial('audio status', 'audio: status state=playing')
    print('PASS a file of the phone pauses the sender and takes the keys')
    start = phone.size()
    remote.turn(True)
    signal('100704')
    stream(.5)
    icon(1, 1, start)
    front('music/sender', start)
    toggle()
    remote.key(pause)
    turn(False)
    signal('200904')
    print('PASS the sender takes them back')


def play_to_phone(phone, pc):
    def serial(cmd, expect):
        assert emu_ok('serial', phone.name, '--send', 'fw89 ' + cmd + '\r',
                      '--expect', expect, '--timeout', 12), cmd

    def signal(cmd):
        pc.send(pc.av, bytes.fromhex(cmd))
        assert pc.recv(65) == bytes([int(cmd[:2], 16) | 2, int(cmd[2:4], 16)])

    signal('000604')
    media = pc.channel(25, 66)
    if phone.board not in SGOLD:  # there the console isn't on the headset's lines
        serial('audio keep-uart', 'audio: keep-uart')
    volume = Remote(phone, pc)
    volume.check(serial)
    level = volume.level()
    assert 0 < level < 20
    seq = 0
    jobs = []
    pc.early = []

    def stream(seconds, halfway=None):
        """SECONDS of RAW in five-frame packets, paced by the phone's STM."""
        nonlocal seq
        clock = emu.PhoneClock(phone.name)
        frames = min(int(seconds * 44100 / 128), len(raw) // size - 4)
        for i in range(0, frames, 5):
            pc.serve(clock, i * 128 / 44100)
            hdr = struct.pack('>BBHIIB', 0x80, 96, seq, seq * 640, 1, 5)
            pc.send(media, hdr + raw[i * size:(i + 5) * size])
            seq += 1
            if halfway and i >= frames // 2:
                halfway()
                halfway = None

    def accessory(what):
        """An SGOLD phone's console is on the headset's lines, and answers again on the cable."""
        for part in [what] + ['data-cable'] * (phone.board in SGOLD and what == 'none'):
            assert emu_ok('mon', phone.name, 'qom-set', '/machine/peripheral/IO_CONNECTOR', 'accessory', part)
            emu.phone_sleep(phone.name, .7 if phone.board not in SGOLD else 1.5)

    wired = None if phone.board in SGOLD else 'music-set' if phone.board == 's75' else 'music-cable'
    for plug, hz in [(None, 750), ('headset-stereo', 1000), (wired, 1250)]:
        console = not plug or phone.board not in SGOLD
        if plug:
            accessory(plug)
            if console:
                emu_ok('serial', phone.name, '--send', r'\r', '--expect', r'\n', '--timeout', 3)
        if hz == 1250:
            signal(f'400504 07060000211502{pc.bitpool:02x}')
            raw = joint_stereo(hz, pc.bitpool, 5)
            size = 13 + 2 * pc.bitpool
            assert raw[:3] == bytes([0x9c, 0xbd, pc.bitpool]) and len(raw) % size == 0
        else:
            raw = subprocess.check_output(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i',
                                           f'sine=frequency={hz}:sample_rate=44100:duration=2',
                                           '-ac', '2', '-b:a', '300k' if pc.bitpool == 53 else '200k', '-f', 'sbc', '-'])
            size = 12 + 2 * raw[2]
            assert raw[:2] == b'\x9c\xb9' and 2 <= raw[2] <= pc.bitpool and len(raw) % size == 0
        signal('100704')
        route = 'headset' if plug else 'speaker'
        # Query playback mid-stream without interrupting the sender.
        start = phone.size()
        with ThreadPoolExecutor(max_workers=1) as pool:
            stream(4.5 if hz == 1250 else 2, lambda: console and jobs.append(pool.submit(
                serial, 'audio status', f'audio: status state=playing .*output={route} volume={level} ')))
            if jobs:
                jobs.pop().result()
        signal('200904')
        emu.phone_sleep(phone.name, .8)
        if plug == 'headset-stereo':
            accessory('none')
        serial('audio status', 'audio: status state=stopped')
        assert phone.wait(re.compile(rb'audiod: local ms=[^\n]* live [^\n]* out=%s ' % route.encode()), start)
        gap = re.search(rb'audiod: local ms=[^\n]* live gaps=\d+ gap_ms=(\d+)', phone.log.read_bytes()[start:])
        assert int(gap[1]) < 100, gap[0]
        print('PASS speaker route', plug or 'loudspeaker', hz)
    check_player(phone, volume, serial, signal, stream, accessory)
    start = phone.size()
    signal('300804')
    pc.remote = None
    pc.drop_link()
    assert (err := phone.await_path('music/now-playing', start)) is None, err
    assert phone.key('soft_right') is None and phone.path == 'music/library', phone.path
    assert emu_ok('shot', phone.name, phone.log.parent / 'library-again.png')
    print('PASS Music is the phone\'s own again after the sender')


def check_speaker_wav(name):
    import numpy as np
    from audio import read_wav
    rate, pcm = read_wav(ROOT / 'build/run' / name / 'audio.wav')
    # At least 1.5 seconds at each pitch, ignoring route changes and UI clicks.
    window = rate // 10
    chunks = pcm[:len(pcm) // window * window].reshape(-1, window, pcm.shape[1])
    spectrum = np.abs(np.fft.rfft(chunks, axis=1)).max(axis=2)
    peak = spectrum.argmax(axis=1) * rate / window
    for hz in (750, 1000, 1250):
        count = np.count_nonzero((np.abs(peak - hz) < 15) & (spectrum.max(axis=1) > .01))
        assert count >= 15, (hz, count)
        print('PASS speaker WAV', hz, 'Hz', count * 100, 'ms')


def exercise(phone, sock, network, identity, reconnect, gamepad, audio, baud, readonly, seconds, incoming,
             music=False, camera=False, cpu_max=None, lang='en', trial=None, raw=None, reject=False, midi=False,
             data=None):
    if not phone.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 90):
        raise RuntimeError('UI failed to start')
    if data and phone.board in SGOLD and not audio and network not in ('package', 'local'):
        put_files(phone.name, data)
    if b'input: END held at start' in phone.log.read_bytes():
        assert phone.wait(re.compile(rb'input: END released'), 0, 60)
    if err := phone.command(f'test-cfg trace=1 hold=1 noanim=1 lang={lang} theme=dark'):
        raise RuntimeError(err)

    def keys(*sequence):
        for key in sequence:
            if err := phone.key(key):
                raise RuntimeError(err)

    if baud:
        assert emu_ok('serial', phone.name, '--send', f'fw89 bt bench {baud}\r',
                      '--expect', 'bt: OK', '--timeout', 30)
    keys('center', 'hash', 'center')
    if not baud:
        keys('center')
    assert phone.wait(re.compile(rb'controller ready .*address=factory'), 0)
    address = phone_address(sock.getpeername())
    check_screen(phone, 'on')
    if trial:
        keys('down', 'down', 'center')
        assert emu_ok('shot', phone.name, phone.log.parent / 'uart.png')
        keys('up', 'center')
        rates = [115200, 230400, 460800] if phone.board in SGOLD else [
            115200, 921600, 1500000, 1625000, 2000000, 3000000, 3250000]
        steps = rates.index(trial) - (2 if phone.board in SGOLD else 3)
        if steps:
            keys(*(['down' if steps > 0 else 'up'] * abs(steps)))
        assert emu_ok('shot', phone.name, phone.log.parent / 'speed.png')
        mark = phone.size()
        keys('center')
        assert phone.wait(re.compile(rb'benchmark baud=%d bytes=15872' % trial), mark, 15)
        assert phone.wait(re.compile(rb'controller ready .*baud=%d' % trial), mark, 10)
        assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                      '--expect', f'bt: baud={trial}', '--timeout', 5)
        emu.phone_sleep(phone.name, 1)
        assert emu_ok('shot', phone.name, phone.log.parent / 'verified.png')
        keys('soft_right')
        assert emu_ok('shot', phone.name, phone.log.parent / 'active-rate.png')
        keys('soft_right', 'up', 'up')
        print('PASS session UART trial', trial)
    pc = PC(sock, bytes.fromhex('42000001aa00'), '1234')
    if phone.board in SGOLD:
        pc.bitpool = 35
    if incoming:
        incoming_pair(phone, keys, pc, address,
                      incoming)
        if incoming in ('connect', 'direct', 'inbox'):
            return
    else:
        keys('down', 'center')
        if gamepad:
            # Stop the first search and try again without toggling Bluetooth.
            keys('center')
            assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                          '--expect', 'state ready', '--timeout', 10)
            keys('center')
            emu.phone_sleep(phone.name, 1)
            assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                          '--expect', 'state scanning error 0 link disconnected link_error 0 devices 1',
                          '--timeout', 5)
        else:
            check_screen(phone, 'found')
            if readonly:
                mark = phone.size()
                assert phone.wait(re.compile(rb'bluetooth: inquiry found 1'), mark, 45)
                assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                              '--expect', 'state scanning error 0 link disconnected link_error 0 devices 1',
                              '--timeout', 5)
                assert emu_ok('shot', phone.name, phone.log.parent / 'second-inquiry.png')
                keys('soft_right')
                assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                              '--expect', 'state ready', '--timeout', 10)
                mark = phone.size()
                keys('center')
                assert phone.wait(re.compile(rb'bluetooth: inquiry found 1'), mark, 45)
                print('PASS repeated search, stable result count and Back stops inquiry')
        mode = 2 if network else 4 if gamepad else 1
        if audio:
            mode = 6 if audio.startswith('headphones') else 5
        keys('down', 'center')
        assert emu_ok('shot', phone.name, phone.log.parent / 'pair.png')
        keys('soft_right')
        assert emu_ok('shot', phone.name, phone.log.parent / 'retained.png')
        start = phone.size()
        keys('center', 'soft_left')
        while pc.handle is None:
            pc.pump()
        assert phone.wait(re.compile(rb'ui: shown bt-incoming'), start)
        assert emu_ok('shot', phone.name, phone.log.parent / 'pin-entry.png')
        keys(*'1234', 'center')
        if gamepad:
            # Hold the discovery reply. The menu and Connect must remain usable.
            pc.accept_channel(1, 65)
            assert pc.encrypted and pc.recv(65) == bytes.fromhex('060001000d 3503191002 ffff 3503090001 00')
        elif audio == 'speaker':
            pc.profiles(bytes.fromhex('350a 3508 090001 350319110a'))
            pc.search_speaker()
        elif mode != 6:
            pc.profiles(bytes.fromhex('3500'))
        if not gamepad:
            pc.wait_disconnect()
        assert pc.key
        if mode != 6:
            assert phone.wait(re.compile(rb'ui: shown settings/bt-device'), start)
            assert emu_ok('shot', phone.name, phone.log.parent / 'services.png')
            keys('down', 'center')
            assert emu_ok('shot', phone.name, phone.log.parent / 'modes.png')
            index = 2 if network == 'reverse' else 1 if network else 4 if gamepad else 0
            if audio and audio != 'speaker':
                index = 5
            keys(*(['down'] * index), 'center')
            if mode == 1:
                assert emu_ok('shot', phone.name, phone.log.parent / 'permissions.png')
                if not readonly:
                    keys('down')
                keys('center')
            assert emu_ok('shot', phone.name, phone.log.parent / 'selected.png')
            assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                          '--expect', 'link disconnected', '--timeout', 5)
        start = phone.size()
        if mode != 6:
            keys('center')
            if gamepad:
                pc.wait_disconnect()
                print('PASS Connect while automatic profile discovery is unanswered')
            assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                          '--expect', 'link connecting' if audio == 'speaker' else 'link listening', '--timeout', 5)
            assert b'ui: shown bt-incoming' not in phone.log.read_bytes()[start:]
            assert emu_ok('shot', phone.name, phone.log.parent / 'waiting.png')
        if mode == 6:
            emu.phone_sleep(phone.name, 0.6)
            assert emu_ok('shot', phone.name, phone.log.parent / 'connecting.png')
            keys('down', 'down', 'down', 'down')
            assert emu_ok('shot', phone.name, phone.log.parent / 'connecting-known.png')
            keys('up', 'up', 'up', 'up')
            pc.raw = raw
            pc.reject = reject
            pc.headphones(audio == 'headphones-aac')
        else:
            pc.connect(address, network, reconnect, gamepad, audio)
            if audio == 'speaker':
                return play_to_phone(phone, pc)
        assert b'ui: shown bt-incoming' not in phone.log.read_bytes()[start:]
        emu.phone_sleep(phone.name, 1)
        assert emu_ok('shot', phone.name, phone.log.parent / 'active.png')
        if mode == 6:
            keys('down', 'down', 'down')
            assert emu_ok('shot', phone.name, phone.log.parent / 'my-device-row.png')
            start = phone.size()
            keys('center')
            assert phone.wait(re.compile(rb'ui: shown settings/bt-device'), start)
            assert emu_ok('shot', phone.name, phone.log.parent / 'connected-local.png')
            keys('soft_right')
            keys('down')
            assert emu_ok('shot', phone.name, phone.log.parent / 'connected-known.png')
            start = phone.size()
            keys('center')
            assert phone.wait(re.compile(rb'ui: shown settings/bt-device'), start)
            keys('down', 'down', 'down')
            assert emu_ok('shot', phone.name, phone.log.parent / 'connected-auto.png')
            keys('soft_right')
            assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                          '--expect', 'link connected', '--timeout', 5)
        if not (audio or network or gamepad or readonly or reconnect):
            keys('soft_left')
            assert phone.path == 'settings/bluetooth', phone.path
            keys('center', 'down', 'center')
            assert emu_ok('shot', phone.name, phone.log.parent / 'selected-share.png')
            keys('soft_right', 'soft_right')
            keys('center', 'down', 'down', 'center')
            assert emu_ok('shot', phone.name, phone.log.parent / 'files-auto-off.png')
            keys('center', 'soft_right')
        if audio:
            codec = audio.split('-')[-1].upper()
            rate = 48000 if audio == 'sbc' else 44100
            assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                          '--expect', f'bt: codec={codec} rate={rate}')
        if network:
            router = '192.168.89.2' if network == 'reverse' else '-'
            assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                          '--expect', f'bt: local=192.168.89.1 peer=192.168.89.2 gateway={router}')
        if mode == 6:
            if cpu_max:
                assert emu_ok('serial', phone.name, '--send', f'fw89 cpu max {cpu_max}\r',
                              '--expect', f'cpu: max={cpu_max}', '--timeout', 10)
            listen(phone, pc, audio.split('-')[1], seconds, music=music, camera=camera, midi=midi)
            if not music and audio == 'headphones-sbc':
                start = phone.size()
                with ThreadPoolExecutor(max_workers=1) as rx:
                    disconnect = rx.submit(pc.wait_disconnect)
                    keys('center')
                    assert emu_ok('shot', phone.name, phone.log.parent / 'headset.png')
                    keys('down', 'down', 'center', 'down', 'down', 'down')
                    assert emu_ok('shot', phone.name, phone.log.parent / 'codecs.png')
                    keys('center')
                    disconnect.result()
                # The controller must not sleep between a stream's packets, nor the link sniff.
                awake = rb'\d' if phone.board in SGOLD else rb'1'  # the BlueMoon has no wake-up line of its own
                assert phone.wait(re.compile(rb'bluetooth: audio packets=[1-9]\d* [^\r\n]* awake=' + awake), 0)
                assert b'bluetooth: sniff' not in phone.log.read_bytes()
                assert b'bluetooth: link mode=2 status=00' not in phone.log.read_bytes()
                pc.headphones(False, preferred=True)
                assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                              '--expect', 'bt: codec=AAC rate=44100')
                assert b'ui: shown bt-incoming' not in phone.log.read_bytes()[start:]
                # The track can resume over AAC. Drain its packets until Disconnect Complete.
                with ThreadPoolExecutor(max_workers=1) as rx:
                    disconnect = rx.submit(pc.wait_disconnect)
                    emu.phone_sleep(phone.name, 1)
                    keys('center', 'up', 'center')
                    assert emu_ok('shot', phone.name, phone.log.parent / 'forget.png')
                    keys('soft_left')
                    disconnect.result()
                emu.phone_sleep(phone.name, 1)
                assert emu_ok('shot', phone.name, phone.log.parent / 'forgotten.png')
                assert emu_ok('serial', phone.name, '--send', 'fw89 bt status\r',
                              '--expect', 'bt: bonds=0', '--timeout', 10)
                print('PASS live codec switch and forget')
            return

    def auto_reconnect():
        start = phone.size()
        assert pc.key
        pc.drop_link()
        pc.connect(address, network=network, gamepad=gamepad, audio=audio)
        assert pc.encrypted and b'ui: shown bt-incoming' not in phone.log.read_bytes()[start:]
        print('PASS host reconnect without another prompt',
              audio or network or ('gamepad' if gamepad else 'read only' if readonly else 'read/write'))

    if audio:
        listen(phone, pc, audio, seconds, 48000 if audio == 'sbc' else 44100)
        auto_reconnect()
        interrupt_and_send(phone, keys, pc)
        assert emu_ok('serial', phone.name, '--send', r'fw89 audio play /data/tone.wav\r',
                      '--expect', 'audio: play 0')
        emu.phone_sleep(phone.name, 1)
        start = phone.size()
        assert emu_ok('serial', phone.name, '--send', r'fw89 audio status\r',
                      '--expect', 'output=speaker ')
        assert b'audio: status state=playing ' in phone.log.read_bytes()[start:]
        print('PASS local playback after switching from PC audio to Object Push')
        return
    if gamepad:
        import time
        emu.phone_sleep(phone.name, 1)
        keys('center', 'right', '1')
        for report in ['a1010000', 'a1000000', 'a1000001', 'a1000000']:
            assert pc.recv(66) == bytes.fromhex(report)
        chord = phone.keys['2'] + '-' + phone.keys['app_switcher']
        start = phone.size()
        assert emu_ok('mon', phone.name, 'sendkey', chord, '300')  # held, it closes the app
        assert phone.wait(re.compile(rb'ui: shown switcher keys '), start)
        assert pc.recv(66) == bytes.fromhex('a1000002')
        assert pc.recv(66) == bytes.fromhex('a1000000')
        print('PASS HID gamepad direction, buttons and release on entering the switcher')
        auto_reconnect()
        # The two-key chord above was sent outside Phone.key.
        phone.releases += 2
        assert phone.wait(re.compile(rb'ui: shown \S+ keys %d\r?\n' % phone.releases), start)
        keys('end')
        interrupt_and_send(phone, keys, pc)
        return
    if network:
        from bluetooth_pc import exercise_network, exercise_package
        auto_reconnect()
        if network == 'package':
            return exercise_package(phone, pc, keys, identity)
        exercise_network(phone, pc, keys, network, identity)
        if network == 'local':
            interrupt_and_send(phone, keys, pc)
            start = phone.size()
            assert emu_ok('serial', phone.name, '--send', r'fw89 net status\r', '--expect', 'net: OK')
            assert b'bnep0 192.168.89.1/24 RUNNING' not in phone.log.read_bytes()[start:]
            print('PASS PAN down after switching to Object Push')
        return
    auto_reconnect()
    target = bytes.fromhex('f9ec7bc4953c11d2984e525400dc9e09')
    assert pc.obex(0x80, b'\x10\x00\x10\x00' + hdr(0x46, target))[0] == 0xa0
    listing = hdr(0x42, b'x-obex/folder-listing\0')
    root = pc.get(listing)
    assert b'Data' in root and b'Config' not in root and b'Logs' not in root
    assert re.search(rb'<folder name="Data" [^>]*user-perm="' + (b'R' if readonly else b'RW') + b'"', root)
    assert emu_ok('serial', phone.name, '--send', r'fw89 logs flush\r', '--expect', 'logs: flush 0')
    assert pc.obex(0x85, b'\x02\0' + name('Logs'))[0] != 0xa0
    assert pc.obex(0x85, b'\x02\0' + name('Data'))[0] == 0xa0
    contents = pc.get(listing)
    assert b'fw89var' in contents.lower()
    assert pc.obex(0x85, b'\x02\0' + name('fw89var'))[0] == 0xa0
    folders = pc.get(listing)
    assert b'logs' in folders.lower()
    assert pc.obex(0x85, b'\x02\0' + name('logs'))[0] == 0xa0
    logs = pc.get(listing)
    assert b'dmesg.log' in logs and pc.get(name('dmesg.log'))
    probe = name('TransferTest.log')
    folder = name('TransferTest')
    if readonly:
        assert not re.search(rb'-perm="[^"]*[WD]', logs)
        assert pc.obex(0x82, probe + hdr(0x49, b'test'))[0] == 0xc3
        assert pc.obex(0x82, name('dmesg.log'))[0] == 0xc3
        assert pc.obex(0x85, bytes(2) + folder)[0] != 0xa0
    else:
        assert re.search(rb'<folder name="logs" [^>]*user-perm="[^"]*W', folders, re.I)
        for data in (b'test', b'replaced'):
            assert pc.obex(0x82, probe + hdr(0x49, data))[0] == 0xa0
            assert pc.get(probe) == data
        assert pc.obex(0x82, probe)[0] == 0xa0
        assert pc.obex(0x85, bytes(2) + folder)[0] == 0xa0
        assert pc.obex(0x85, b'\x03\0')[0] == 0xa0
        assert pc.obex(0x82, folder)[0] == 0xa0
        assert b'TransferTest' not in pc.get(listing)
    assert pc.obex(0x85, b'\x03\0')[0] == 0xa0
    assert pc.obex(0x85, b'\x02\0' + name('settings'))[0] == 0xa0
    assert pc.obex(0x85, b'\x03\0')[0] == 0xa0
    assert pc.obex(0x85, b'\x03\0')[0] == 0xa0
    print('PASS Data/fw89var settings, logs download and session permissions')
    # Reopen a browser at / while the server is still inside Data.
    for empty in (hdr(1, b''), name('')):
        assert pc.obex(0x85, b'\x02\0' + empty)[0] == 0xa0
        assert b'<folder name="Data"' in pc.get(listing)
        assert pc.obex(0x85, b'\x02\0' + name('Data'))[0] == 0xa0
    assert pc.obex(0x85, b'\x02\0' + name('fw89var'))[0] == 0xa0
    assert pc.obex(0x81)[0] == 0xa0
    assert pc.obex(0x80, b'\x10\x00\x10\x00' + hdr(0x46, target))[0] == 0xa0
    assert b'<folder name="Data"' in pc.get(listing)
    assert pc.obex(0x85, b'\x02\0' + name('Data'))[0] == 0xa0
    print('PASS OBEX root on reused session and reconnect from Data/fw89var')
    if reconnect:
        assert pc.obex(0x85, b'\x02\0' + name('fw89var'))[0] == 0xa0
        auto_reconnect()
        assert pc.obex(0x80, b'\x10\x00\x10\x00' + hdr(0x46, target))[0] == 0xa0
        assert b'<folder name="Data"' in pc.get(listing)
        assert pc.obex(0x85, b'\x02\0' + name('Data'))[0] == 0xa0
        print('PASS OBEX root after a Bluetooth disconnect inside Data/fw89var')
    if readonly:
        for xml in (root, contents):
            assert b'user-perm="R"' in xml and not re.search(rb'-perm="[^"]*[WD]', xml)
        known = name('ReadOnly.txt')
        assert pc.get(known) == b'unchanged'
        assert pc.obex(0x82, known + hdr(0x49, b'changed'))[0] == 0xc3
        assert pc.obex(0x82, known)[0] == 0xc3
        assert pc.obex(0x85, bytes(2) + name('new-folder'))[0] != 0xa0
        assert pc.get(known) == b'unchanged'
        print('PASS read-only browse, upload, delete and folder creation denied')
        if incoming:
            interrupt_and_send(phone, keys, pc, known)
        else:
            start = phone.size()
            keys('center', 'down', 'center', 'center', 'down', 'center', 'center')
            assert emu_ok('shot', phone.name, phone.log.parent / 'switch.png')
            keys('soft_left')
            pc.wait_disconnect()
            assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                          '--expect', 'link listening', '--timeout', 10)
            pc.connect(address)
            assert pc.obex(0x80, b'\x10\x00\x10\x00' + hdr(0x46, target))[0] == 0xa0
            assert pc.obex(0x85, b'\x02\0' + name('Data'))[0] == 0xa0
            assert pc.obex(0x82, known + hdr(0x49, b'changed'))[0] == 0xa0
            assert pc.get(known) == b'changed'
            assert b'ui: shown bt-incoming' not in phone.log.read_bytes()[start:]
            print('PASS switch from read-only to read/write on the same bond')
        return
    filename = name('Bluetooth-ё.bin')
    data = bytes(range(256)) * 128
    if reconnect:
        assert pc.obex(2, filename + b'\xc3' + struct.pack('>I', len(data)))[0] == 0x90
    for i in range(0, len(data), 2048):
        final = i + 2048 == len(data)
        payload = (filename if not i and not reconnect else b'') + hdr(0x49 if final else 0x48, data[i:i+2048])
        answer = pc.obex(0x82 if final else 2, payload)
        assert answer[0] == (0xa0 if final else 0x90), answer
    assert pc.get(filename, expected_size=len(data), phone=phone) == data
    if reconnect:
        assert pc.obex(2, filename + hdr(0x48, b'partial'))[0] == 0x90
        assert pc.obex(0xff)[0] == 0xa0
        assert pc.get(filename) == data
        replacement = b'complete replacement'
        assert pc.obex(0x82, filename + hdr(0x49, replacement))[0] == 0xa0
        assert pc.get(filename) == replacement
        assert b'fw89bt.' not in pc.get(listing).lower()
        print('PASS aborted PUT preserves the original and a completed PUT replaces it')
    assert pc.obex(0x82, filename)[0] == 0xa0
    assert pc.obex(0x81)[0] == 0xa0
    for timing in re.findall(rb'bluetooth: OBEX [^\r\n]+', phone.log.read_bytes()):
        print(timing.decode())
    for op in (b'PUT', b'GET'):
        assert re.search(rb'bluetooth: OBEX ' + op + rb' requests=\d+ ms=\d+ bytes=32768\r?\n',
                         phone.log.read_bytes())
    print('PASS Bluetooth FTP encrypted browse, Data/fw89var access, 32 KiB round trip and delete')


def pair_and_reboot(phone, sock, saved_key):
    assert not phone.command('test-cfg trace=1 hold=1 noanim=1 lang=en theme=dark')
    pc = PC(sock, bytes.fromhex('42000001aa00'), '1234')
    pc.sock.settimeout(30)

    def keys(*sequence):
        for key in sequence:
            if err := phone.key(key):
                raise RuntimeError(err)

    pc.disconnecting = True
    if saved_key is None:
        keys('center', 'hash', 'center')
        check_screen(phone, 'on')
        keys('down', 'center')
        check_screen(phone, 'found')
        start = phone.size()
        keys('down', 'center', 'soft_left')
        while pc.handle is None:
            pc.pump()
        assert phone.wait(re.compile(rb'ui: shown bt-incoming'), start)
        keys('soft_left')
        assert emu_ok('shot', phone.name, phone.log.parent / 'generated.png')
        keys(*(['soft_left'] * 6), *'1234', 'center')
    else:
        pc.key = saved_key
        pc.reuse = True
        start = phone.size()
        send_selected(phone, keys)
        pc.receive_file()
        assert b'ui: shown bt-incoming' not in phone.log.read_bytes()[start:]
    while pc.handle is not None:
        pc.pump()
    assert pc.key
    assert emu_ok('serial', phone.name, '--send', r'fw89 bt status\r',
                  '--expect', 'link disconnected link_error 0', '--timeout', 10)
    return pc.key


def restart(args, flash, data):
    saved_key = None
    for index, (expected, action) in enumerate([('off', 'on'), ('ready', 'off'), ('off', None)]):
        with peer(flash.parent / f'radio-{index}', expose_socket=True) as (path, sock), \
                start_args(args.board, args.name, path, flash.parent) as radio:
            run(EMU + ['start', args.name, '--device', 'siemens-' + args.board, '--flash', flash,
                       '--rw', '--serial', '--gsm', 'off', *radio])
            try:
                phone = Phone(args.name, args.board)
                assert phone.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 90)
                if b'input: END held at start' in phone.log.read_bytes():
                    assert phone.wait(re.compile(rb'input: END released'), 0, 60)
                if index == 0 and args.board in SGOLD:
                    put_files(args.name, data)
                if expected == 'ready':
                    assert phone.wait(re.compile(rb'bluetooth: controller ready'), 0)
                assert emu_ok('serial', args.name, '--send', r'fw89 bt status\r',
                              '--expect', f'bt: state {expected} error 0 link disconnected', '--timeout', 20)
                if index == 1:
                    saved_key = pair_and_reboot(phone, sock, saved_key)
                    print('PASS phone-initiated pairing retained for Object Push across a reboot')
                if action:
                    assert emu_ok('serial', args.name, '--send', f'fw89 bt {action}\\r',
                                  '--expect', 'bt: OK', '--timeout', 20)
                if index == 0:
                    assert phone.wait(re.compile(rb'bluetooth: controller ready'), 0)
                    saved_key = pair_and_reboot(phone, sock, None)
            finally:
                emu_ok('stop', args.name)
            # emu.py always runs on its own copy. Carry that copy into the next boot.
            if action:
                shutil.copyfile(phone.log.parent / 'flash.bin', flash)
    print('PASS Bluetooth switch restored on and off without any saved network')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--restart', action='store_true')
    parser.add_argument('--incoming', action='store_true')
    parser.add_argument('--incoming-connect', dest='incoming', action='store_const', const='connect')
    parser.add_argument('--incoming-direct', dest='incoming', action='store_const', const='direct')
    parser.add_argument('--inbox', dest='incoming', action='store_const', const='inbox',
                        help='another device sends files to the phone')
    parser.add_argument('--lang', choices=['en', 'ru'], default='en')
    parser.add_argument('--trial', type=int, choices=[115200, 230400, 460800, 1500000, 1625000, 2000000, 3000000, 3250000])
    parser.add_argument('--readonly', action='store_true')
    parser.add_argument('--baud', type=int)
    parser.add_argument('--board', default='el71')
    parser.add_argument('--name', default='bt-next-files')
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--network', choices=['local', 'reverse', 'package'],
                        help="package: the SSH server's package, installed, removed and replaced")
    parser.add_argument('--audio', choices=['sbc', 'aac', 'headphones-sbc', 'headphones-aac', 'speaker'])
    parser.add_argument('--midi', action='store_true', help='play the 440 Hz tone from a MIDI file')
    parser.add_argument('--sustained', action='store_true', help='check a minute of A2DP audio')
    parser.add_argument('--music-card', type=Path, help='headphones: card image with one music file at root')
    parser.add_argument('--passthrough', type=Path, help='compare AAC packets to this M4A or ADTS file')
    parser.add_argument('--reject-volume', action='store_true')
    parser.add_argument('--expect-direct', choices=('mp3', 'aac', 'flac'),
                        help='require DSP synthesis to SBC without PCM readback')
    parser.add_argument('--arm', action='store_true', help='exercise MP3 playback with the DSP decoders off')
    parser.add_argument('--cpu-max', type=int, choices=[52, 104, 208],
                        help='cap the phone clock in MHz during MP3 playback')
    parser.add_argument('--open-camera', action='store_true', help='open the viewfinder during MP3 playback')
    parser.add_argument('--memory-timing', action='store_true', help='memory as slow as the phone\'s')
    parser.add_argument('--gamepad', action='store_true')
    parser.add_argument('--reconnect', action='store_true')
    parser.add_argument('--play-seconds', type=int, help='Sustained audio duration, e.g. 155 for dropout testing')
    args = parser.parse_args()
    if args.play_seconds is not None:
        if args.play_seconds < 3:
            parser.error('--play-seconds requires at least 3 seconds')
        args.sustained = True
    if args.incoming:
        args.readonly = True
    if args.midi and (args.music_card or not (args.audio or '').startswith('headphones-')):
        parser.error('--midi requires a headphones test without a music card')
    if args.sustained and not args.audio:
        parser.error('--sustained requires --audio')
    if args.music_card and not (args.audio or '').startswith('headphones-'):
        parser.error('--music-card requires a headphones audio test')
    if args.reject_volume and not args.passthrough:
        parser.error('--reject-volume requires --passthrough')
    if args.passthrough and (not args.music_card or args.audio != 'headphones-aac'):
        parser.error('--passthrough requires --music-card and --audio headphones-aac')
    if args.expect_direct and (not args.music_card or args.arm or args.audio != 'headphones-sbc'):
        parser.error('--expect-direct requires an SBC headset and a matching-rate music card')
    if args.arm and not args.music_card:
        parser.error('--arm requires --music-card')
    if args.cpu_max and not args.music_card:
        parser.error('--cpu-max requires --music-card')
    if args.open_camera and (not args.music_card or args.board != 'el71'):
        parser.error('--open-camera requires --music-card and the EL71')
    if args.memory_timing:
        os.environ['PMB887X_MEMORY_TIMING'] = '1'
    seconds = args.play_seconds or (60 if args.sustained else 3)
    if args.music_card and not args.sustained:
        seconds = 45
    fw = [sys.executable, ROOT / 'tools/fw89.py']
    if not args.no_build:
        run(fw + ['build', '--board', args.board])
    with tempfile.TemporaryDirectory(prefix='bt-ftp-') as tmp:
        flash = Path(tmp) / 'flash.bin'
        identity = Path(tmp) / 'test_key'
        data = Path(tmp) / 'data'
        if args.readonly or args.restart or args.gamepad or args.network in ('local', 'package') or args.audio:
            data.mkdir()
            (data / 'ReadOnly.txt').write_bytes(b'unchanged')
        if args.arm:
            (data / 'fw89var').mkdir()
            (data / 'fw89var/fw89-test.cfg').write_text('audio.dsp_decoders = 0\n')
        if args.midi:
            # Format 0, 48 ticks per beat at 120 bpm. Flute A4 for 160 seconds.
            (data / 'tone.mid').write_bytes(bytes.fromhex(
                '4d546864 00000006 0000 0001 0030 4d54726b 00000010 '
                '00 c0 49 00 90 45 64 f800 80 45 00 00 ff 2f 00'))
        elif args.audio == 'speaker':
            (data / 'music').mkdir(parents=True)
            subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i', 'sine=frequency=440:duration=60',
                            '-ar', '8000', '-ac', '1', data / 'music/tone.wav'], check=True)
        elif args.audio and not args.music_card:
            # Keep audio playing through the headset controls and codec switch after capture.
            extra = 30 if args.sustained or args.audio.startswith('headphones') else 3
            subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i',
                            f'sine=frequency=440:duration={seconds + extra}', '-ac', '2', data / 'tone.wav'], check=True)
        if args.network:
            subprocess.run(['ssh-keygen', '-q', '-t', 'ecdsa', '-b', '256', '-N', '',
                            '-f', identity], check=True)
            folder = data / 'fw89var/settings'
            folder.mkdir(parents=True)
            (folder / 'authorized_keys').write_bytes(identity.with_suffix('.pub').read_bytes())
            if args.network == 'local' and args.board in ('el71', 's66'):
                from bluetooth_pc import adb_key
                adb_key(identity, folder)
        if args.network == 'package':
            sys.path.insert(0, str(ROOT / 'tools'))
            from fw89 import image_for
            image = 'sgold' if args.board in SGOLD else image_for(args.board)
            packages = ROOT / f'build/{image}/packages'
            shutil.copy(packages / 'ssh.pkg89', data / 'ssh.pkg89')
        make_flash(args.board, os.environ['FW89_FULLFLASH_' + args.board.upper()], flash,
                   data if data.exists() else None,
                   apps=([p for p in (packages / 'packages.txt').read_text().split() if p != 'agave.pkg89']
                         if args.network == 'package' else
                         ['agave.pkg89', 'ssh.pkg89'] if args.network else []) +
                   (['music.elf', 'codecs.pkg89'] if args.music_card or args.audio == 'speaker' else []),
                   disk=args.board in SGOLD and bool(args.audio or args.network in ('package', 'local')))
        if args.restart:
            return restart(args, flash, data)
        with peer(Path(tmp) / 'net', expose_socket=True) as (path, sock), ExitStack() as stack:
            if args.audio and args.audio.startswith('headphones'):
                command(sock, 0x0c24, bytes.fromhex('180404'))  # Audio, headphones
            device = 'siemens-' + args.board
            card = ['--sdcard', args.music_card.resolve()] if args.music_card else []
            if args.audio == 'speaker':
                card.append('--wav')
            if args.incoming == 'inbox':
                empty = Path(tmp) / 'card'
                empty.mkdir()
                (empty / 'readme.txt').write_text('card')
                card = ['--sdcard', empty]
            radio = stack.enter_context(start_args(args.board, args.name, path, tmp))
            run(EMU + ['start', args.name, '--device', device, '--flash', flash,
                       '--serial', '--gsm', 'off', *radio, *card])
            try:
                exercise(Phone(args.name, args.board), sock, args.network, identity, args.reconnect,
                         args.gamepad, args.audio, args.baud, args.readonly, seconds, args.incoming,
                         bool(args.music_card), args.open_camera, args.cpu_max, args.lang, args.trial,
                         args.passthrough, args.reject_volume, args.midi, data if data.exists() else None)
                if args.expect_direct:
                    log = Phone(args.name, args.board).log.read_bytes()
                    prefix = b'dsp-info: ' + args.expect_direct.encode()
                    if args.expect_direct == 'flac':
                        counters = re.findall(prefix + rb' .*?frames=(\d+) refused=0 .*?direct=(\d+)', log)
                        assert counters and counters[-1][0] == counters[-1][1] and int(counters[-1][1]), counters
                    else:
                        counters = re.findall(prefix + rb' .*?readback=(\d+) direct=(\d+)', log)
                        assert counters and counters[-1][0] == b'0' and int(counters[-1][1]), counters
                    assert re.search(rb'audio: status state=playing .*output=bluetooth .*underruns=0 direct=1', log)
                    print('PASS direct', args.expect_direct, counters[-1])
            except TimeoutError:
                emu_ok('serial', args.name, '--send', r'fw89 bt status\rfw89 bt dump\r',
                       '--expect', 'bt: usart1', '--timeout', 10)
                raise
            finally:
                emu_ok('stop', args.name)
            if args.audio == 'speaker':
                check_speaker_wav(args.name)


if __name__ == '__main__':
    main()
