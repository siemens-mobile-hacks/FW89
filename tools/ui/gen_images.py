#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Writes the UI's images for one board as RGB565 LVGL image descriptors: ui_images.c/.h.

  tools/ui/gen_images.py (--board el71|s75|s68 | --density compact|regular) --out DIR

For each theme of doc/ui/tokens.json:
  - the idle screen's wallpaper, drawn the way the mockup's .wall CSS draws it (a vertical
    wallTop to wallBottom gradient, faint rings of text at 5 % every 1.6 space.l around
    (10 %, 108 %), and a wallGlow ellipse 130 % x 60 % at 60 %, fading out at 62 %), dithered.
    Only the dark theme's is stored (ui_img_wall_stored). The firmware draws another scheme's by
    an affine colour map of the stored pixels (ui/appmgr/wallpaper.c; tint_apply() is the same in
    Python). A wallpaper is a blend of four colours with weights that depend only on the position,
    so such a map gives any scheme's within the dither (owner, D66's amendment: "keep one copy and
    tint"), and it is linear in those four colours: ui_img_wall_fit, fitted here, makes it of them;
  - the boot image (assets/images/boot/boot-source.webp) at bootImage pixels on the mockup's
    .bglow: a bootImage x 1.2 square with a radial bootGlow fading to bg, cut to the screen
    width. The snowflake is stored once, with its alpha (ui_img_boot_snow, raw deflate of its
    RGB565 plane then its alpha plane), and the firmware draws it on the theme's glow at run
    time (ui/chrome/layer.c boot_image(); boot_compose() is the same in Python): one picture for
    both themes (owner, D66's amendment: "store one copy of the snowflake").
The firmware draws images, not these gradients (doc/ui/README.md, "Look"). Needs Pillow and numpy.
"""

import argparse
import json
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
BOOT = ROOT / 'assets/images/boot/boot-source.webp'
SS = 4  # supersampling for the rings and the glow edge
BAYER4_N = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]])
BAYER4 = BAYER4_N / 16 + 1 / 32


def rgb(hexstr):
    if isinstance(hexstr, np.ndarray):
        return hexstr
    h = hexstr.lstrip('#')
    return np.array([int(h[i:i + 2], 16) for i in (0, 2, 4)], dtype=np.float64)


def wall(colors, d):
    w, h = d['screen']['width'], d['screen']['height']
    ys, xs = np.mgrid[0:h * SS, 0:w * SS].astype(np.float64)
    x, y = (xs + 0.5) / SS, (ys + 0.5) / SS
    top, bottom = rgb(colors['wallTop']), rgb(colors['wallBottom'])
    t = (y / h)[..., None]
    img = top * (1 - t) + bottom * t
    cx, cy = 0.10 * w, 1.08 * h
    period = 1.6 * d['space']['l']
    dist = np.hypot(x - cx, y - cy)
    ring = (dist % (period + 1)) >= period
    a = (ring * 0.05)[..., None]
    img = img * (1 - a) + rgb(colors['text']) * a
    e = np.hypot((x - cx) / (1.3 * w), (y - cy) / (0.6 * h))
    a = (np.clip(1 - e / 0.62, 0, 1) * 0.6)[..., None]
    img = img * (1 - a) + rgb(colors['wallGlow']) * a
    img = img.reshape(h, SS, w, SS, 3).mean(axis=(1, 3))
    return img


BOOT_STOPS = (0.33, 0.57, 0.93)  # the glow's radii, as fractions of half the box
BOOT_MID = 0.3  # the middle stop: bootGlow x 0.3 + bg x 0.7


def boot_geometry(d):
    """The snowflake's size, the glow's box, the columns kept of it and the snowflake's offset
    in the box."""
    size = d['bootImage']
    box = round(size * 1.2)
    return size, box, min(box, d['screen']['width']), (box - size) // 2


def boot_snow(d):
    """The snowflake at bootImage pixels: (RGB565 levels, alpha); transparent pixels are black."""
    size = d['bootImage']
    s = np.asarray(Image.open(BOOT).convert('RGBA').resize((size, size), Image.LANCZOS)).astype(np.int64)
    a = s[..., 3]
    lv = np.stack([s[..., 0] >> 3, s[..., 1] >> 2, s[..., 2] >> 3], -1) * (a > 0)[..., None]
    return lv, a


def boot_snow_packed(lv, a):
    px = (lv[..., 0] << 11) | (lv[..., 1] << 5) | lv[..., 2]
    raw = px.astype('<u2').tobytes() + a.astype(np.uint8).tobytes()
    z = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
    return z.compress(raw) + z.flush()


def boot_stops(colors, box):
    """The glow's stops: radii in sixteenths of a half pixel from the centre, colours in 8.8."""
    glow, bg = rgb(colors['bootGlow']), rgb(colors['bg'])
    cols = [glow, glow * BOOT_MID + bg * (1 - BOOT_MID), bg]
    return [round(s * box * 16) for s in BOOT_STOPS], np.round(np.array(cols) * 256).astype(np.int64)


def isqrt(n):
    r = np.floor(np.sqrt(n.astype(np.float64))).astype(np.int64)
    r -= r * r > n
    r += (r + 1) * (r + 1) <= n
    return r


def boot_compose(lv, a, d, stops, cols):
    """What boot_image() in ui/chrome/layer.c draws: the glow, then the snowflake over it, in
    RGB565 levels, truncated as rgb565() does without the dither."""
    size, box, w, off = boot_geometry(d)
    cut = (box - w) // 2
    ys, xs = np.mgrid[0:box, 0:w].astype(np.int64)
    dx, dy = 2 * (xs + cut) + 1 - box, 2 * ys + 1 - box
    n = (dx * dx + dy * dy) << 8
    r = isqrt(n)
    inv = [((1 << 20) + (stops[k + 1] - stops[k]) // 2) // (stops[k + 1] - stops[k]) for k in range(2)]
    k = (r >= stops[1]).astype(np.int64)
    s0 = np.array(stops)[k]
    t = np.minimum(((r - s0) * np.array(inv)[k]) >> 8, 4096)
    g = (cols[k] * 4096 + (cols[k + 1] - cols[k]) * t[..., None]) >> 12
    g = np.where((n < stops[0] ** 2)[..., None], cols[0], g)
    g = np.where((n >= stops[2] ** 2)[..., None], cols[2], g)
    shift = np.array([11, 10, 11])
    out = g >> shift
    sl = np.zeros((box, w, 3), np.int64)
    sa = np.zeros((box, w), np.int64)
    sx0, sx1 = max(off - cut, 0), min(off - cut + size, w)
    sl[off:off + size, sx0:sx1] = lv[:, sx0 - off + cut:sx1 - off + cut]
    sa[off:off + size, sx0:sx1] = a[:, sx0 - off + cut:sx1 - off + cut]
    bits = np.array([5, 6, 5])
    s8 = (sl << (8 - bits)) | (sl >> (2 * bits - 8))
    aa = sa[..., None]
    mix = (g * (255 - aa) + s8 * 256 * aa) // (255 * (1 << shift))
    out = np.where(aa == 255, sl, np.where(aa == 0, out, mix))
    return out


def rgb565(img, dither):
    h, w, _ = img.shape
    # Truncated as LVGL converts its own colours, so flat areas meet LVGL's background exactly.
    levels = np.array([31.0, 63.0, 31.0])
    v = img / 256 * (levels + 1)
    if dither:
        v = v + np.tile(BAYER4, (h // 4 + 1, w // 4 + 1))[:h, :w][..., None]
    v = np.clip(np.floor(v), 0, levels).astype(np.uint16)
    px = (v[..., 0] << 11) | (v[..., 1] << 5) | v[..., 2]
    return px.astype('<u2').tobytes()


LEVELS = np.array([31.0, 63.0, 31.0])
WALL_STORED = 'dark'  # the theme whose wallpaper is stored; the others are tinted from it
TINT_SHIFT = 12
TINT_ONE = 1 << TINT_SHIFT
WALL_COLORS = ('wallTop', 'wallBottom', 'text', 'wallGlow')
FIT_SHIFT = 24
FIT_ONE = 1 << FIT_SHIFT


def levels565(data, h, w):
    v = np.frombuffer(data, '<u2').reshape(h, w).astype(np.int64)
    return np.stack([v >> 11 & 31, v >> 5 & 63, v & 31], -1)


def tint_fit(stored, h, w, d):
    """The map F from a scheme's four wallpaper colours (WALL_COLORS, 8 bits a channel) to the tint
    of the stored wallpaper's RGB565 pixels, in 1/FIT_ONE: with T the colours' RGB565 levels,
    m[c][i] = sum over the colours k of F[i][k] * T[k][c], and the scheme's level is
    (m[c][0] * r5 + m[c][1] * g6 + m[c][2] * b5 + m[c][3]) / TINT_ONE. It is the least squares fit
    over the screen's pixels: on the stored (dithered) pixels, that keeps the dither from being
    amplified."""
    x = levels565(stored, h, w).reshape(-1, 3).astype(np.float64)
    x = np.hstack([x, np.ones((len(x), 1))])
    black = np.zeros(3)
    weights = np.stack([wall({c: np.ones(3) if c == k else black for c in WALL_COLORS}, d)[..., 0]
                        for k in WALL_COLORS], -1).reshape(-1, len(WALL_COLORS))
    f, *_ = np.linalg.lstsq(x, weights, rcond=None)
    return np.round(f * FIT_ONE).astype(np.int64)


def tint_of(fit, colors):
    """The tint of a scheme's colours, as tint_matrix() in ui/appmgr/wallpaper.c makes it."""
    t = np.stack([rgb(colors[k]) for k in WALL_COLORS]).astype(np.int64) * np.array([32, 64, 32])
    q = fit @ t * TINT_ONE // 256
    return ((q + FIT_ONE // 2) // FIT_ONE).T


def tint_apply(stored, h, w, m):
    """What ui_wallpaper() makes of the stored pixels with tint m (ui/appmgr/wallpaper.c)."""
    x = levels565(stored, h, w)
    q = np.einsum('hwi,ci->hwc', x, m[:, :3]) + m[:, 3]
    t = np.tile(BAYER4_N, (h // 4 + 1, w // 4 + 1))[:h, :w]
    v = (q + ((2 * t + 1) << (TINT_SHIFT - 5))[..., None]) >> TINT_SHIFT
    v = np.clip(v, 0, LEVELS.astype(np.int64))
    return ((v[..., 0] << 11) | (v[..., 1] << 5) | v[..., 2]).astype('<u2').tobytes()


def c_image(name, img, dither, data=None):
    h, w, _ = img.shape
    data = data if data is not None else rgb565(img, dither)
    lines = [f'static const uint8_t {name}_px[{len(data)}] = {{']
    for i in range(0, len(data), 24):
        lines.append('\t' + ', '.join(f'0x{b:02x}' for b in data[i:i + 24]) + ',')
    lines += ['};', '',
              f'static const lv_image_dsc_t {name} = {{',
              '\t.header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, '
              f'.w = {w}, .h = {h}, .stride = {w * 2}}},',
              f'\t.data_size = {len(data)},', f'\t.data = {name}_px,', '};', '']
    return lines


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    g = p.add_mutually_exclusive_group(required=True)
    g.add_argument('--board')
    g.add_argument('--density', choices=['compact', 'regular'])
    p.add_argument('--tokens', type=Path, default=ROOT / 'doc/ui/tokens.json')
    p.add_argument('--out', type=Path, required=True)
    a = p.parse_args()
    tok = json.loads(a.tokens.read_text())
    if a.density:
        d = tok['density'][a.density]
    else:
        d = next((x for x in tok['density'].values()
                  if a.board in [x['board'], *x.get('boards', [])]), None)
        if d is None:
            raise SystemExit(f'gen_images: no density for board {a.board} in {a.tokens}')
    c = ['/* Generated by tools/ui/gen_images.py; do not edit. */', '#include "lvgl.h"', '',
         '#include "ui_images.h"', '']
    stored = wall(tok['color'][WALL_STORED], d)
    sh, sw, _ = stored.shape
    stored_px = rgb565(stored, True)
    c += c_image(f'wall_{WALL_STORED}', stored, True, stored_px)
    fit = tint_fit(stored_px, sh, sw, d)
    size, box, bw, off = boot_geometry(d)
    snow = boot_snow_packed(*boot_snow(d))
    radii = boot_stops(tok['color'][WALL_STORED], box)[0]
    c.append(f'const uint8_t ui_img_boot_snow[{len(snow)}] = {{')
    for i in range(0, len(snow), 24):
        c.append('\t' + ', '.join(f'0x{b:02x}' for b in snow[i:i + 24]) + ',')
    c += ['};', '',
          f'const lv_image_dsc_t *const ui_img_wall_stored = &wall_{WALL_STORED};',
          'const uint32_t ui_img_wall_colors[4] = {'
          + ', '.join('0x' + tok['color'][WALL_STORED][k][1:7] for k in WALL_COLORS) + '};',
          'const int32_t ui_img_wall_fit[4][4] = {']
    c += ['\t{' + ', '.join(str(int(v)) for v in row) + '},' for row in fit]
    c.append('};')
    h = ['/* Generated by tools/ui/gen_images.py; do not edit. */', '#pragma once', '',
         '#include <stdint.h>', '', '#include "lvgl.h"', '',
         '/* The idle wallpaper is stored for one set of colours, ui_img_wall_colors (0xRRGGBB: the',
         '   top, the bottom, the text of the rings, the glow); others are tinted from it',
         '   (ui_wallpaper()): per channel, the RGB565 level is',
         '   (m[0] * r5 + m[1] * g6 + m[2] * b5 + m[3]) >> UI_IMG_TINT_SHIFT after the 4x4 ordered',
         '   dither, with m the sum of ui_img_wall_fit over the four colours\' levels. */',
         f'#define UI_IMG_TINT_SHIFT {TINT_SHIFT}',
         f'#define UI_IMG_FIT_SHIFT {FIT_SHIFT}',
         'extern const lv_image_dsc_t *const ui_img_wall_stored;',
         'extern const uint32_t ui_img_wall_colors[4];',
         'extern const int32_t ui_img_wall_fit[4][4];', '',
         '/* The boot image, drawn by boot_image() (ui/chrome/layer.c): the snowflake,',
         '   UI_IMG_BOOT_SIZE pixels square at UI_IMG_BOOT_OFF in a UI_IMG_BOOT_BOX square of glow',
         '   that is cut to its middle UI_IMG_BOOT_W columns. ui_img_boot_snow is the raw deflate of',
         '   the snowflake\'s RGB565 plane, then its alpha plane. The glow is radial: at R = 16 x the',
         '   distance from the box centre in half pixels, the colour is bootGlow',
         '   up to UI_IMG_BOOT_R0, then linear to UI_IMG_BOOT_MID % bootGlow on bg at',
         '   UI_IMG_BOOT_R1 and to bg at UI_IMG_BOOT_R2, and bg beyond. */',
         f'#define UI_IMG_BOOT_SIZE {size}',
         f'#define UI_IMG_BOOT_BOX {box}',
         f'#define UI_IMG_BOOT_W {bw}',
         f'#define UI_IMG_BOOT_OFF {off}',
         f'#define UI_IMG_BOOT_MID {round(BOOT_MID * 100)}',
         f'#define UI_IMG_BOOT_R0 {radii[0]}',
         f'#define UI_IMG_BOOT_R1 {radii[1]}',
         f'#define UI_IMG_BOOT_R2 {radii[2]}',
         f'extern const uint8_t ui_img_boot_snow[{len(snow)}];', '']
    a.out.mkdir(parents=True, exist_ok=True)
    (a.out / 'ui_images.c').write_text('\n'.join(c) + '\n')
    (a.out / 'ui_images.h').write_text('\n'.join(h))


if __name__ == '__main__':
    main()
