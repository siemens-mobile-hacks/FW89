#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The codec comparison's I420 sequences, 45 frames at 15 frames/s, at 176x144 and 320x240:
pattern (the recorder's test pattern, sdk/src/camera.c), object and pan (camera-bench's scenes),
akiyo, foreman, mobile (Xiph derf clips, every 2nd frame; 320x240 is the CIF's centre) and
heldstill (foreman's first frame with sensor noise).
  gen_seqs.py WORK/dl/derf WORK/seq"""
import sys
from pathlib import Path

import numpy as np

N = 45


def pattern(w, h):
    out = []
    for f in range(N):
        y = np.zeros((h, w), np.uint8)
        cb = np.zeros((h // 2, w // 2), np.uint8)
        cr = np.zeros_like(cb)
        x = np.arange(w)
        for p in range(h // 2):
            u = x + f
            box = (f * 4) % w
            inb = (x >= box) & (x < box + 32) & (p >= 20) & (p < 36)
            y0 = (60 + (u * 3 + p * 4) % 80 + (((u // 8) ^ (p // 4)) & 1) * 40) % 256
            y[2 * p] = np.where(inb, 220, y0)
            y[2 * p + 1] = np.where(inb, 220, (y0 + 6) % 256)
            xc = np.arange(w // 2)
            cb[p] = 128 + (xc + f // 2) % 40 - 20
            cr[p] = 128 + p % 32 - 16
        out.append((y, cb, cr))
    return out


def scene_luma(x, y, box_x):
    v = 64 + (x * 3 + y * 2) % 96 + (((x // 8) ^ (y // 8)) & 1) * 40
    if box_x >= 0:
        inb = (x >= box_x) & (x < box_x + 64) & (y >= 88) & (y < 152)
        v = np.where(inb, 200 - ((x - box_x) ^ (y - 88)) % 48, v)
    return v.astype(np.uint8)


def bench_scene(w, h, pan):
    """camera-bench's scene: the 320x240 frame's centre; luma exact, chroma as its format-2
    groups give it (the half-resolution chroma at x/2 + i + pan/2)."""
    fw, fh = 320, 240
    ox, oy = (fw - w) // 2, (fh - h) // 2
    out = []
    for f in range(N):
        sh = 3 * f if pan else 0
        bx = -1 if pan else 40 + 4 * f
        yy, xx = np.mgrid[0:fh, 0:fw]
        y = scene_luma(xx + sh, yy, bx)
        py, px = np.mgrid[0:fh // 2, 0:fw // 2]
        cb = (128 + ((px + sh // 2) % 80) - 40).astype(np.uint8)
        cr = np.broadcast_to((128 + (py % 64) - 32).astype(np.uint8), cb.shape)
        out.append((y[oy:oy + h, ox:ox + w], cb[oy // 2:(oy + h) // 2, ox // 2:(ox + w) // 2],
                    cr[oy // 2:(oy + h) // 2, ox // 2:(ox + w) // 2]))
    return out


def y4m(path):
    data = path.read_bytes()
    head, rest = data.split(b'\n', 1)
    tok = dict((t[:1], t[1:]) for t in head.split()[1:])
    w, h = int(tok[b'W']), int(tok[b'H'])
    fs = w * h * 3 // 2
    frames = []
    pos = 0
    while pos < len(rest):
        nl = rest.index(b'\n', pos)
        buf = np.frombuffer(rest, np.uint8, fs, nl + 1)
        frames.append((buf[:w * h].reshape(h, w), buf[w * h:w * h * 5 // 4].reshape(h // 2, w // 2),
                       buf[w * h * 5 // 4:].reshape(h // 2, w // 2)))
        pos = nl + 1 + fs
    return w, h, frames


def derf(dl, name, w, h):
    src = dl / f'{name}_{"qcif" if w == 176 else "cif"}.y4m'
    sw, sh, frames = y4m(src)
    ox, oy = (sw - w) // 2 & ~1, (sh - h) // 2 & ~1
    return [(f[0][oy:oy + h, ox:ox + w], f[1][oy // 2:(oy + h) // 2, ox // 2:(ox + w) // 2],
             f[2][oy // 2:(oy + h) // 2, ox // 2:(ox + w) // 2]) for f in frames[0:2 * N:2]]


def heldstill(dl, w, h):
    base = derf(dl, 'foreman', w, h)[0]
    rng = np.random.default_rng(89)
    out = []
    for _ in range(N):
        out.append(tuple(np.clip(p.astype(np.int16) + rng.normal(0, 2, p.shape).round(), 0, 255)
                         .astype(np.uint8) for p in base))
    return out


def main():
    dl, outdir = Path(sys.argv[1]), Path(sys.argv[2])
    outdir.mkdir(parents=True, exist_ok=True)
    for w, h in ((176, 144), (320, 240)):
        seqs = {'pattern': pattern(w, h), 'object': bench_scene(w, h, False),
                'pan': bench_scene(w, h, True), 'heldstill': heldstill(dl, w, h)}
        for name in ('akiyo', 'foreman', 'mobile'):
            seqs[name] = derf(dl, name, w, h)
        for name, frames in seqs.items():
            with open(outdir / f'{name}{w}.yuv', 'wb') as f:
                for planes in frames:
                    for p in planes:
                        f.write(np.ascontiguousarray(p, np.uint8).tobytes())
            print(name, w, h, len(frames))


main()
