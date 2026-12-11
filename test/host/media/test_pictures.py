#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The picture decoders (services/mediad/src/picture, mediad/picture.h) through pictool, on
pictures Pillow makes here: every format against Pillow's own decoding within a tolerance (the
copy is RGB565; lossy formats and scaling differ a little more), the kinds of each format
(interlaced, palette, alpha, 16-bit PNG; progressive JPEG; animated GIF; lossy, lossless and
alpha WebP), scaling, damaged and cut-short files of each (an error, never a crash: pictool runs
under ASan and UBSan), a short mutation fuzz, oversized pictures and cancelling.

Environment: PICTOOL (the tool), FW89_MEDIA_WORK (a scratch directory).
"""
import io
import os
import struct
import subprocess
import unittest
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

PICTOOL = os.environ.get('PICTOOL', '')
WORK = Path(os.environ.get('FW89_MEDIA_WORK', '/tmp')) / 'pictures'

# enum pic_format
JPEG, PNG, GIF, WEBP, BMP, WBMP, TGA, PNM, ICO = range(1, 10)
F_ANIMATED, F_PROGRESSIVE, F_INTERLACED, F_ALPHA, F_LOSSLESS, F_UNSUPPORTED = (
    1, 2, 4, 8, 16, 32)
ENOENT, EINVAL, EFBIG, ENOTSUP, ECANCELED, EBADMSG = 2, 22, 27, 95, 125, 74


def scene(w, h, seed=1):
    """A picture with gradients, edges and some noise: RGB uint8."""
    rng = np.random.default_rng(seed)
    y, x = np.mgrid[0:h, 0:w]
    img = np.zeros((h, w, 3), np.float64)
    img[..., 0] = 255 * x / max(w - 1, 1)
    img[..., 1] = 255 * y / max(h - 1, 1)
    img[..., 2] = 128 + 100 * np.sin(x / 7.0) * np.cos(y / 5.0)
    img[(x // 16 + y // 16) % 2 == 0] *= 0.6
    img += rng.normal(0, 6, img.shape)
    return Image.fromarray(np.clip(img, 0, 255).astype(np.uint8), 'RGB')


def smooth(w, h):
    """A scene without detail finer than a twentieth of the picture, for scaling: the decoders'
    box filter and Pillow's differ on what is finer than the output's pixels."""
    return scene(max(w // 20, 2), max(h // 20, 2)).resize((w, h), Image.BICUBIC)


def png_adam7(path, im):
    """im (RGB or RGBA) as an interlaced (Adam7) PNG, which Pillow can't write."""
    a = np.asarray(im)
    ctype = {3: 2, 4: 6}[a.shape[2]]
    raw = b''
    for sx, sy, dx, dy in ((0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4),
                           (1, 0, 2, 2), (0, 1, 1, 2)):
        sub = a[sy::dy, sx::dx]
        if sub.size:
            raw += b''.join(b'\0' + row.tobytes() for row in sub)
    chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    Path(path).write_bytes(
        b'\x89PNG\r\n\x1a\n' +
        chunk(b'IHDR', struct.pack('>IIBBBBB', a.shape[1], a.shape[0], 8, ctype, 0, 0, 1)) +
        chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))
    return Path(path)


def rgb565(a):
    """What the decoders' RGB565 gives back for RGB uint8, expanded as pictool expands it."""
    a = a.astype(np.int32)
    r, g, b = a[..., 0] >> 3, a[..., 1] >> 2, a[..., 2] >> 3
    return np.stack([r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2], -1)


def over(im, bg=(255, 255, 255)):
    """Pillow's picture as RGB over bg."""
    im = im.convert('RGBA')
    a = np.asarray(im).astype(np.float64)
    al = a[..., 3:4] / 255
    return np.clip(a[..., :3] * al + np.array(bg) * (1 - al) + 0.5, 0, 255).astype(np.uint8)


def box(a, tw, th):
    """Pillow's box downscale of an RGB array."""
    return np.asarray(Image.fromarray(a, 'RGB').resize((tw, th), Image.BOX))


class Pictures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not PICTOOL:
            raise unittest.SkipTest('PICTOOL is not set')
        WORK.mkdir(parents=True, exist_ok=True)

    def path(self, name):
        return WORK / name

    def run_tool(self, *args):
        r = subprocess.run([PICTOOL, *map(str, args)], capture_output=True, text=True,
                           timeout=600)
        self.assertNotIn(r.returncode, (98, 99), f'sanitizer: {r.stderr}')
        self.assertIn(r.returncode, (0, 1), f'pictool {args}: {r.returncode} {r.stderr}')
        return r

    def probe(self, p):
        r = self.run_tool('probe', p)
        if r.returncode:
            return int(r.stdout.split()[-1])
        f = r.stdout.split()
        w, h = map(int, f[8].split('x'))
        return dict(format=int(f[2]), flags=int(f[4]), frames=int(f[6]), w=w, h=h,
                    turns=int(f[10]))

    def decode(self, p, maxw=10000, maxh=10000, frames=1, bg='ffffff'):
        out = self.path(p.name + '.ppm')
        r = self.run_tool('decode', p, maxw, maxh, out, frames, bg)
        if r.returncode:
            return int(r.stdout.split()[-1])
        return np.asarray(Image.open(out).convert('RGB')).astype(np.int32)

    def close_to(self, got, want, mean_max, max_max=None, what=''):
        self.assertIsInstance(got, np.ndarray, f'{what}: error {got}')
        self.assertEqual(got.shape, want.shape, what)
        d = np.abs(got - rgb565(want))
        self.assertLessEqual(d.mean(), mean_max, f'{what}: mean {d.mean():.2f}')
        if max_max is not None:
            self.assertLessEqual(d.max(), max_max, f'{what}: max {d.max()}')

    def save(self, im, name, **kw):
        p = self.path(name)
        im.save(p, **kw)
        return p

    # --- Formats against Pillow --------------------------------------------------------------

    def test_png_kinds(self):
        base = scene(97, 61)
        cases = {
            'rgb.png': (base, {}),
            'rgba.png': (base.convert('RGBA'), {}),
            'gray.png': (base.convert('L'), {}),
            'gray-alpha.png': (base.convert('LA'), {}),
            'palette.png': (base.quantize(200), {}),
            'interlaced.png': (base, {'interlace': True}),
            'interlaced-rgba.png': (base.convert('RGBA'), {'interlace': True}),
            'bits1.png': (base.convert('1'), {}),
            'bits2.png': (base.convert('L').quantize(4), {'bits': 2}),
            'bits4.png': (base.quantize(16), {'bits': 4}),
        }
        alpha = base.convert('RGBA')
        a = np.asarray(alpha).copy()
        a[..., 3] = np.linspace(0, 255, a.shape[1]).astype(np.uint8)[None, :]
        cases['alpha-ramp.png'] = (Image.fromarray(a, 'RGBA'), {})
        cases['alpha-ramp-interlaced.png'] = (Image.fromarray(a, 'RGBA'), {'interlace': True})
        pal = base.quantize(64)
        pal.info['transparency'] = bytes(range(0, 256, 4))
        cases['palette-trns.png'] = (pal, {'transparency': bytes(range(0, 256, 4))})
        for name, (im, kw) in cases.items():
            with self.subTest(name):
                p = (png_adam7(self.path(name), im) if kw.pop('interlace', False) else
                     self.save(im, name, **kw))
                info = self.probe(p)
                self.assertEqual(info['format'], PNG)
                self.assertEqual((info['w'], info['h']), (97, 61))
                self.assertEqual(bool(info['flags'] & F_INTERLACED), 'interlaced' in name)
                self.close_to(self.decode(p), over(Image.open(p)), 0.01, 1, name)

    def test_png_16bit(self):
        a = (np.asarray(scene(40, 30)).astype(np.uint16) * 257)
        for name, arr, mode in (('rgb16.png', a, 'RGB'), ('gray16.png', a[..., 0], 'I;16')):
            with self.subTest(name):
                p = self.path(name)
                if mode == 'RGB':
                    # Pillow can't write 16-bit RGB: a minimal writer.
                    raw = b''.join(b'\0' + arr[y].astype('>u2').tobytes() for y in range(30))
                    chunk = lambda t, d: (struct.pack('>I', len(d)) + t + d +
                                          struct.pack('>I', zlib.crc32(t + d)))
                    p.write_bytes(b'\x89PNG\r\n\x1a\n' +
                                  chunk(b'IHDR', struct.pack('>IIBBBBB', 40, 30, 16, 2, 0, 0, 0)) +
                                  chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))
                    want = (arr >> 8).astype(np.uint8)
                else:
                    Image.fromarray(arr, mode).save(p)
                    want = np.repeat((arr >> 8).astype(np.uint8)[..., None], 3, -1)
                self.close_to(self.decode(p), want, 0.01, 1, name)

    def test_jpeg(self):
        base = scene(161, 97)
        for name, kw in (('baseline.jpg', {}), ('progressive.jpg', {'progressive': True}),
                         ('444.jpg', {'subsampling': 0}), ('422.jpg', {'subsampling': 1}),
                         ('gray.jpg', {})):
            with self.subTest(name):
                im = base.convert('L') if name == 'gray.jpg' else base
                p = self.save(im, name, quality=90, **kw)
                info = self.probe(p)
                self.assertEqual(info['format'], JPEG)
                self.assertEqual(bool(info['flags'] & F_PROGRESSIVE), 'progressive' in name)
                self.close_to(self.decode(p), np.asarray(Image.open(p).convert('RGB')), 3.0,
                              what=name)

    def test_jpeg_progressive_large(self):
        """stb_image 2.31-2.34 refuse this valid file ("bad huffman code") without FW89's revert
        of their progressive early-out (third_party/stb/PROVENANCE)."""
        big = Image.new('RGB', (4000, 3000), (255, 255, 0))
        big.paste((0, 255, 255), (0, 1500, 4000, 3000))
        p = self.save(big.resize((1600, 1200)), 'progressive-large.jpg', quality=90,
                      progressive=True)
        got = self.decode(p, 176, 176)
        self.close_to(got, box(np.asarray(Image.open(p).convert('RGB')), 176, 132), 3.0,
                      what='progressive 1600 x 1200')

    def test_jpeg_exif_orientation(self):
        ex = Image.Exif()
        ex[0x0112] = 6
        p = self.save(scene(32, 16), 'rotated.jpg', exif=ex.tobytes())
        self.assertEqual(self.probe(p)['turns'], 1)

    def test_jpeg_scaled(self):
        """A large baseline JPEG to a small box: TJpgDec's 1/8 scaling, then the box filter."""
        p = self.save(smooth(1600, 1200), "photo.jpg", quality=85)
        got = self.decode(p, 176, 176)
        self.assertEqual(got.shape, (132, 176, 3))
        want = box(np.asarray(Image.open(p).convert('RGB')), 176, 132)
        self.close_to(got, want, 6.0, what='photo 1/8')

    def test_gif(self):
        base = scene(83, 57)
        p = self.save(base.quantize(255), 'still.gif')
        info = self.probe(p)
        self.assertEqual((info['format'], info['frames'], info['flags'] & F_ANIMATED), (GIF, 1, 0))
        self.close_to(self.decode(p), np.asarray(Image.open(p).convert('RGB')), 0.01, 1, 'still')
        p = self.save(base.quantize(255), 'interlaced.gif', interlace=True)
        self.close_to(self.decode(p), np.asarray(Image.open(p).convert('RGB')), 0.01, 1,
                      'interlaced')

    def test_gif_animated(self):
        frames = []
        for i in range(4):
            im = Image.new('RGB', (40, 30), (20 * i, 40, 200 - 30 * i))
            im.paste((255, 255, 0), (5 * i, 5, 5 * i + 10, 15))
            frames.append(im)
        p = self.path('anim.gif')
        frames[0].save(p, save_all=True, append_images=frames[1:], duration=[50, 100, 150, 200],
                       loop=0, disposal=[1, 2, 1, 2])
        info = self.probe(p)
        self.assertEqual(info['frames'], 4)
        self.assertTrue(info['flags'] & F_ANIMATED)
        src = Image.open(p)
        for n in range(1, 7):
            with self.subTest(frame=n):
                src.seek((n - 1) % 4)
                self.close_to(self.decode(p, frames=n), np.asarray(src.convert('RGB')), 0.01, 1,
                              f'frame {n}')
        r = self.run_tool('decode', p, 100, 100, self.path('anim.ppm'), 3)
        self.assertIn('delay 150', r.stdout)

    def test_gif_transparent_disposal(self):
        """Frames with transparency over earlier ones, background and previous disposal."""
        frames = []
        for i in range(3):
            im = Image.new('RGBA', (32, 32), (0, 0, 0, 0))
            im.paste((255, 40 * i, 0, 255), (4 * i, 4 * i, 4 * i + 12, 4 * i + 12))
            frames.append(im)
        p = self.path('trans.gif')
        frames[0].save(p, save_all=True, append_images=frames[1:], duration=100, loop=0,
                       disposal=[1, 3, 2], transparency=0)
        src = Image.open(p)
        for n in range(1, 4):
            with self.subTest(frame=n):
                src.seek(n - 1)
                self.close_to(self.decode(p, frames=n, bg='ffffff'), over(src), 0.01, 1,
                              f'frame {n}')

    def test_webp(self):
        base = scene(121, 75)
        alpha = base.convert('RGBA')
        a = np.asarray(alpha).copy()
        a[..., 3] = np.linspace(0, 255, a.shape[0]).astype(np.uint8)[:, None]
        alpha = Image.fromarray(a, 'RGBA')
        for name, im, kw, tol in (('lossy.webp', base, {'quality': 90}, 3.0),
                                  ('lossless.webp', base, {'lossless': True}, 0.01),
                                  ('lossy-alpha.webp', alpha, {'quality': 90}, 3.0),
                                  ('lossless-alpha.webp', alpha, {'lossless': True}, 0.01),
                                  ('palette.webp', base.quantize(16).convert('RGB'),
                                   {'lossless': True}, 0.01)):
            with self.subTest(name):
                p = self.save(im, name, **kw)
                info = self.probe(p)
                self.assertEqual(info['format'], WEBP)
                self.assertEqual(bool(info['flags'] & F_LOSSLESS), 'lossless' in name or
                                 'palette' in name)
                self.close_to(self.decode(p), over(Image.open(p)), tol, what=name)

    def test_webp_animated_refused(self):
        f = [scene(20, 20, i) for i in range(3)]
        p = self.path('anim.webp')
        f[0].save(p, save_all=True, append_images=f[1:], duration=100)
        info = self.probe(p)
        self.assertTrue(info['flags'] & F_ANIMATED)
        self.assertEqual(self.decode(p), -ENOTSUP)

    def test_bmp_tga_pnm(self):
        base = scene(77, 41)
        cases = [('rgb.bmp', base, {}), ('palette.bmp', base.quantize(200), {}),
                 ('1bit.bmp', base.convert('1'), {}), ('rgba.bmp', base.convert('RGBA'), {}),
                 ('rgb.tga', base, {}), ('rgba.tga', base.convert('RGBA'), {}),
                 ('rle.tga', base, {'compression': 'tga_rle'}),
                 ('rgb.ppm', base, {}), ('gray.pgm', base.convert('L'), {})]
        formats = {'bmp': BMP, 'tga': TGA, 'ppm': PNM, 'pgm': PNM}
        for name, im, kw in cases:
            with self.subTest(name):
                p = self.save(im, name, **kw)
                self.assertEqual(self.probe(p)['format'], formats[name.split('.')[1]])
                self.close_to(self.decode(p), over(Image.open(p)), 0.01, 1, name)

    def test_tga_needs_name_or_footer(self):
        p = self.save(scene(16, 16), 'x.tga')
        q = self.path('x-tga.bin')
        data = p.read_bytes()
        self.assertEqual(data[-18:], b'TRUEVISION-XFILE.\0')
        q.write_bytes(data[:-26])
        self.assertEqual(self.probe(q), -EINVAL)
        q.write_bytes(data)
        self.assertEqual(self.probe(q)['format'], TGA)

    def test_wbmp(self):
        im = scene(45, 23).convert('1')
        a = np.asarray(im)
        rows = b''.join(np.packbits(a[y]).tobytes() for y in range(23))
        p = self.path('x.wbmp')
        p.write_bytes(bytes([0, 0, 45, 23]) + rows)
        self.assertEqual(self.probe(p)['format'], WBMP)
        self.close_to(self.decode(p), np.asarray(im.convert('RGB')), 0.0, 0, 'wbmp')
        # Two zero bytes alone are not a WBMP.
        q = self.path('zeros.bin')
        q.write_bytes(bytes(100))
        self.assertEqual(self.probe(q), -EINVAL)

    def test_ico(self):
        base = scene(64, 64).convert('RGBA')
        for name, kw in (('png.ico', {'sizes': [(16, 16), (64, 64)]}),
                         ('bmp.ico', {'sizes': [(16, 16), (48, 48)], 'bitmap_format': 'bmp'})):
            with self.subTest(name):
                p = self.save(base, name, **kw)
                info = self.probe(p)
                self.assertEqual(info['format'], ICO)
                src = Image.open(p)
                src.size = max(src.info['sizes'])
                src.load()
                self.assertEqual((info['w'], info['h']), src.size)
                self.close_to(self.decode(p), over(src), 0.01, 1, name)

    def test_memory(self):
        """pic_open_mem (a picture inside a jar) decodes as pic_open does, scaled or not, and
        an animation's later frames too."""
        base = scene(64, 48).convert('RGBA')
        files = [self.save(base, 'mem.png'), self.save(base.convert('RGB'), 'mem.jpg', quality=90),
                 self.save(base, 'mem.ico', sizes=[(16, 16), (48, 48)])]
        frames = [Image.new('RGB', (40, 30), (40 * i, 80, 200 - 40 * i)) for i in range(3)]
        anim = self.path('mem.gif')
        frames[0].save(anim, save_all=True, append_images=frames[1:], duration=100, loop=0)
        for p, n in [(f, 1) for f in files] + [(anim, 3)]:
            for box in (10000, 20):
                with self.subTest(p.name, box=box):
                    self.run_tool('decode', p, box, box, self.path('file.ppm'), n)
                    r = self.run_tool('decode-mem', p, box, box, self.path('mem.ppm'), n)
                    self.assertEqual(r.returncode, 0, r.stdout)
                    self.assertEqual(self.path('mem.ppm').read_bytes(),
                                     self.path('file.ppm').read_bytes())
        self.path('cut.png').write_bytes(files[0].read_bytes()[:100])
        self.assertEqual(int(self.run_tool('decode-mem', self.path('cut.png'), 50, 50,
                                           self.path('cut.ppm')).stdout.split()[-1]), -EBADMSG)

    # --- Scaling, limits, errors --------------------------------------------------------------

    def test_fit(self):
        p = self.save(smooth(400, 100), "wide.png")
        got = self.decode(p, 132, 176)
        self.assertEqual(got.shape, (33, 132, 3))
        self.close_to(got, box(np.asarray(Image.open(p).convert('RGB')), 132, 33), 2.0,
                      what='fit')
        small = self.save(scene(20, 10), 'small.png')
        self.assertEqual(self.decode(small, 132, 176).shape, (10, 20, 3))

    def test_oversized(self):
        # Headers that claim more than the limits, with no data behind them.
        chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', 0)
        big = self.path('big.png')
        big.write_bytes(b'\x89PNG\r\n\x1a\n' +
                        chunk(b'IHDR', struct.pack('>IIBBBBB', 20000, 20000, 8, 2, 0, 0, 0)) +
                        chunk(b'IDAT', zlib.compress(b'\0' * 100)) + chunk(b'IEND', b''))
        self.assertEqual(self.decode(big, 176, 176), -EFBIG)
        gif = self.path('big.gif')
        gif.write_bytes(b'GIF89a' + struct.pack('<HHBBB', 4000, 4000, 0x80, 0, 0) +
                        bytes(6) + b',' + struct.pack('<HHHHB', 0, 0, 4000, 4000, 0) +
                        b'\x02\x02\x4c\x01\x00;')
        self.assertEqual(self.decode(gif, 176, 176), -EFBIG)
        # A real PNG of 4096 x 4096 (16.7 MP) streams row by row into a small copy.
        p = self.path('huge.png')
        Image.new('RGB', (4096, 4096), (10, 200, 30)).save(p)
        got = self.decode(p, 176, 176)
        self.assertEqual(got.shape, (176, 176, 3))
        self.close_to(got, np.full((176, 176, 3), (10, 200, 30), np.uint8), 0.01, 1, 'huge')
        # Interlaced, it would be decoded whole: refused.
        q = self.path('huge-interlaced.png')
        png_adam7(q, Image.new('RGB', (4096, 4096), (10, 200, 30)))
        self.assertEqual(self.decode(q, 176, 176), -EFBIG)

    def test_errors(self):
        self.assertEqual(self.decode(self.path('missing.png')), -ENOENT)
        t = self.path('text.txt')
        t.write_text('hello, this is not a picture\n' * 10)
        self.assertEqual(self.probe(t), -EINVAL)
        self.assertEqual(self.decode(t), -EINVAL)

    def corpus(self):
        base = scene(64, 48, 7)
        out = [self.save(base, 'c.png'), png_adam7(self.path('ci.png'), base.convert('RGBA')),
               self.save(base, 'c.jpg', quality=80),
               self.save(base, 'cp.jpg', quality=80, progressive=True),
               self.save(base.quantize(64), 'c.gif'), self.save(base, 'c.webp', quality=80),
               self.save(base, 'cl.webp', lossless=True), self.save(base, 'c.bmp'),
               self.save(base, 'c.tga', compression='tga_rle'), self.save(base, 'c.ppm'),
               self.save(base.convert('RGBA'), 'c.ico', sizes=[(32, 32)]),
               self.save(base.convert('RGBA'), 'cb.ico', sizes=[(32, 32)], bitmap_format='bmp')]
        frames = [base.quantize(32), scene(64, 48, 8).quantize(32)]
        p = self.path('ca.gif')
        frames[0].save(p, save_all=True, append_images=frames[1:], duration=100, loop=0)
        out.append(p)
        return out

    def test_truncated(self):
        for p in self.corpus():
            data = p.read_bytes()
            for cut in (len(data) // 4, len(data) // 2, len(data) - 1):
                with self.subTest(file=p.name, cut=cut):
                    q = self.path('cut-' + p.name)
                    q.write_bytes(data[:cut])
                    got = self.decode(q, 176, 176)
                    # Cut-short data is an error; a GIF may still show the frames it has.
                    if not isinstance(got, np.ndarray):
                        self.assertIn(got, (-EBADMSG, -EINVAL, -ENOTSUP))

    def test_fuzz(self):
        n = int(os.environ.get('FW89_PICTURE_FUZZ', '300'))
        for i, p in enumerate(self.corpus()):
            with self.subTest(file=p.name):
                seed = int(os.environ.get('FW89_PICTURE_FUZZ_SEED', '1000'))
                r = self.run_tool('fuzz', p, n, seed + i, self.path('fuzz-' + p.name))
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_cancel(self):
        p = self.save(scene(300, 200), 'cancel.png')
        r = self.run_tool('cancel', p)
        self.assertIn(f'error {-ECANCELED}', r.stdout)


if __name__ == '__main__':
    unittest.main()
