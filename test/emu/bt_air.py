# SPDX-License-Identifier: MIT
"""The air between the phone and a virtual headset, which btvirt leaves out.

Radio sits between the emulator's H4 socket and btvirt's. Each ACL packet of the phone takes the
time on the air of the smallest packet type that holds it, one after the other, and at STALLS the
air stands still for a while, as when a body is in the way. btvirt gets the packet after that and
gives the buffer back, so the phone has as few buffers as with a real controller. Everything goes by
the phone's clock. Sound is a headset that keeps the media packets with that clock.

A real controller never waits for a CPU. On a loaded host the phone runs on while the processes here
don't, and it gets no buffers back: Radio.held has those times, which say nothing about the phone."""

import bisect
import collections
import socket
import struct
import subprocess
import threading
import time

import emu
from bt_headset import Headset, MEDIA

SLOT = 625e-6
# Bytes of an ACL packet without its header, and the slots of a DH1, DH3 or DH5 with its answer.
AIR = ((27, 2), (183, 4), (339, 6))

HELD_S = 0.06  # the headset's side was this late: the host's doing
STOP_S = 0.5   # a stall no buffer covers
SETTLE_S = 1.5 # after either the sound is whole again

PHONE_US = emu.phone_us


class Clock:
    """The phone's time in seconds, read a few times a second and drawn on between the readings.
    The monitor takes one client at a time and doesn't queue them fairly: while this reads, others
    get the counter from here (us()), and hold `monitor` for anything else."""
    def __init__(self, name):
        self.monitor = threading.Lock()
        self.name, self.on = name, True
        self.at = (time.monotonic(), 0.0, 0.0)  # host, phone, phone seconds per host second
        self.raw, self.last = None, 0.0
        self.lock = threading.Lock()
        threading.Thread(target=self.work, daemon=True).start()

    def work(self):
        while self.on:
            with self.monitor:
                raw, host = PHONE_US(self.name), time.monotonic()
            if raw is not None:
                was, phone, _ = self.at
                step = ((raw - self.raw) % (1 << 32)) / 1e6 if self.raw is not None else 0.0
                self.raw = raw
                self.at = (host, phone + step, min(1.0, step / max(host - was, 1e-3)))
            time.sleep(.04)

    def us(self, name):
        return self.raw if self.on and name == self.name else PHONE_US(name)

    def now(self):
        host, phone, rate = self.at
        with self.lock:
            # No further than HELD_S: when the host holds the emulator up, a reading is seconds late,
            # and a clock that had run on would stand still until the phone has caught up.
            self.last = max(self.last, phone + min((time.monotonic() - host) * rate, HELD_S))
            return self.last


def exactly(sock, n):
    data = b''
    while len(data) < n:
        part = sock.recv(n - len(data))
        if not part:
            raise ConnectionError
        data += part
    return data


def near(t, times):
    return any(a <= t <= b + SETTLE_S for a, b in list(times))


class Radio:
    def __init__(self, path, server, clock, stall_ms=0, every_s=0, repeat=0.0):
        self.path, self.server, self.clock = path, server, clock
        self.stall, self.every, self.repeat = stall_ms / 1000, every_s, repeat
        self.free = 0.0       # when the air is free again
        self.due = every_s    # the next stall
        self.stalls = self.packets = 0
        self.held = []        # (from, to) by the phone's clock
        self.stopped = []     # the same, of stalls longer than any headset's buffer
        self.sent = collections.deque()  # when btvirt got each packet whose buffer it still has
        self.listener = socket.socket(socket.AF_UNIX)
        self.listener.bind(str(path))
        self.listener.listen(1)
        threading.Thread(target=self.serve, daemon=True).start()
        threading.Thread(target=self.watch, daemon=True).start()

    def late(self, since):
        now = self.clock.now()
        if now - since > HELD_S:
            self.held.append((since, now))

    def watch(self):
        """This process itself didn't get the CPU."""
        while self.listener.fileno() >= 0:
            last = self.clock.now()
            time.sleep(.005)
            self.late(last)

    def excuses(self, t):
        """Whether the host had held the headset up shortly before T, or the air had stopped."""
        return near(t, self.held) or near(t, self.stopped)

    def serve(self):
        while True:
            try:
                phone = self.listener.accept()[0]
            except OSError:
                return
            far = socket.socket(socket.AF_UNIX)
            far.connect(str(self.server))
            self.sent.clear()
            back = threading.Thread(target=self.copy, args=(far, phone), daemon=True)
            back.start()
            try:
                self.send(phone, far)
            except (ConnectionError, OSError):
                pass
            for s in (phone, far):
                try:
                    s.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
            back.join(5)
            phone.close()
            far.close()

    def copy(self, src, dst):
        rest = b''
        try:
            while data := src.recv(4096):
                dst.sendall(data)
                rest = self.returned(rest + data)
        except OSError:
            pass

    def returned(self, data):
        """Takes btvirt's whole packets off DATA, for the buffers they give back."""
        while len(data) >= 5:
            if data[0] == 4:
                size = 3 + data[2]
            elif data[0] == 2:
                size = 5 + struct.unpack_from('<H', data, 3)[0]
            else:
                return data[1:]
            if len(data) < size:
                break
            if data[:2] == b'\x04\x13':  # Number of Completed Packets
                for i in range(data[3]):
                    for _ in range(struct.unpack_from('<H', data, 6 + 4 * i)[0]):
                        if self.sent:
                            self.late(self.sent.popleft())
            data = data[size:]
        return data

    def send(self, phone, far):
        while True:
            kind = exactly(phone, 1)
            if kind == b'\x01':
                head = exactly(phone, 3)
                far.sendall(kind + head + exactly(phone, head[2]))
                continue
            if b'\x30' <= kind <= b'\x33':  # TI's sleep handshake (doc/hw/bluetooth.md)
                far.sendall(kind)
                continue
            if kind != b'\x02':
                raise ConnectionError(f'H4 type {kind}')
            head = exactly(phone, 4)
            size = struct.unpack_from('<H', head, 2)[0]
            data = exactly(phone, size)
            now = self.clock.now()
            slots = next((s for most, s in AIR if size <= most), AIR[-1][1])
            if self.every and now >= self.due:
                self.due = max(self.due, now - self.every) + self.every
                self.free = max(self.free, now) + self.stall
                if self.stall > STOP_S:
                    self.stopped.append((now, self.free))
                self.stalls += 1
            self.free = max(self.free, now) + slots * SLOT * (1 + self.repeat)
            self.packets += 1
            while (left := self.free - self.clock.now()) > 0:
                time.sleep(min(left, .002))
            self.late(self.free)
            self.sent.append(self.clock.now())
            far.sendall(kind + head + data)

    def close(self):
        self.listener.close()
        self.path.unlink(missing_ok=True)


class Sound(Headset):
    """Keeps the media packets."""
    clock = air = None

    def __init__(self, sock):
        super().__init__(sock)
        self.media = []

    def packet(self, cid, data):
        if cid == MEDIA:
            self.media.append((self.clock.now(), self.codec, data))
        super().packet(cid, data)

    def take(self):
        with self.lock:
            media, self.media = self.media, []
        return media


class Heard(collections.namedtuple('Heard', 'lost low_ms dry length got times')):
    """dry: the phone's times when the buffer ran dry."""
    def when(self, s):
        """The phone's time when second S of the sound came."""
        return self.times[min(bisect.bisect_left(self.got, s), len(self.times) - 1)]


def decode(media, out):
    """Writes the packets' sound to OUT, a WAV file; ffmpeg decodes it."""
    codec = media[0][1]
    if codec == 'sbc':
        data, form = b''.join(d[13:] for _, _, d in media), 'sbc'
    else:
        data, part, form = b'', b'', 'loas'
        for _, _, d in media:
            part += d[12:]
            if d[1] & 0x80:  # the frame's last packet
                data += struct.pack('>HB', 0x56e0 | len(part) >> 8, len(part) & 255) + part
                part = b''
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', form, '-i', 'pipe:', '-c:a', 'pcm_s16le', out],
                   input=data, check=True)


def follow(media, rate, start_ms=150):
    """What a headset hears that begins to play with START_MS in its buffer: the packets that are
    missing, the lowest level after the lead has been filled, and when its buffer ran dry."""
    lost = sum((b[2][2] << 8 | b[2][3]) != ((a[2][2] << 8 | a[2][3]) + 1) % 65536
               for a, b in zip(media, media[1:]))
    first = struct.unpack_from('>I', media[0][2], 4)[0]
    got = [((struct.unpack_from('>I', d, 4)[0] - first) % (1 << 32)) / rate for _, _, d in media]
    times = [t for t, _, _ in media]
    i = bisect.bisect_left(got, start_ms / 1000)
    if i >= len(got):
        return Heard(lost, None, [], got[-1], got, times)
    base, dry, low = times[i], [], None
    for t, at in zip(times[i:-1], got[i + 1:]):
        left = at - (t - base)
        if left < 0:
            dry.append(t)
            base = t - at + start_ms / 1000
        elif t - times[i] > 1:
            low = left if low is None else min(low, left)
    return Heard(lost, None if low is None else round(low * 1000), dry, got[-1], got, times)


def connect(phone, headset, check_screen):
    """Switches Bluetooth on through the menus and pairs with HEADSET, which must be the only one."""
    import re

    def keys(*seq):
        for k in seq:
            if err := phone.key(k):
                raise RuntimeError(err)
    keys('center', 'hash', 'up', 'center', 'center')
    assert phone.wait(re.compile(rb'controller ready '), 0, 60)
    check_screen(phone, 'on')
    headset.start()
    keys('down', 'center')
    check_screen(phone, 'found')
    keys('down', 'center', 'soft_right', 'center', 'soft_left')
    assert phone.wait(re.compile(rb'ui: shown bt-incoming'), 0, 60)
    keys(*'1234', 'center')
    headset.wait(lambda h: h.playing, 60)


def choose(phone, headset, codec):
    """SBC or AAC on the connected headset's page. Leaves Bluetooth's list with the headset focused."""
    def to_headset():
        # Which row has the focus after a connection depends on when it came.
        while phone.path != 'settings/settings':
            press('soft_right')
        press('center', 'down')

    def press(*seq):
        for k in seq:
            if err := phone.key(k):
                raise RuntimeError(err)
    links = headset.links
    to_headset()
    press('center', *['down'] * 4, 'center', *['down'] * {'sbc': 1, 'aac': 2}[codec], 'center')
    headset.wait(lambda h: h.links > links and h.playing and h.codec == codec, 60)
    to_headset()
