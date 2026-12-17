#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Linux FT232 bulk OUT accounting for synthetic UART trials. No raw output."""
import collections
import ctypes
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import select
import struct
import sys
import time
import zlib

# Linux Documentation/usb/usbmon.rst, binary ABI (asm-generic ioctl layout).
HEADER = struct.Struct('=QBBBBHBBqiiII')
ARGS = struct.Struct('@PPN')
GET = 0x40009206 | (ARGS.size << 16)
STATS = 0x80089203


def adapter(tty):
    if not re.fullmatch(r'/dev/ttyUSB[0-9]+', tty):
        raise ValueError('Expected /dev/ttyUSB number')
    path = (Path('/sys/class/tty') / Path(tty).name / 'device').resolve(strict=True)
    usb = next(p for p in path.parents if (p / 'busnum').exists())
    if (usb / 'idVendor').read_text().strip() != '0403' or (usb / 'idProduct').read_text().strip() != '6001':
        raise ValueError('Expected FTDI 0403:6001 on the selected tty')
    bus, dev = (int((usb / key).read_text()) for key in ('busnum', 'devnum'))
    if not bus or not dev:
        raise ValueError('Missing USB address')
    return bus, dev


class Capture:
    def __init__(self, bus, dev):
        self.bus, self.dev = bus, dev
        self.pending = {}
        self.sizes = collections.Counter()
        self.submitted = self.completed = self.errors = self.truncated = 0
        self.digest = hashlib.sha256()
        self.crc = 0
        self.start = self.end = None

    def event(self, header, data):
        tag, kind, transfer, ep, dev, bus, _, absent, sec, us, status, length, cap = HEADER.unpack_from(header)
        if (bus, dev, transfer) != (self.bus, self.dev, 3) or ep & 128:
            return
        stamp = sec * 1000000 + us
        if kind == ord('S'):
            if self.start is None:
                self.start = stamp
            if tag in self.pending:
                self.errors += 1
            self.pending[tag] = length
            self.sizes[length] += 1
            self.submitted += length
            if cap != length or cap > len(data) or (absent and length):
                self.truncated += 1
            else:
                block = data[:cap]
                self.digest.update(block)
                self.crc = zlib.crc32(block, self.crc)
        elif kind in (ord('C'), ord('E')):
            self.end = stamp
            if self.pending.pop(tag, None) != length or status or kind == ord('E'):
                self.errors += 1
            self.completed += length

    def report(self, dropped):
        valid = bool(self.sizes) and not (dropped or self.pending or self.errors or self.truncated)
        return dict(submitted=self.submitted, completed=self.completed, sizes=dict(self.sizes),
                    errors=self.errors, pending=len(self.pending), truncated=self.truncated,
                    dropped=dropped, valid=valid, sha256=self.digest.hexdigest() if valid else None,
                    crc32=self.crc if valid else None,
                    elapsedUs=self.end - self.start if self.start is not None and self.end is not None else None)


def reply(obj):
    print(json.dumps(obj), flush=True)


def monitor(tty):
    bus, dev = adapter(tty)
    path = '/dev/usbmon%d' % bus
    header = ctypes.create_string_buffer(48)
    data = ctypes.create_string_buffer(65536)
    args = ARGS.pack(ctypes.addressof(header), ctypes.addressof(data), len(data))
    # Open only after the probe has reported its chip. Close on parent EOF.
    fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
    try:
        if os.geteuid() == 0 and 'SUDO_UID' in os.environ:
            os.setgroups([])
            os.setgid(int(os.environ['SUDO_GID']))
            os.setuid(int(os.environ['SUDO_UID']))
        def stats():
            return struct.unpack('=II', fcntl.ioctl(fd, STATS, bytes(8)))

        def read_event():
            fcntl.ioctl(fd, GET, args)
            if active is not None:
                active.event(header, data)

        stats()
        reply(dict(ready=True, bus=bus, device=dev))
        active = None
        deadline = time.monotonic() + 600
        while time.monotonic() < deadline:
            readable, _, _ = select.select([fd, 0], [], [], 5)
            if fd in readable:
                try:
                    read_event()
                except BlockingIOError:
                    pass
            if 0 not in readable:
                continue
            command = os.read(0, 1)
            if not command:
                return
            queued, dropped = stats()
            for _ in range(queued):
                read_event()
            if command == b'B' and active is None:
                active = Capture(bus, dev)
                reply(dict(started=True))
            elif command == b'E' and active is not None:
                reply(active.report(dropped))
                active = None
            else:
                raise ValueError('Unexpected capture boundary')
    finally:
        os.close(fd)


if __name__ == '__main__':
    if sys.argv[2:] == ['--check']:
        adapter(sys.argv[1])
    else:
        monitor(sys.argv[1])
