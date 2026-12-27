#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""What the emulated camera sees in the tests (`--camera`), generated, never committed: every
pixel comes from integer arithmetic here, so the files and the screenshots made from them are the
same on every host.

  bars    640x512 PNG (the sensor's 5:4, scaled 2x): eight full-intensity colour bars over a
          16-step grey ramp
  shapes  800x600 PNG (4:3, so the emulator crops 25 columns each side): a red disc, a green
          triangle, a blue square and a yellow ring on a gradient, a white frame with black
          corner blocks, a fine checkerboard
  spot    640x512 PNG (5:4): white, with a black middle a little wider than the 4x zoom's field
  clip    160x128 (5:4), 15 frames/s, 45 frames (3 s, looped by the emulator): a white box
          crossing a gradient 6 pels a frame, the frame number in binary in the top row, a
          background hue that turns with the frame, still colour bars (20 pels each) along the
          bottom; PNG frames in AVI, which GStreamer's
          avidemux and pngdec decode losslessly
  mosaic  the clip for a zoom: the same size, rate and length; soft random tiles, which look
          different at every scale in every part of the picture, a turning hue, a moving box, and
          the frame number in cells within the middle quarter, which 4x still shows

The emulator scales a picture to fill the 1280x1024 sensor by nearest neighbour and crops the
other aspect around the centre (qemu backends/videodev.c videodev_scale_frame); sensor() does the
same here, so the tests know which input pixel each sensor pixel is.

  test/emu/camera_input.py OUTDIR    writes bars.png, shapes.png, spot.png, clip.avi and
                                     mosaic.avi there
"""
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image

SENSOR_W, SENSOR_H = 1280, 1024
CLIP_W, CLIP_H, CLIP_FPS, CLIP_FRAMES = 160, 128, 15, 45
CLIP_BARS_TOP = 100
# 100 % bars, left to right, then the ramp's 16 greys.
BARS = [(255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0), (255, 0, 255), (255, 0, 0),
        (0, 0, 255), (0, 0, 0)]
BARS_W, BARS_H, RAMP_TOP = 640, 512, 384


def bars():
    img = np.zeros((BARS_H, BARS_W, 3), np.uint8)
    for i, c in enumerate(BARS):
        img[:RAMP_TOP, i * BARS_W // 8:(i + 1) * BARS_W // 8] = c
    for i in range(16):
        img[RAMP_TOP:, i * BARS_W // 16:(i + 1) * BARS_W // 16] = i * 17
    return img


def spot():
    img = np.full((BARS_H, BARS_W, 3), 255, np.uint8)
    img[176:336, 220:420] = 0
    return img


def shapes():
    w, h = 800, 600
    y, x = np.mgrid[0:h, 0:w]
    img = np.zeros((h, w, 3), np.uint8)
    img[..., 0] = 40 + x * 120 // w
    img[..., 1] = 60 + y * 100 // h
    img[..., 2] = 140 - (x + y) * 80 // (w + h)
    disc = (x - 220) ** 2 + (y - 200) ** 2 < 110 ** 2
    img[disc] = (230, 30, 30)
    tri = (y > 340) & (y < 540) & (np.abs(x - 220) * 2 < (y - 340))
    img[tri] = (30, 200, 40)
    img[(x >= 440) & (x < 620) & (y >= 120) & (y < 300)] = (30, 40, 220)
    ring = (x - 560) ** 2 + (y - 440) ** 2
    img[(ring < 90 ** 2) & (ring >= 60 ** 2)] = (240, 220, 20)
    checker = (x >= 660) & (x < 760) & (y >= 40) & (y < 140)
    img[checker] = np.where((((x // 8) ^ (y // 8)) & 1)[checker, None] == 1, 250, 10)
    frame = (x < 8) | (x >= w - 8) | (y < 8) | (y >= h - 8)
    img[frame] = 255
    corner = ((x < 48) | (x >= w - 48)) & ((y < 48) | (y >= h - 48)) & ~frame
    img[corner] = 0
    return img


def clip_frame(n):
    """Frame n of the clip (RGB, CLIP_H x CLIP_W)."""
    y, x = np.mgrid[0:CLIP_H, 0:CLIP_W]
    img = np.zeros((CLIP_H, CLIP_W, 3), np.uint8)
    hue = n * 80 // CLIP_FRAMES
    img[..., 0] = 20 + x * 120 // CLIP_W + hue
    img[..., 1] = 40 + y * 120 // CLIP_H
    img[..., 2] = 220 - x * 100 // CLIP_W - hue
    bx = 6 * n % (CLIP_W + 32) - 32
    img[(x >= bx) & (x < bx + 32) & (y >= 48) & (y < 96)] = 250
    # The frame number, 6 bits, as 16-pel cells of the top 16 rows: white 1, black 0.
    for bit in range(6):
        img[:16, 8 + bit * 24:8 + bit * 24 + 16] = 255 if n >> (5 - bit) & 1 else 0
    # Still colour bars below, 20 pels each: edges for the field of view.
    for i, c in enumerate(BARS):
        img[CLIP_BARS_TOP:, i * 20:(i + 1) * 20] = c
    return img


def mosaic_frame(n):
    """Frame n of the mosaic clip (RGB, CLIP_H x CLIP_W)."""
    y, x = np.mgrid[0:CLIP_H, 0:CLIP_W]
    tile = (y // 8 * 20 + x // 8).astype(np.uint32)
    grey = 70 + ((tile * 2654435761 + 12345) >> 13) % 100
    hue = n * 80 // CLIP_FRAMES
    img = np.stack([grey + hue, grey + 20, grey + 80 - hue], -1).astype(np.uint8)
    bx = 6 * n % (CLIP_W + 32) - 32
    img[(x >= bx) & (x < bx + 32) & (y >= 80) & (y < 112)] = 250
    # The frame number: two rows of three cells of 6 pels in the middle, light 1, dark 0
    # (black and white changing places are more than the MPEG-4 encoder codes cleanly).
    for bit in range(6):
        top, left = 58 + bit // 3 * 6, 71 + bit % 3 * 6
        img[top:top + 6, left:left + 6] = 210 if n >> (5 - bit) & 1 else 50
    return img


def write_clip(path, frame=clip_frame):
    """A clip as PNG frames in AVI; raises without ffmpeg."""
    frames = b''.join(frame(n).tobytes() for n in range(CLIP_FRAMES))
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgb24',
                    '-s', f'{CLIP_W}x{CLIP_H}', '-r', str(CLIP_FPS), '-i', '-', '-c:v', 'png',
                    '-f', 'avi', str(path)], input=frames, check=True)


def write(outdir):
    """The pictures and (with ffmpeg) clip.avi and mosaic.avi in outdir; their paths by name."""
    outdir = Path(outdir)
    outdir.mkdir(parents=True, exist_ok=True)
    out = {}
    for name, fn in (('bars', bars), ('shapes', shapes), ('spot', spot)):
        out[name] = outdir / f'{name}.png'
        Image.fromarray(fn()).save(out[name], optimize=False)
    if shutil.which('ffmpeg'):
        out['clip'] = outdir / 'clip.avi'
        write_clip(out['clip'])
        out['mosaic'] = outdir / 'mosaic.avi'
        write_clip(out['mosaic'], mosaic_frame)
    return out


def resolve(spec, outdir):
    """A --camera value with a generated input named: image:bars, image:shapes, image:spot,
    video:clip, video:mosaic become that file in outdir; anything else is returned unchanged."""
    kind, _, name = spec.partition(':')
    if (kind, name) in (('image', 'bars'), ('image', 'shapes'), ('image', 'spot'),
                        ('video', 'clip'), ('video', 'mosaic')):
        return f'{kind}:{write(outdir)[name]}'
    return spec


def sensor(img):
    """The 1280x1024 RGB picture the emulator's sensor sees for img (H x W x 3)."""
    h, w = img.shape[:2]
    cw, ch = w, h
    if w * SENSOR_H > h * SENSOR_W:
        cw = h * SENSOR_W // SENSOR_H
    else:
        ch = w * SENSOR_H // SENSOR_W
    left, top = (w - cw) // 2, (h - ch) // 2
    ys = top + np.arange(SENSOR_H) * ch // SENSOR_H
    xs = left + np.arange(SENSOR_W) * cw // SENSOR_W
    return img[ys][:, xs]


def sensor_yuv(rgb):
    """The OV9650 model's full-range YCbCr of a sensor picture, back to RGB as FW89 converts it
    (full-range BT.601), with the chroma of each pixel pair averaged: what a lossless pipeline
    would show (float, H x W x 3)."""
    r, g, b = (rgb[..., i].astype(np.int32) for i in range(3))
    yy = (77 * r + 150 * g + 29 * b) >> 8
    rs, gs, bs = (v[:, 0::2] + v[:, 1::2] for v in (r, g, b))
    cb = 128 + ((-43 * rs - 85 * gs + 128 * bs) >> 9)
    cr = 128 + ((128 * rs - 107 * gs - 21 * bs) >> 9)
    cb = np.repeat(cb, 2, axis=1).astype(np.float64) - 128
    cr = np.repeat(cr, 2, axis=1).astype(np.float64) - 128
    out = np.stack([yy + 1.402 * cr, yy - 0.344136 * cb - 0.714136 * cr, yy + 1.772 * cb], -1)
    return np.clip(out, 0, 255)


def box(img, w, h):
    """img (float or uint8, H x W x C) averaged down to w x h by whole blocks."""
    ih, iw = img.shape[:2]
    fy, fx = ih // h, iw // w
    a = img[:h * fy, :w * fx].astype(np.float64)
    return a.reshape(h, fy, w, fx, -1).mean(axis=(1, 3))


def psnr(a, b):
    mse = np.mean((np.asarray(a, np.float64) - np.asarray(b, np.float64)) ** 2)
    return 99.0 if mse == 0 else 10 * np.log10(255 ** 2 / mse)


def luma(rgb):
    rgb = np.asarray(rgb, np.float64)
    return 0.299 * rgb[..., 0] + 0.587 * rgb[..., 1] + 0.114 * rgb[..., 2]


def ssim(a, b):
    """Mean SSIM of two luma pictures over 8x8 windows (Wang et al. 2004's constants)."""
    a, b = np.asarray(a, np.float64), np.asarray(b, np.float64)
    h, w = a.shape[0] // 8 * 8, a.shape[1] // 8 * 8
    def blocks(v):
        return v[:h, :w].reshape(h // 8, 8, w // 8, 8).swapaxes(1, 2).reshape(-1, 64)
    x, y = blocks(a), blocks(b)
    mx, my = x.mean(1), y.mean(1)
    vx, vy = x.var(1), y.var(1)
    cov = ((x - mx[:, None]) * (y - my[:, None])).mean(1)
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    return float(np.mean((2 * mx * my + c1) * (2 * cov + c2) /
                         ((mx ** 2 + my ** 2 + c1) * (vx + vy + c2))))


def best_shift(got, ref, reach=6):
    """The (dx, dy) within +-reach that moves got onto ref best (luma MSE over the overlap)."""
    g, r = luma(got), luma(ref)
    h, w = g.shape
    best = None
    for dy in range(-reach, reach + 1):
        for dx in range(-reach, reach + 1):
            a = g[max(0, dy):h + min(0, dy), max(0, dx):w + min(0, dx)]
            b = r[max(0, -dy):h + min(0, -dy), max(0, -dx):w + min(0, -dx)]
            mse = float(np.mean((a - b) ** 2))
            if best is None or mse < best[0]:
                best = (mse, dx, dy)
    return best[1], best[2]


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    for name, path in write(sys.argv[1]).items():
        print(name, path)
