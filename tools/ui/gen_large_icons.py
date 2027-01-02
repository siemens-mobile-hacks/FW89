#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The icons package's file of the hero-size icons that the image lacks (ui/theme/icons.c).

  tools/ui/gen_large_icons.py --density regular|compact --large FILE [--icons ICONS.ttf] --out OUT

FILE has the image's own (tools/ui/large_icons.py), ICONS.ttf is tools/ui/gen_icons.py's, for the
regular density. Little-endian: "FWLI", u8 pixels a side, u8 bits per pixel (1 or 4), u16 icons;
u32 ends[2 * icons], bold ones then fill ones, by enum fw89_icon: where each picture's data ends, the
first one's starting after this table; no data for the image's. A picture is its rows without padding,
the first pixel in the high bits, raw deflate if shorter.
"""

import argparse
import json
import re
import struct
import sys
import tempfile
import zlib
from pathlib import Path

import numpy as np

import gen_pixel_icons
from icon_names import FIRST, ROOT, WEIGHTS, icon_names
from large_icons import codepoints

sys.path.insert(0, str(ROOT / 'tools/fonts'))
import build_fonts  # noqa: E402


def pixel_pictures(px):
    names, grids = gen_pixel_icons.load(px)
    return {FIRST[w] + i: np.array(grids[n, w], dtype=np.uint8)
            for i, n in enumerate(names) for w in WEIGHTS}


def font_pictures(icons, px, want):
    """As the image's fonts draw them: lv_font_conv's 4-bit glyphs in their px * px square."""
    if not want:
        return {}
    with tempfile.TemporaryDirectory() as tmp:
        build_fonts.convert('large', ['--font', str(icons), '-r', ','.join(build_fonts.ranges(want)),
                                      '--no-kerning'], px, 4, Path(tmp), px, 0)
        text = (Path(tmp) / 'large.c').read_text()
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    data = bytes(int(x, 16) for x in
                 re.findall(r'0x([0-9a-f]+)', re.search(r'glyph_bitmap\[\] = \{(.*?)\};', text, re.S)[1]))
    nibbles = np.frombuffer(data, dtype=np.uint8)
    nibbles = np.stack([nibbles >> 4, nibbles & 15], axis=1).ravel()
    fields = r'\.bitmap_index = (\d+), \.adv_w = \d+, \.box_w = (\d+), \.box_h = (\d+), ' \
             r'\.ofs_x = (-?\d+), \.ofs_y = (-?\d+)'
    glyphs = [tuple(map(int, m)) for m in re.findall(fields, text)][1:]
    if len(glyphs) != len(want):
        sys.exit(f'gen_large_icons: lv_font_conv made {len(glyphs)} glyphs, not {len(want)}')
    out = {}
    for cp, (at, w, h, x, y) in zip(want, glyphs):
        # An edge that only touches the next pixel may lie outside the square.
        big = np.zeros((px + 4, px + 4), dtype=np.uint8)
        top = 2 + px - y - h
        big[top:top + h, 2 + x:2 + x + w] = nibbles[2 * at:2 * at + w * h].reshape(h, w)
        out[cp] = big[2:-2, 2:-2]
    return out


def packed(picture, bpp):
    bits = np.unpackbits(picture.ravel()[:, None], axis=1)[:, -bpp:]
    raw = np.packbits(bits.ravel()).tobytes()
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    small = c.compress(raw) + c.flush()
    return small if len(small) < len(raw) else raw


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--density', required=True, choices=['regular', 'compact'])
    p.add_argument('--large', required=True, type=Path)
    p.add_argument('--icons', type=Path)
    p.add_argument('--out', required=True, type=Path)
    a = p.parse_args()
    density = json.loads((ROOT / 'doc/ui/tokens.json').read_text())['density'][a.density]
    px = density['icon']['hero']
    count = len(icon_names())
    image = set(codepoints(a.large))
    order = [FIRST[w] + i for w in WEIGHTS for i in range(count)]
    want = sorted(set(order) - image)
    pixel = density['fontSource'] == 'pixel'
    if not pixel and not a.icons:
        p.error('--icons is required for this density')
    pictures = pixel_pictures(px) if pixel else font_pictures(a.icons, px, want)
    bpp = 1 if pixel else 4
    at, ends, data = 8 + 4 * len(order), [], []
    for cp in order:
        if cp not in image:
            data.append(packed(pictures[cp], bpp))
            at += len(data[-1])
        ends.append(at)
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_bytes(struct.pack('<4sBBH', b'FWLI', px, bpp, count) +
                      struct.pack(f'<{len(ends)}I', *ends) + b''.join(data))


if __name__ == '__main__':
    main()
