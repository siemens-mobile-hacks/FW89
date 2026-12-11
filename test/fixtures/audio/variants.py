#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Byte-level fixture variants for gen.sh (standard library only).

  variants.py id3 IN OUT          prepend an ID3v2.3 tag (title and 512 bytes of padding)
  variants.py id3v1 IN OUT        append an ID3v1 tag
  variants.py co64 IN OUT         rewrite an MP4's stco boxes as co64 (moov must follow mdat)
  variants.py vbri IN OUT         prepend a VBRI header frame to an MP3 without one
  variants.py adif IN OUT         rewrite ADTS AAC as ADIF (one header, the raw data blocks after
                                  it), the container of the phones' own ringtones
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


class Bits:
    def __init__(self):
        self.out = bytearray()
        self.acc = 0
        self.n = 0

    def put(self, value, width):
        for i in reversed(range(width)):
            self.acc = self.acc << 1 | (value >> i) & 1
            self.n += 1
            if self.n == 8:
                self.out.append(self.acc)
                self.acc = self.n = 0

    def align(self):
        while self.n:
            self.put(0, 1)


def adif(data):
    """ADTS frames (one raw data block each, as FFmpeg writes them) as an ADIF stream."""
    blocks = []
    pos = 0
    first = None
    while pos + 7 <= len(data):
        h = data[pos:pos + 7]
        if h[0] != 0xFF or (h[1] & 0xF6) != 0xF0 or (h[6] & 3) != 0:
            sys.exit("variants.py adif: not single-block ADTS")
        size = (h[3] & 3) << 11 | h[4] << 3 | h[5] >> 5
        hdr = 7 if h[1] & 1 else 9
        first = first or h
        blocks.append(data[pos + hdr:pos + size])
        pos += size
    profile = first[2] >> 6
    rate_index = (first[2] >> 2) & 0xF
    channels = (first[2] & 1) << 2 | first[3] >> 6
    if channels not in (1, 2):
        sys.exit("variants.py adif: mono or stereo only")
    rate = (96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025,
            8000)[rate_index]
    raw = sum(len(b) for b in blocks)
    b = Bits()
    b.out += b"ADIF"
    b.put(0, 1)  # copyright_id_present
    b.put(0, 2)  # original_copy, home
    b.put(0, 1)  # bitstream_type: constant rate, as the phones' files
    b.put(raw * 8 * rate // (1024 * len(blocks)), 23)
    b.put(0, 4)  # one program config element
    b.put(0, 20)  # adif_buffer_fullness
    b.put(0, 4)  # element_instance_tag
    b.put(profile, 2)
    b.put(rate_index, 4)
    b.put(1, 4)  # front elements
    b.put(0, 4 + 4 + 2 + 3 + 4)  # side, back, LFE, data, coupling
    b.put(0, 3)  # no mixdowns, no matrix
    b.put(channels == 2, 1)  # front element: CPE or SCE
    b.put(0, 4)
    b.align()
    b.put(0, 8)  # comment_field_bytes
    return bytes(b.out) + b"".join(blocks)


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
    elif cmd == "adif":
        data = adif(data)
    else:
        sys.exit(f"variants.py: unknown command {cmd}")
    open(sys.argv[3], "wb").write(data)


if __name__ == "__main__":
    main()
