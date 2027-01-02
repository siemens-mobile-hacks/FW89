#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The icons package's file of the hero-size icons that the image lacks (ui/theme/icons.c).

  tools/ui/gen_large_icons.py --density regular|compact --large FILE --out OUT

FILE has the image's own (tools/ui/large_icons.py). Little-endian: "FWLI", u8 pixels a side, u8 bits
per pixel (4), u16 icons; u32 ends[2 * icons], bold ones then fill ones, by enum fw89_icon: where each
picture's data ends, the first one's starting after this table; no data for the image's. A picture is
its rows without padding, the first pixel in the high bits, raw deflate if shorter.
"""

import argparse
import json
import struct
import zlib
from pathlib import Path

from gen_icons import TOKENS, in_image, pictures
from icon_names import WEIGHTS, icon_names

BPP = 4


def packed(rows, px):
    edge = (px - len(rows)) // 2
    line, side = [0] * px, [0] * edge
    square = [line] * edge + [side + r + side for r in rows] + [line] * edge
    v = [x for r in square for x in r]
    raw = bytes(a << 4 | b for a, b in zip(v[::2], v[1::2]))
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    small = c.compress(raw) + c.flush()
    return small if len(small) < len(raw) else raw


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--density', required=True, choices=['regular', 'compact'])
    p.add_argument('--large', required=True, type=Path)
    p.add_argument('--out', required=True, type=Path)
    a = p.parse_args()
    px = json.loads(TOKENS.read_text())['density'][a.density]['icon']['hero']
    names, grids = icon_names(), pictures('hero', px)
    image = in_image(a.large, grids)
    at, ends, data = 8 + 4 * 2 * len(names), [], []
    for w in WEIGHTS:
        for n in names:
            if (n, w) not in image:
                data.append(packed(grids[n, w], px))
                at += len(data[-1])
            ends.append(at)
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_bytes(struct.pack('<4sBBH', b'FWLI', px, BPP, len(names)) +
                      struct.pack(f'<{len(ends)}I', *ends) + b''.join(data))


if __name__ == '__main__':
    main()
