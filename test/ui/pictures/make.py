#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Writes the pictures of test/ui/pictures.walk (and test/emu/pictures_test.py's card) into this
directory: a landscape JPEG, a PNG with transparency, an animated GIF whose frames last 2 s (the
walk's screenshots come before the second) and a cut-short PNG, with a fixed modification time
(the Info screen shows it). Run it with the venv's Python after changing it; the files are
committed. --touch only sets the times again, as the walk's test does after a checkout.
"""
import io
import os
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent


def landscape():
    h, w = 240, 320
    y, x = np.mgrid[0:h, 0:w]
    sky = np.stack([90 + 60 * y / h, 140 + 60 * y / h, 230 - 20 * y / h], -1)
    hill = (y > 150 + 30 * np.sin(x / 40.0)).astype(float)[..., None]
    grass = np.stack([60 + 0 * x, 150 - 50 * (y - 150) / 90, 70 + 0 * x], -1)
    img = sky * (1 - hill) + grass * hill
    sun = ((x - 250) ** 2 + (y - 60) ** 2 < 30 ** 2)[..., None]
    img = img * (1 - sun) + np.array([255, 220, 90]) * sun
    im = Image.fromarray(np.clip(img, 0, 255).astype(np.uint8), 'RGB')
    d = ImageDraw.Draw(im)
    d.rectangle((40, 120, 100, 180), fill=(170, 60, 50))
    d.polygon([(32, 122), (70, 88), (108, 122)], fill=(90, 40, 40))
    d.rectangle((62, 150, 78, 180), fill=(60, 40, 30))
    im.save(HERE / 'landscape.jpg', quality=85)


def dots():
    im = Image.new('RGBA', (96, 96), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    for i, c in enumerate([(230, 60, 60), (60, 180, 80), (60, 110, 230), (240, 190, 40)]):
        x, y = 12 + (i % 2) * 40, 12 + (i // 2) * 40
        d.ellipse((x, y, x + 32, y + 32), fill=c + (255,))
    d.rectangle((0, 44, 95, 51), fill=(255, 255, 255, 128))
    im.save(HERE / 'dots.png')


def spinner():
    frames = []
    for i in range(4):
        im = Image.new('P', (48, 48), 0)
        im.putpalette([20, 20, 30, 250, 250, 250, 240, 120, 40] + [0] * 759)
        d = ImageDraw.Draw(im)
        d.ellipse((4, 4, 43, 43), outline=1, width=3)
        d.pieslice((4, 4, 43, 43), -90 + 90 * i, 90 * i, fill=2)
        frames.append(im)
    frames[0].save(HERE / 'spinner.gif', save_all=True, append_images=frames[1:],
                   duration=2000, loop=0)


def broken():
    buf = io.BytesIO()
    Image.new('RGB', (64, 64), (200, 100, 50)).save(buf, 'PNG', compress_level=0)
    (HERE / 'zz-broken.png').write_bytes(buf.getvalue()[:400])


PICTURES = ('dots.png', 'landscape.jpg', 'spinner.gif', 'zz-broken.png')
MTIME = 1796126400  # 2026-12-01 12:00 UTC: the Info screen's date in the goldens


def touch():
    for name in PICTURES:
        os.utime(HERE / name, (MTIME, MTIME))


if __name__ == '__main__' and sys.argv[1:] == ['--touch']:
    touch()
elif __name__ == '__main__':
    landscape()
    dots()
    spinner()
    broken()
    touch()
