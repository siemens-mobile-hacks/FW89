# SPDX-License-Identifier: MIT
"""A virtual Bluetooth headset that serves itself on a thread of its own: it takes connections,
negotiates SBC or AAC as the phone asks, confirms the volume and counts the audio packets, so that
a test can press keys meanwhile, also while the phone changes the codec. The strict step by step
one is in bluetooth_files_test.py."""

import select
import struct
import threading
import time

from bluetooth_files_test import PC, words

SIGNAL, AVDTP, MEDIA, AVCTP = 1, 65, 66, 67
CAPS = {0x10: bytes.fromhex('010007080002400184850000'), 0x0c: bytes.fromhex('010007060000ffff0235')}
NAMES = {0x10: 'aac', 0x0c: 'sbc'}


class Headset(PC):
    def __init__(self, sock, key=None):
        super().__init__(sock, bytes.fromhex('42000001aa00'), '1234')
        self.disconnecting = True  # an end of the link is no error
        self.key = key
        self.reuse = key is not None
        self.caps = dict(CAPS)
        self.codec = None
        self.playing = False
        self.packets = 0
        self.links = 0
        self.volumes = []
        self.failure = None
        self.accept = True
        self.delay = 0  # seconds until it answers a connection
        self.stopping = False
        self.lock = threading.RLock()
        self.thread = threading.Thread(target=self.serve, daemon=True)

    def start(self):
        self.thread.start()
        return self

    def stop(self):
        self.stopping = True
        self.thread.join(10)

    def reset(self):
        super().reset()
        self.channels = {}
        self.codec = None
        self.playing = False
        self.media_requested = False

    def event(self, code, data):
        if code == 4 and not self.accept:
            self.command(0x040a, data[:6] + b'\x0d')
            return
        if code == 4:
            time.sleep(self.delay)
        if code == 0x18:
            self.reuse = True
        if code == 3 and not data[0]:
            self.links += 1
        super().event(code, data)

    def serve(self):
        try:
            while not self.stopping:
                if not select.select([self.sock], [], [], .1)[0]:
                    continue
                self.sock.settimeout(20)
                packet = self.pump()
                if packet:
                    with self.lock:
                        self.packet(*packet)
        except Exception as e:  # noqa: BLE001 - told to the test by check()
            self.failure = e

    def check(self):
        if self.failure:
            raise RuntimeError(f'headset: {self.failure!r}')

    def packet(self, cid, data):
        if cid == SIGNAL:
            while data:
                code, ident, size = struct.unpack_from('<BBH', data)
                self.l2cap(code, ident, data[4:4 + size])
                data = data[4 + size:]
        elif cid == AVDTP:
            self.avdtp(data)
        elif cid == MEDIA:
            self.packets += 1
        elif cid == AVCTP:
            self.avrcp(data)

    def l2cap(self, code, ident, data):
        if code == 2:
            psm, source = struct.unpack('<HH', data)
            local = AVDTP if AVDTP not in self.channels else MEDIA
            result = 0 if psm == 25 else 2
            self.signal(3, ident, words(0 if result else local, source, result, 0))
            if not result:
                self.channels[local] = source
                self.signal(4, 30 + local, words(source, 0, 0x0201, 672))
        elif code == 3:
            dest, source, result, _ = struct.unpack('<HHHH', data)
            assert result in (0, 1), result
            if not result:
                self.channels[source] = dest
                self.signal(4, 9, words(dest, 0, 0x0201, 672))
        elif code == 4:
            self.signal(5, ident, words(self.channels[struct.unpack_from('<H', data)[0]], 0, 0))
        elif code == 6:
            dest, source = struct.unpack('<HH', data)
            self.channels.pop(dest, None)
            self.signal(7, ident, data)

    def to(self, local, payload):
        self.send(self.channels[local], payload)

    def avdtp(self, p):
        if p[0] & 3:
            return  # an answer
        signal, answer = p[1], b''
        if signal == 1:
            answer = bytes.fromhex('10080c08')
        elif signal == 2:
            answer = self.caps[p[2]]
        elif signal == 3:
            self.codec = NAMES[p[2]]
        elif signal == 7:
            self.playing = True
        elif signal in (8, 9, 10):
            self.playing = False
        self.to(AVDTP, bytes([p[0] | 2, signal]) + answer)
        if signal == 7 and not self.media_requested:
            self.media_requested = True
            self.signal(2, 8, words(23, AVCTP))

    def avrcp(self, p):
        if len(p) == 14 and p[1:13] == bytes.fromhex('110e00480000195850000001'):
            self.volumes.append(p[-1])
            self.to(AVCTP, bytes([p[0] | 2, 17, 14, 9]) + p[4:])

    def suspend(self):
        """Ends the link from the headset's side, as when it is switched off."""
        with self.lock:
            self.command(0x0406, words(self.handle) + b'\x13')

    def wait(self, what, seconds=30):
        end = time.monotonic() + seconds
        while not what(self):
            self.check()
            if time.monotonic() > end:
                raise TimeoutError(f'headset: codec={self.codec} playing={self.playing} links={self.links}')
            time.sleep(.05)
