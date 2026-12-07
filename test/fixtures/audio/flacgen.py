#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""FLAC streams with the coding choices encoders rarely make (standard library only).

The DSP FLAC decoder (T5.1d) has a path for each of these, and dr_flac decodes them all:
escape-coded residual partitions (raw bits 0 to 17), the 5-bit Rice parameters of method 1,
wasted bits, verbatim and constant subframes in every channel assignment, odd and variable block
sizes, 8-, 12- and 16-bit samples, partition order 8 and LPC with shifts 0 and 15.

  flacgen.py OUTDIR    writes flac_gen_*.flac
"""

import hashlib
import math
import random
import struct
import sys
from pathlib import Path


class Bits:
    def __init__(self):
        self.out = bytearray()
        self.acc = 0
        self.n = 0

    def put(self, value, n):
        if n == 0:
            return
        self.acc = (self.acc << n) | (value & ((1 << n) - 1))
        self.n += n
        while self.n >= 8:
            self.n -= 8
            self.out.append((self.acc >> self.n) & 0xFF)
        self.acc &= (1 << self.n) - 1

    def signed(self, value, n):
        assert -(1 << (n - 1)) <= value < (1 << (n - 1)), (value, n)
        self.put(value, n)

    def unary(self, q):
        for _ in range(q):
            self.put(0, 1)
        self.put(1, 1)

    def align(self):
        if self.n:
            self.put(0, 8 - self.n)


def crc8(data):
    c = 0
    for b in data:
        c ^= b
        for _ in range(8):
            c = ((c << 1) ^ 0x07) & 0xFF if c & 0x80 else (c << 1) & 0xFF
    return c


def crc16(data):
    c = 0
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x8005) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c


def utf8_number(n):
    if n < 0x80:
        return bytes([n])
    extra = 1
    while n >= 1 << (6 + 5 * extra):
        extra += 1
    out = [(0xFF00 >> (extra + 1)) & 0xFF | (n >> (6 * extra))]
    for i in range(extra - 1, -1, -1):
        out.append(0x80 | ((n >> (6 * i)) & 0x3F))
    return bytes(out)


FIXED = {0: [], 1: [1], 2: [2, -1], 3: [3, -3, 1], 4: [4, -6, 4, -1]}


def bits_for(v):
    """Bits of the smallest signed field that holds v."""
    n = 1
    while not -(1 << (n - 1)) <= v < (1 << (n - 1)):
        n += 1
    return n


def zigzag(r):
    return 2 * r if r >= 0 else -2 * r - 1


def residual(b, res, order, block, part_order, method, ks):
    """ks: per partition, an int Rice parameter, ("esc", bits) or None (best Rice parameter)."""
    b.put(method, 2)
    b.put(part_order, 4)
    per = block >> part_order
    pos = 0
    kbits, esc = (5, 31) if method else (4, 15)
    for p in range(1 << part_order):
        count = per - order if p == 0 else per
        part = res[pos:pos + count]
        pos += count
        k = ks[p % len(ks)] if ks else None
        if isinstance(k, tuple):
            raw = max([k[1]] + [bits_for(r) for r in part]) if part else k[1]
            b.put(esc, kbits)
            b.put(raw, 5)
            for r in part:
                if raw:
                    b.signed(r, raw)
            continue
        if k is None:
            mean = sum(zigzag(r) for r in part) / max(len(part), 1)
            k = max(0, min(esc - 1, int(math.log2(mean)) if mean >= 1 else 0))
        b.put(k, kbits)
        for r in part:
            u = zigzag(r)
            b.unary(u >> k)
            b.put(u, k)


def subframe(b, x, bps, kind, wasted=0, **opt):
    """Writes channel x (ints of bps bits) as kind: constant, verbatim, fixed or lpc."""
    if wasted:
        assert all(v % (1 << wasted) == 0 for v in x)
        x = [v >> wasted for v in x]
        bps -= wasted
    b.put(0, 1)
    if kind == "constant":
        assert len(set(x)) == 1
        b.put(0, 6)
    elif kind == "verbatim":
        b.put(1, 6)
    elif kind == "fixed":
        b.put(8 + opt["order"], 6)
    else:
        b.put(31 + len(opt["coefs"]), 6)
    if wasted:
        b.put(1, 1)
        b.unary(wasted - 1)
    else:
        b.put(0, 1)
    if kind == "constant":
        b.signed(x[0], bps)
        return
    if kind == "verbatim":
        for v in x:
            b.signed(v, bps)
        return
    if kind == "fixed":
        coefs, shift = FIXED[opt["order"]], 0
    else:
        coefs, shift = opt["coefs"], opt["shift"]
    order = len(coefs)
    for v in x[:order]:
        b.signed(v, bps)
    if kind == "lpc":
        prec = opt.get("precision", 15)
        b.put(prec - 1, 4)
        b.signed(shift, 5)
        for c in coefs:
            b.signed(c, prec)
    res = []
    for n in range(order, len(x)):
        pred = sum(c * x[n - 1 - j] for j, c in enumerate(coefs)) >> shift
        res.append(x[n] - pred)
    residual(b, res, order, len(x), opt.get("part_order", 0), opt.get("method", 0), opt.get("ks"))


def frame(number, block, rate_code, bps, assignment, channels, subs, variable=False,
          sample=None):
    """subs: per subframe (samples, kind, options). Returns the frame's bytes."""
    hdr = bytearray([0xFF, 0xF8 | (1 if variable else 0)])
    if block == 192:
        bs, tail = 1, b""
    elif block in (576, 1152, 2304, 4608):
        bs, tail = 2 + [576, 1152, 2304, 4608].index(block), b""
    elif block in [256 << i for i in range(8)]:
        bs, tail = 8 + [256 << i for i in range(8)].index(block), b""
    elif block <= 256:
        bs, tail = 6, bytes([block - 1])
    else:
        bs, tail = 7, struct.pack(">H", block - 1)
    hdr.append(bs << 4 | rate_code)
    size_code = {8: 1, 12: 2, 16: 4}[bps]
    hdr.append(assignment << 4 | size_code << 1)
    hdr += utf8_number(sample if variable else number)
    hdr += tail
    hdr.append(crc8(hdr))
    b = Bits()
    b.out = bytearray(hdr)
    for i, (x, kind, opt) in enumerate(subs):
        side = (assignment == 8 and i == 1) or (assignment == 9 and i == 0) or \
            (assignment == 10 and i == 1)
        subframe(b, x, bps + (1 if side else 0), kind, **opt)
    b.align()
    data = bytes(b.out)
    return data + struct.pack(">H", crc16(data))


def decorrelate(left, right, assignment):
    if assignment == 8:
        return [left, [l - r for l, r in zip(left, right)]]
    if assignment == 9:
        return [[l - r for l, r in zip(left, right)], right]
    if assignment == 10:
        return [[(l + r) >> 1 for l, r in zip(left, right)], [l - r for l, r in zip(left, right)]]
    return [left, right]


def streaminfo(rate, channels, bps, min_block, max_block, total, frames, pcm):
    md5 = hashlib.md5()
    width = (bps + 7) // 8
    for frame_pcm in pcm:
        for v in frame_pcm:
            md5.update((v & ((1 << (8 * width)) - 1)).to_bytes(width, "little"))
    sizes = [len(f) for f in frames]
    info = struct.pack(">HH", min_block, max_block)
    info += min(sizes).to_bytes(3, "big") + max(sizes).to_bytes(3, "big")
    packed = rate << 44 | (channels - 1) << 41 | (bps - 1) << 36 | total
    info += packed.to_bytes(8, "big") + md5.digest()
    return b"fLaC" + bytes([0x80, 0, 0, 34]) + info


RATE_CODES = {8000: 4, 16000: 5, 22050: 6, 24000: 7, 32000: 8, 44100: 9, 48000: 10}


class Signal:
    def __init__(self, seed, bps, rate):
        self.rnd = random.Random(seed)
        self.bps = bps
        self.rate = rate
        self.t = 0

    def take(self, n, noise=0.05, tone=0.4, hz=440.0, phase=0.0):
        top = (1 << (self.bps - 1)) - 1
        out = []
        for _ in range(n):
            v = tone * math.sin(2 * math.pi * hz * self.t / self.rate + phase) \
                + noise * (2 * self.rnd.random() - 1)
            out.append(max(-top - 1, min(top, round(v * top))))
            self.t += 1
        return out


def stream(path, rate, channels, bps, plan, variable=False):
    """plan: per frame (block, assignment, [(kind, options), ...], signal options)."""
    sig_l = Signal(1, bps, rate)
    sig_r = Signal(2, bps, rate)
    frames, pcm = [], []
    sample = 0
    for number, (block, assignment, kinds, sig) in enumerate(plan):
        left = sig_l.take(block, **sig.get("l", {}))
        right = sig_r.take(block, **sig.get("r", {}))
        if sig.get("wasted"):
            w = sig["wasted"]
            left = [v >> w << w for v in left]
            right = [v >> w << w for v in right]
        if sig.get("constant") is not None:
            left = [sig["constant"]] * block
            right = [-sig["constant"] - 1] * block
        if channels == 1:
            chans = [left]
            pcm.append(left)
        else:
            chans = decorrelate(left, right, assignment)
            pcm.append([v for pair in zip(left, right) for v in pair])
        subs = [(x, kind, opt) for x, (kind, opt) in zip(chans, kinds)]
        frames.append(frame(number, block, RATE_CODES[rate], bps, assignment, channels, subs,
                            variable, sample))
        sample += block
    blocks = [p[0] for p in plan]
    min_block = min(blocks[:-1]) if len(blocks) > 1 else blocks[0]
    data = streaminfo(rate, channels, bps, 16 if variable else min_block, max(blocks), sample,
                      frames, pcm) + b"".join(frames)
    Path(path).write_bytes(data)


def lpc(order, shift):
    """A smooth predictor as LPC: the order-2 fixed predictor, a little spread over `order`
    taps (shift <= 12 keeps 2 << shift in 15 bits)."""
    coefs = [0] * order
    coefs[0] = 2 << shift
    coefs[1] = -(1 << shift)
    if order > 2:
        coefs[0] -= 1
        coefs[order - 1] += 1
    return coefs


def average(order, shift):
    """A moving average over `order` taps; its coefficients fit 15 bits up to shift 15."""
    coefs = [(1 << shift) // order] * order
    coefs[0] += (1 << shift) - sum(coefs)
    return coefs


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    k = lambda **o: o  # noqa: E731
    # 16-bit stereo, 44.1 kHz: every assignment with each subframe kind.
    plan = []
    for a in (1, 8, 9, 10):
        plan += [
            (4096, a, [("fixed", k(order=2, part_order=4)), ("lpc", k(coefs=lpc(8, 12),
                       shift=12, part_order=3))], {}),
            (4096, a, [("verbatim", k()), ("verbatim", k())], {"l": k(noise=0.9, tone=0.0),
                       "r": k(noise=0.9, tone=0.0)}),
            (1152, a, [("constant", k()), ("constant", k())], {"constant": -12345}),
            (4608, a, [("fixed", k(order=4, part_order=8)), ("fixed", k(order=4))], {}),
            (2048, a, [("fixed", k(order=4, part_order=8)), ("fixed", k(order=0,
                       part_order=2, ks=[("esc", 0), ("esc", 17), None, ("esc", 5)]))], {}),
            (1024, a, [("lpc", k(coefs=average(32, 15), shift=15, part_order=4,
                       method=1, ks=[None, 18, ("esc", 16), 20])), ("fixed", k(order=1,
                       method=1, part_order=1, ks=[16, 30]))], {"l": k(noise=0.6),
                       "r": k(noise=0.7)}),
            (2048, a, [("fixed", k(order=3, wasted=2)), ("lpc", k(coefs=lpc(4, 0), shift=0,
                       precision=4, wasted=3))], {"wasted": 3}),
            (1152, a, [("fixed", k(order=1, ks=[("esc", 0)])), ("fixed", k(order=2,
                       ks=[("esc", 0)]))], {"constant": 5}),
        ]
    stream(out / "flac_gen_16_44k_st.flac", 44100, 2, 16, plan, variable=True)
    # 16-bit stereo, variable block sizes, odd sizes, 48 kHz.
    plan = [(b, 10, [("fixed", k(order=2)), ("lpc", k(coefs=lpc(12, 12), shift=12))], {})
            for b in (16, 17, 255, 256, 4607, 1000, 4608, 333)]
    stream(out / "flac_gen_var_48k_st.flac", 48000, 2, 16, plan, variable=True)
    # 12-bit stereo, 32 kHz, and 8-bit mono, 16 kHz.
    plan = [(4096, a, [("lpc", k(coefs=lpc(6, 11), shift=11, part_order=2)),
                       ("fixed", k(order=2, ks=[("esc", 13)]))], {}) for a in (1, 8, 9, 10)]
    stream(out / "flac_gen_12_32k_st.flac", 32000, 2, 12, plan)
    plan = [(1152, 0, [(kind, opt)], sig) for kind, opt, sig in (
        ("fixed", k(order=3), {}), ("verbatim", k(), {}), ("constant", k(), {"constant": 7}),
        ("lpc", k(coefs=lpc(10, 9), shift=9, ks=[("esc", 9)]), {}),
        ("fixed", k(order=1, wasted=2), {"wasted": 2}))]
    stream(out / "flac_gen_8_16k_mo.flac", 16000, 1, 8, plan)


if __name__ == "__main__":
    main()
