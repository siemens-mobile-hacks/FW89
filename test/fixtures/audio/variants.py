#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Byte-level fixture variants for gen.sh (standard library only).

  variants.py id3 IN OUT          prepend an ID3v2.3 tag (title and 512 bytes of padding)
  variants.py id3v1 IN OUT        append an ID3v1 tag
  variants.py co64 IN OUT         rewrite an MP4's stco boxes as co64 (moov must follow mdat)
  variants.py vbri IN OUT         prepend a VBRI header frame to an MP3 without one
  variants.py noise N OUT         N pseudo-random bytes (fixed seed)
"""

import random
import struct
import sys


def syncsafe(n):
    return bytes([(n >> 21) & 0x7F, (n >> 14) & 0x7F, (n >> 7) & 0x7F, n & 0x7F])


def id3v2(title="Fixture"):
    text = b"\x00" + title.encode("latin-1")
    frame = b"TIT2" + struct.pack(">I", len(text)) + b"\x00\x00" + text
    body = frame + b"\x00" * 512
    return b"ID3\x03\x00\x00" + syncsafe(len(body)) + body


def id3v1(title="Fixture"):
    return (b"TAG" + title.encode("latin-1").ljust(30, b"\x00") + b"FW89".ljust(30, b"\x00")
            + b"".ljust(30, b"\x00") + b"2026" + b"".ljust(30, b"\x00") + b"\xff")


CONTAINERS = {b"moov", b"trak", b"mdia", b"minf", b"stbl"}


def boxes(data, start, end):
    pos = start
    while pos + 8 <= end:
        size, kind = struct.unpack(">I4s", data[pos:pos + 8])
        hdr = 8
        if size == 1:
            size = struct.unpack(">Q", data[pos + 8:pos + 16])[0]
            hdr = 16
        elif size == 0:
            size = end - pos
        yield kind, pos, hdr, size
        pos += size


def rebuild(data, kind, pos, hdr, size):
    if kind in CONTAINERS:
        body = b"".join(rebuild(data, *b) for b in boxes(data, pos + hdr, pos + size))
        return struct.pack(">I4s", 8 + len(body), kind) + body
    if kind == b"stco":
        ver_flags, count = struct.unpack(">II", data[pos + 8:pos + 16])
        offs = struct.unpack(f">{count}I", data[pos + 16:pos + 16 + 4 * count])
        body = struct.pack(">II", ver_flags, count) + struct.pack(f">{count}Q", *offs)
        return struct.pack(">I4s", 8 + len(body), b"co64") + body
    return data[pos:pos + size]


def co64(data):
    top = list(boxes(data, 0, len(data)))
    kinds = [b[0] for b in top]
    if kinds.index(b"moov") < kinds.index(b"mdat"):
        sys.exit("co64: moov must come after mdat")
    return b"".join(rebuild(data, *b) for b in top)


BITRATES = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320]
RATES = [44100, 48000, 32000]


def mpeg1_frame_len(h):
    br = BITRATES[h[2] >> 4] * 1000
    rate = RATES[(h[2] >> 2) & 3]
    return 144 * br // rate + ((h[2] >> 1) & 1)


def vbri(data):
    if data[0] != 0xFF or (data[1] & 0xFE) != 0xFA:
        sys.exit("vbri: expects MPEG-1 layer III at offset 0")
    frames, pos = 0, 0
    while pos + 4 <= len(data) and data[pos] == 0xFF:
        pos += mpeg1_frame_len(data[pos:pos + 4])
        frames += 1
    hdr = bytes([data[0], data[1], data[2] & ~0x02, data[3]])
    frame = bytearray(mpeg1_frame_len(hdr))
    frame[0:4] = hdr
    total = len(frame) + len(data)
    frame[36:36 + 26] = (b"VBRI" + struct.pack(">HHHIIHHHH", 1, 576, 75, total, frames, 0, 1, 2, 0))
    return bytes(frame) + data


def main():
    cmd = sys.argv[1]
    if cmd == "noise":
        rnd = random.Random(89)
        data = bytes(rnd.getrandbits(8) for _ in range(int(sys.argv[2])))
        open(sys.argv[3], "wb").write(data)
        return
    data = open(sys.argv[2], "rb").read()
    if cmd == "id3":
        data = id3v2() + data
    elif cmd == "id3v1":
        data = data + id3v1()
    elif cmd == "co64":
        data = co64(data)
    elif cmd == "vbri":
        data = vbri(data)
    else:
        sys.exit(f"variants.py: unknown command {cmd}")
    open(sys.argv[3], "wb").write(data)


if __name__ == "__main__":
    main()
