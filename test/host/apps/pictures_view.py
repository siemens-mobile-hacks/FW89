#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""What the Pictures viewer shows (pictures_view, the app with the phone's decoders) against an exact
reduction: every pixel of the screen the mean of the picture under it, by area. The test card has
lines a pixel wide and small text, which a wrong or a second scaling breaks first.

Environment: PICTURES_VIEW (the tool), FW89_APPS_WORK (a scratch directory). As a program with
--measure it prints the errors.
"""
import os
import subprocess
import sys
import unittest
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

TOOL = os.environ.get('PICTURES_VIEW', '')
WORK = Path(os.environ.get('FW89_APPS_WORK', '/tmp')) / 'pictures-view'
SCREENS = (132, 176), (240, 320)
SIZES = (480, 640), (640, 480), (176, 220), (1200, 1600)
# Mean errors of 255. RGB565 without rounding alone is up to 3. JPEG's reduced transform (M/8) isn't
# an area mean: the best it comes to is 11 on this card. Two reductions in a row, or whole pixels
# only, gave 16 to 29.
LIMIT = {'png': 3.5, 'jpg': 12.8}


def card(w, h):
    im = Image.new('RGB', (w, h), 'white')
    d = ImageDraw.Draw(im)
    for i in range(0, min(w, h) // 2, 9):
        d.rectangle((i, i, w - 1 - i, h - 1 - i), outline=(0, 0, 0) if i % 2 else (200, 30, 30))
    for x in range(0, w, 7):
        d.line((x, h // 3, x, h // 2), fill=(20, 60, 160))
    d.line((0, 0, w, h), fill=(0, 120, 0))
    d.rectangle((w // 8, h * 5 // 8, w * 7 // 8, h * 7 // 8), fill='white')
    font = ImageFont.load_default(max(11, h // 32))
    for i in range(3):
        d.text((w // 8 + 3, h * 5 // 8 + i * h // 14), 'Thin lines 0123456789', font=font, fill='black')
    return im


def weights(n, to):
    """to x n: each target's share of the sources, by length."""
    m = np.zeros((to, n))
    for i in range(to):
        a, b = i * n / to, (i + 1) * n / to
        for k in range(int(a), min(n, int(np.ceil(b)))):
            m[i, k] = max(0, min(b, k + 1) - max(a, k))
    return m / m.sum(axis=1, keepdims=True)


def fit(w, h, vw, vh):
    if w <= vw and h <= vh:
        return w, h
    if w * vh > h * vw:
        return vw, max(1, (h * vw + w // 2) // w)
    return max(1, (w * vh + h // 2) // h), vh


def reference(im, vw, vh):
    a = np.asarray(im.convert('RGB')).astype(np.float64)
    tw, th = fit(im.width, im.height, vw, vh)
    out = np.zeros((vh, vw, 3))
    x, y = (vw - tw) // 2, (vh - th) // 2
    small = np.einsum('yj,jkc,xk->yxc', weights(im.height, th), a, weights(im.width, tw),
                      optimize=True)
    out[y:y + th, x:x + tw] = small
    return out, (slice(y, y + th), slice(x, x + tw))


def expand(px):
    px = px.astype(np.int32)
    r, g, b = px >> 11, px >> 5 & 63, px & 31
    return np.stack([r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2], -1)


def run(screen, steps, path):
    out = WORK / f'{path.stem}-{path.suffix[1:]}-{screen[0]}'
    r = subprocess.run([TOOL, *map(str, screen), steps, str(out), str(path)], capture_output=True,
                       text=True, timeout=120)
    assert r.returncode == 0, f'{path.name} {steps}: {r.returncode} {r.stderr}'
    shots = []
    for i, line in enumerate(r.stdout.splitlines()):
        f = line.split()
        vw, vh = int(f[1]), int(f[2])
        px = np.fromfile(f'{out}-{i + 1}.raw', '<u2').reshape(vh, vw)
        shots.append({'px': expand(px), 'copy': (int(f[4]), int(f[5])), 'decodes': int(f[7]),
                      'kept': tuple(map(int, f[9].split('/')))})
    return shots


def error(shot, im):
    """The mean difference on the picture's own part of the view."""
    vh, vw = shot['px'].shape[:2]
    want, at = reference(im, vw, vh)
    return np.abs(shot['px'][at] - want[at]).mean()


def cards():
    WORK.mkdir(parents=True, exist_ok=True)
    for w, h in SIZES:
        for ext, kw in (('png', {}), ('jpg', {'quality': 95, 'subsampling': 0})):
            d = WORK / f'{w}x{h}-{ext}'
            d.mkdir(exist_ok=True)
            p = d / f'card.{ext}'
            card(w, h).save(p, **kw)
            yield p


def measure():
    for p in cards():
        im = Image.open(p).convert('RGB')
        for screen in SCREENS:
            for what, steps, turns in (('bars', '.s', 0), ('to full', '.f.s', 0), ('in full', 'f.s', 0),
                                       ('and back', '.f.f.s', 0), ('turned', '.r.s', 1),
                                       ('turned full', '.fr.s', 1)):
                shot = run(screen, steps, p)[0]
                e = error(shot, im.rotate(-90 * turns, expand=True))
                print(f'{p.parent.name:14} {screen[0]:3} {what:12} copy {shot["copy"]} error {e:.2f}')


class View(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not TOOL:
            raise unittest.SkipTest('PICTURES_VIEW is not set')
        cls.cards = list(cards())

    def shows(self, shot, im, limit, what):
        self.assertLessEqual(error(shot, im), limit, what)

    def test_every_view(self):
        """Between the bars, full screen (from there, opened in it, and left again) and turned."""
        for p in self.cards:
            im, limit = Image.open(p).convert('RGB'), LIMIT[p.suffix[1:]]
            turned = im.rotate(-90, expand=True)
            for screen in SCREENS:
                with self.subTest(p.parent.name, screen=screen):
                    bars, full, back = run(screen, '.s.f.s.f.s', p)
                    self.assertGreater(full['px'].shape[0], bars['px'].shape[0])
                    self.shows(bars, im, limit, 'between the bars')
                    self.shows(full, im, limit, 'full screen')
                    self.assertTrue((back['px'] == bars['px']).all())
                    self.assertEqual(back['decodes'], full['decodes'])  # the first copy was kept
                    self.assertTrue((run(screen, 'f.s', p)[0]['px'] == full['px']).all())
                    quarter, both = run(screen, '.r.s.f.s', p)
                    self.shows(quarter, turned, limit, 'turned')
                    self.shows(both, turned, limit, 'turned, full screen')

    def test_meanwhile(self):
        """Until the copy for the new view is there, the one from before, scaled: no black."""
        for p in self.cards:
            im = Image.open(p).convert('RGB')
            for screen in SCREENS:
                with self.subTest(p.parent.name, screen=screen):
                    first, then = run(screen, '.fs.s', p)
                    self.shows(first, im, 24, 'at once')
                    self.shows(then, im, LIMIT[p.suffix[1:]], 'decoded')

    def folder(self, name, n):
        d = WORK / name
        d.mkdir(exist_ok=True)
        ims = [card(480 + 3 * i, 640) for i in range(n)]
        for i, im in enumerate(ims):
            im.save(d / f'{i}.png')
        return d, ims

    def test_neighbours(self):
        """Pictures stepped to in full screen, decoded ahead for it, also just after the switch."""
        d, ims = self.folder('neighbours', 3)
        before, full = run((240, 320), 'f.sns', d / '0.png')
        self.assertEqual(full['decodes'], before['decodes'])
        self.shows(full, ims[1], 3.5, 'the next')
        # Ahead for the bars, then for full screen; back between the bars nothing is decoded.
        a, b, c = run((240, 320), '.f.ns.f.s.ps', d / '0.png')
        self.assertEqual(a['decodes'], 6)
        for shot, im in ((a, ims[1]), (b, ims[1]), (c, ims[0])):
            self.shows(shot, im, 3.5, 'stepped')

    def test_kept(self):
        """Four pictures that fill the screen are kept, within the 640 KB."""
        d, ims = self.folder('kept', 7)
        shots = run((240, 320), 'f' + '.n' * 6 + '.s' + '.p.s' * 3, d / '0.png')
        self.assertGreaterEqual(shots[0]['kept'][0], 4)
        for s, im in zip(shots, ims[6::-1]):
            self.assertLessEqual(s['kept'][1], 640 * 1024)
            self.shows(s, im, 3.5, 'kept')

    def test_formats(self):
        im = card(480, 640)
        d = WORK / 'formats'
        d.mkdir(exist_ok=True)
        pal = im.quantize(64, dither=Image.Dither.NONE)
        upright = Image.Exif()
        upright[0x0112] = 6
        for name, pic, kw in (('a.gif', pal, {}), ('b.bmp', im, {}), ('c.webp', im, {'lossless': True}),
                              ('d.png', pal, {}), ('e.tga', im, {'compression': 'tga_rle'}),
                              ('f.ppm', im, {}), ('g.jpg', im.rotate(90, expand=True),
                               {'quality': 95, 'subsampling': 0, 'exif': upright.tobytes()})):
            sub = d / name.replace('.', '-')
            sub.mkdir(exist_ok=True)
            pic.save(sub / name, **kw)
            for screen in SCREENS:
                with self.subTest(name, screen=screen):
                    shown = im if name == 'g.jpg' else pal.convert('RGB') if pic is pal else im
                    for shot in run(screen, '.s.f.s', sub / name):
                        self.shows(shot, shown, LIMIT.get(name[2:], 3.5), name)

    def test_animation(self):
        """An animation's frames are decoded in its own size and drawn at the view's."""
        d = WORK / 'animation'
        d.mkdir(exist_ok=True)
        im = card(360, 480).quantize(64, dither=Image.Dither.NONE)
        im.save(d / 'a.gif', save_all=True, append_images=[im.rotate(180)], duration=60000)
        for screen in SCREENS:
            for shot in run(screen, 'Fs', d / 'a.gif'):
                self.shows(shot, im.convert('RGB'), 5, 'animation')

    def test_hard_pixels(self):
        """Beyond 1:1 every pixel of the picture is a square of the screen's."""
        p = next(c for c in self.cards if c.parent.name == '176x220-png')
        px = np.asarray(Image.open(p).convert('RGB')).astype(np.int32)
        px = expand(px[..., 0] >> 3 << 11 | px[..., 1] >> 2 << 5 | px[..., 2] >> 3)
        want = px.repeat(2, 0).repeat(2, 1)
        shot = run((240, 320), '.z.s', p)[0]['px']
        y, x = (440 - shot.shape[0]) // 2, (352 - shot.shape[1]) // 2
        self.assertTrue((shot == want[y:y + shot.shape[0], x:x + shot.shape[1]]).all())


if __name__ == '__main__':
    if '--measure' in sys.argv:
        measure()
    else:
        unittest.main()
