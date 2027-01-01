#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The picture decoders (services/mediad/src/picture, mediad/picture.h) through pictool, on
pictures Pillow makes here: every format against Pillow's own decoding within a tolerance (the
copy is RGB565; lossy formats and scaling differ a little more), the kinds of each format
(interlaced, palette, alpha, 16-bit PNG; JPEG's kinds: progressive, arithmetic, CMYK, sampling,
restart markers, Exif, MPF, a Siemens camera's layout, too large and its Exif preview; animated
GIF; lossy, lossless and alpha WebP), scaling, damaged and cut-short files of each (an error,
never a crash: pictool runs under ASan and UBSan), a short mutation fuzz, oversized pictures and
cancelling.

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
JPEGS = Path(__file__).resolve().parent / 'jpeg'  # make.py's

# enum pic_format
JPEG, PNG, GIF, WEBP, BMP, WBMP, TGA, PNM, ICO = range(1, 10)
F_ANIMATED, F_PROGRESSIVE, F_INTERLACED, F_ALPHA, F_LOSSLESS, F_UNSUPPORTED, F_PREVIEW = (
    1, 2, 4, 8, 16, 32, 64)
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
    """A scene without detail finer than a twentieth of the picture, for scaling: JPEG's reduced
    transform and Pillow's box filter differ on what is finer than the output's pixels."""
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


def segments(data):
    """A JPEG's segments before the scan: (marker, payload)."""
    i, out = 2, []
    while data[i + 1] != 0xDA:
        n = struct.unpack('>H', data[i + 2:i + 4])[0]
        out.append((data[i + 1], data[i + 4:i + 2 + n]))
        i += 2 + n
    return out


def siemens_jpeg(im, orientation=1):
    """im as a Siemens phone camera writes its photos (the S75/EL71 1.3 MP files): big-endian
    Exif, an APP7 "<SIEMENS THUMBNAIL>" block, 4:2:0 with component IDs 0, 1, 2, and only one
    Huffman table pair (DC 0, AC 0) that every component's scan uses. Pillow's standard tables
    and the scan are coded here, since no encoder writes that."""
    w, h = im.size
    ref = io.BytesIO()
    im.save(ref, 'JPEG', quality=85, subsampling=2)
    segs = segments(ref.getvalue())
    dqt = b''.join(p for m, p in segs if m == 0xDB)
    q, at = {}, 0
    while at < len(dqt):
        q[dqt[at]] = np.frombuffer(dqt[at + 1:at + 65], np.uint8).astype(np.float64)
        at += 65
    dht = b''.join(p for m, p in segs if m == 0xC4)
    tables, at = {}, 0
    while at < len(dht):
        bits = dht[at + 1:at + 17]
        vals = dht[at + 17:at + 17 + sum(bits)]
        code, codes, k = 0, {}, 0
        for length in range(1, 17):
            for _ in range(bits[length - 1]):
                codes[vals[k]] = (code, length)
                code, k = code + 1, k + 1
            code <<= 1
        tables[dht[at]] = (bits, vals, codes)
        at += 17 + sum(bits)
    dc, ac = tables[0x00], tables[0x10]

    zz = np.array(sorted(range(64), key=lambda i: (i // 8 + i % 8,
                                                   i // 8 if (i // 8 + i % 8) % 2 else i % 8)))
    c = np.array([[np.sqrt((1 if k == 0 else 2) / 8) * np.cos((2 * n + 1) * k * np.pi / 16)
                   for n in range(8)] for k in range(8)])

    def blocks(plane, table):
        ph, pw = plane.shape
        b = plane.reshape(ph // 8, 8, pw // 8, 8).transpose(0, 2, 1, 3) - 128.0
        b = np.einsum('ij,abjk,lk->abil', c, b, c).reshape(ph // 8, pw // 8, 64)[..., zz]
        return np.round(b / q[table]).astype(np.int32)

    a = np.asarray(im.convert('RGB')).astype(np.float64)
    r, g, b_ = a[..., 0], a[..., 1], a[..., 2]
    y = 0.299 * r + 0.587 * g + 0.114 * b_
    cb = 128 - 0.168736 * r - 0.331264 * g + 0.5 * b_
    cr = 128 + 0.5 * r - 0.418688 * g - 0.081312 * b_
    sub = lambda p: p.reshape(h // 2, 2, w // 2, 2).mean(axis=(1, 3))
    planes = blocks(y, 0), blocks(sub(cb), 1), blocks(sub(cr), 1)

    out, acc, nacc = bytearray(), 0, 0

    def put(code, length):
        nonlocal acc, nacc
        acc, nacc = acc << length | code, nacc + length
        while nacc >= 8:
            byte = acc >> (nacc - 8) & 0xFF
            out.append(byte)
            if byte == 0xFF:
                out.append(0)
            nacc -= 8
        acc &= (1 << nacc) - 1

    def value(v):
        n = int(abs(v)).bit_length()
        return n, (v if v >= 0 else v + (1 << n) - 1)

    def block(coef, comp, prev):
        n, bits = value(coef[0] - prev[comp])
        prev[comp] = coef[0]
        put(*dc[2][n])
        if n:
            put(bits, n)
        run = 0
        for v in coef[1:]:
            if not v:
                run += 1
                continue
            while run > 15:
                put(*ac[2][0xF0])
                run -= 16
            n, bits = value(v)
            put(*ac[2][run << 4 | n])
            put(bits, n)
            run = 0
        if run:
            put(*ac[2][0x00])

    prev = [0, 0, 0]
    for my in range(h // 16):
        for mx in range(w // 16):
            for dy, dx in ((0, 0), (0, 1), (1, 0), (1, 1)):
                block(planes[0][my * 2 + dy, mx * 2 + dx], 0, prev)
            block(planes[1][my, mx], 1, prev)
            block(planes[2][my, mx], 2, prev)
    if nacc:
        put((1 << (8 - nacc)) - 1, 8 - nacc)

    seg = lambda m, p: bytes((0xFF, m)) + struct.pack('>H', len(p) + 2) + p
    ifd = struct.pack('>H', 1) + struct.pack('>HHIHH', 0x0112, 3, 1, orientation, 0) + b'\0' * 4
    exif = b'Exif\0\0MM\0*' + struct.pack('>I', 8) + ifd
    thumb = b'<SIEMENS THUMBNAIL>\x01  \x08\x02' + bytes(range(256)) * 8
    sof = struct.pack('>BHHB', 8, h, w, 3) + bytes((0, 0x22, 0, 1, 0x11, 1, 2, 0x11, 1))
    huff = lambda cls, t: seg(0xC4, bytes((cls,)) + bytes(t[0]) + bytes(t[1]))
    return (b'\xFF\xD8' + seg(0xE1, exif) + seg(0xE7, thumb) +
            b''.join(seg(0xDB, bytes((i,)) + q[i].astype(np.uint8).tobytes()) for i in (0, 1)) +
            seg(0xC0, sof) + huff(0x00, dc) + huff(0x10, ac) +
            seg(0xDA, bytes((3, 0, 0, 1, 0, 2, 0, 0, 63, 0))) + bytes(out) + b'\xFF\xD9')


def exif(orientation=1, thumb=None, pad=0):
    """A big-endian Exif APP1 payload: IFD0 with the orientation (and pad bytes of description),
    IFD1 with a JPEG thumbnail."""
    n0 = 2 if pad else 1
    ifd0 = 8
    data = ifd0 + 2 + n0 * 12 + 4
    ifd1 = data + pad if thumb else 0
    out = b'MM\0*' + struct.pack('>I', ifd0) + struct.pack('>H', n0)
    out += struct.pack('>HHIHH', 0x0112, 3, 1, orientation, 0)
    if pad:
        out += struct.pack('>HHII', 0x010E, 2, pad, data)
    out += struct.pack('>I', ifd1) + b'x' * max(pad - 1, 0) + (b'\0' if pad else b'')
    if thumb:
        at = ifd1 + 2 + 3 * 12 + 4
        out += struct.pack('>H', 3) + struct.pack('>HHIHH', 0x0103, 3, 1, 6, 0)
        out += struct.pack('>HHII', 0x0201, 4, 1, at)
        out += struct.pack('>HHII', 0x0202, 4, 1, len(thumb))
        out += struct.pack('>I', 0) + thumb
    return b'Exif\0\0' + out


def box(a, tw, th):
    """Pillow's box downscale of an RGB array."""
    return np.asarray(Image.fromarray(a, 'RGB').resize((tw, th), Image.BOX))


def area(a, tw, th):
    """An exact reduction, a pixel shared between the targets it lies under (Pillow's box filter
    takes whole pixels)."""
    def along(m, n):  # differences of the running sum at the targets' edges
        total = np.concatenate([np.zeros((1,) + m.shape[1:]), np.cumsum(m, 0)])
        at = np.arange(n + 1) * m.shape[0] / n
        i = np.minimum(at.astype(int), m.shape[0] - 1)
        edge = total[i] + (at - i).reshape(-1, 1, 1) * m[i]
        return np.diff(edge, axis=0) * n / m.shape[0]
    out = along(along(a.astype(np.float64), th).transpose(1, 0, 2), tw).transpose(1, 0, 2)
    return np.clip(out + 0.5, 0, 255).astype(np.uint8)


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
        self.bytes_read = int(r.stderr.split()[-1])
        return r

    def probe(self, p, how='probe'):
        r = self.run_tool(how, p)
        if r.returncode:
            return int(r.stdout.split()[-1])
        f = r.stdout.split()
        w, h = map(int, f[8].split('x'))
        return dict(format=int(f[2]), flags=int(f[4]), frames=int(f[6]), w=w, h=h,
                    turns=int(f[10]))

    def decode(self, p, maxw=10000, maxh=10000, frames=1, bg='ffffff', flags=0, crop=None):
        out = self.path(p.name + '.ppm')
        extra = [flags, ','.join(map(str, crop))] if crop else [flags] if flags else []
        r = self.run_tool('decode', p, maxw, maxh, out, frames, bg, *extra)
        self.flags = self.peak = None
        if r.returncode:
            return int(r.stdout.split()[-1])
        f = r.stdout.split()
        self.flags, self.peak = int(f[f.index('flags') + 1]), int(f[f.index('peak') + 1])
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

    def test_bmx_strip(self):
        # Four distinct frames, odd width and padded scan lines.
        strip = Image.new('RGB', (13, 28))
        colors = ['red', 'green', 'blue', 'white']
        for i, color in enumerate(colors):
            strip.paste(color, (0, 7*i, 13, 7*(i+1)))
        p = self.path('strip.BMX')
        strip.save(p, format='BMP')
        info = self.probe(p)
        self.assertEqual((info['w'], info['h'], info['frames']), (13, 7, 4))
        for i in range(5):
            want = np.asarray(Image.new('RGB', (13, 7), colors[i % 4]))
            self.close_to(self.decode(p, frames=i+1), want, 0)
        self.assertEqual(self.decode(p, 6, 6).shape, (3, 6, 3))
        Image.new('RGB', (13, 27)).save(p, format='BMP')
        self.assertLess(self.probe(p), 0)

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
        for v, turns in ((1, 0), (3, 2), (6, 1), (8, 3)):
            with self.subTest(orientation=v):
                ex = Image.Exif()
                ex[0x0112] = v
                p = self.save(scene(32, 16), f'rotated{v}.jpg', exif=ex.tobytes())
                self.assertEqual(self.probe(p)['turns'], turns)
                q = self.path(f'rotated{v}-be.jpg')
                q.write_bytes(siemens_jpeg(smooth(64, 32), orientation=v))
                self.assertEqual(self.probe(q)['turns'], turns)

    def test_jpeg_kinds(self):
        """make.py's files (libjpeg-turbo's cjpeg): arithmetic coding, 4:4:0 and 4:1:1, a restart
        marker per MCU decode; 12-bit and lossless are refused as a kind not supported."""
        for name in ('arith.jpg', 'arith-progressive.jpg', 'sample440.jpg', 'sample411.jpg',
                     'restart.jpg'):
            with self.subTest(name):
                p = JPEGS / name
                self.assertEqual(self.probe(p)['flags'] & F_UNSUPPORTED, 0)
                self.close_to(self.decode(p), np.asarray(Image.open(p).convert('RGB')), 3.0,
                              what=name)
        for name in ('precision12.jpg', 'lossless.jpg'):
            with self.subTest(name):
                p = JPEGS / name
                self.assertTrue(self.probe(p)['flags'] & F_UNSUPPORTED)
                self.assertEqual(self.decode(p), -ENOTSUP)

    def test_jpeg_cmyk(self):
        """Adobe CMYK (stored inverted, as Photoshop writes it), converted."""
        p = self.save(smooth(96, 64).convert('CMYK'), 'cmyk.jpg', quality=95)
        a = np.asarray(Image.open(p)).astype(np.int32)
        want = (255 - a[..., :3]) * (255 - a[..., 3:]) // 255
        self.close_to(self.decode(p), want.astype(np.uint8), 2.0, what='CMYK')

    def test_jpeg_restart_pillow(self):
        p = self.save(scene(161, 97), 'restart-rows.jpg', quality=90, restart_marker_rows=1)
        self.assertIn(b'\xff\xdd', p.read_bytes())
        self.close_to(self.decode(p), np.asarray(Image.open(p).convert('RGB')), 3.0)

    def test_jpeg_exif_large(self):
        """A 64 KB Exif block with a thumbnail before the frame: the picture is decoded."""
        thumb = io.BytesIO()
        scene(160, 120, 5).save(thumb, 'JPEG', quality=70)
        app1 = exif(6, thumb.getvalue(), 60000)
        self.assertGreater(len(app1), 60000)
        p = self.save(smooth(800, 600), 'exif64k.jpg', quality=85, exif=app1)
        info = self.probe(p)
        self.assertEqual((info['w'], info['h'], info['turns']), (800, 600, 1))
        got = self.decode(p, 176, 176)
        self.assertEqual(self.flags & F_PREVIEW, 0)
        self.close_to(got, box(np.asarray(Image.open(p).convert('RGB')), 176, 132), 6.0)

    def test_jpeg_mpf(self):
        """MPF (a camera's .MPO, a phone's photo with a depth map): the first picture."""
        p = self.path('mpf.jpg')
        smooth(320, 240).save(p, 'MPO', save_all=True, append_images=[scene(320, 240, 9)],
                              quality=90)
        self.assertEqual(self.probe(p)['format'], JPEG)
        self.close_to(self.decode(p), np.asarray(Image.open(p).convert('RGB')), 3.0)

    def test_jpeg_large(self):
        """12 MP and 48 MP baseline photos into the screen: scaled 1/8 while decoding, little
        heap."""
        for w, h in ((4000, 3000), (8000, 6000)):
            with self.subTest(f'{w}x{h}'):
                p = self.save(smooth(w, h), f'large-{w}.jpg', quality=85)
                got = self.decode(p, 176, 176)
                self.assertEqual(got.shape, (132, 176, 3))
                want = box(np.asarray(Image.open(p).convert('RGB')), 176, 132)
                self.close_to(got, want, 6.0, what=f'{w} x {h}')
                self.assertLess(self.peak, 300 * 1024, f'peak {self.peak}')

    def test_jpeg_progressive_too_large(self):
        """A 12 MP progressive JPEG's coefficients (36 MB) are past PIC_JPEG_HEAP: its Exif
        thumbnail is shown (F_PREVIEW), and without one it is too large."""
        big = smooth(4000, 3000)
        thumb = io.BytesIO()
        big.resize((160, 120), Image.BOX).save(thumb, 'JPEG', quality=80)
        p = self.save(big, 'prog12.jpg', quality=80, progressive=True,
                      exif=exif(1, thumb.getvalue()))
        got = self.decode(p, 176, 176)
        self.assertTrue(self.flags & F_PREVIEW)
        self.assertEqual(got.shape, (120, 160, 3))
        self.close_to(got, np.asarray(Image.open(io.BytesIO(thumb.getvalue())).convert('RGB')),
                      3.0, what='preview')
        q = self.save(big, 'prog12-bare.jpg', quality=80, progressive=True)
        self.assertEqual(self.decode(q, 176, 176), -EFBIG)
        # 1.9 MP progressive fits: decoded itself.
        r = self.save(smooth(1600, 1200), 'prog2.jpg', quality=85, progressive=True,
                      exif=exif(1, thumb.getvalue()))
        got = self.decode(r, 176, 176)
        self.assertEqual(self.flags & F_PREVIEW, 0)
        self.close_to(got, box(np.asarray(Image.open(r).convert('RGB')), 176, 132), 6.0)

    def test_jpeg_damaged(self):
        """Cut short or damaged inside the scan: what decoded is shown, the rest grey."""
        p = self.save(smooth(320, 240), 'whole.jpg', quality=90)
        data = p.read_bytes()
        sos = data.index(b'\xff\xda')
        cut = self.path('cut-scan.jpg')
        cut.write_bytes(data[:sos + (len(data) - sos) // 2])
        got = self.decode(cut)
        self.assertEqual(got.shape, (240, 320, 3))
        want = np.asarray(Image.open(p).convert('RGB'))
        self.close_to(got[:64], want[:64], 3.0, what='rows before the cut')
        self.assertLess(np.abs(got[-8:] - 128).mean(), 8, 'grey after the cut')
        bad = bytearray(data)
        for i in range(sos + 2000, sos + 2400, 7):
            bad[i] ^= 0x5A
        q = self.path('damaged-scan.jpg')
        q.write_bytes(bytes(bad))
        got = self.decode(q)
        self.assertIsInstance(got, np.ndarray)
        self.close_to(got[:16], want[:16], 3.0, what='rows before the damage')

    def test_jpeg_siemens_camera(self):
        """A Siemens camera's photo: one Huffman table pair for all three components (TJpgDec,
        FW89's JPEG decoder before libjpeg-turbo, assumed a pair each for luma and chroma and
        called these photos damaged), component IDs 0-2, an APP7 thumbnail block."""
        im = smooth(1280, 1024)
        p = self.path('siemens.jpg')
        p.write_bytes(siemens_jpeg(im, orientation=6))
        info = self.probe(p)
        self.assertEqual((info['format'], info['w'], info['h'], info['turns']),
                         (JPEG, 1280, 1024, 1))
        want = np.asarray(Image.open(p).convert('RGB'))
        self.close_to(self.decode(p), want, 3.0, what='Siemens 1280 x 1024')
        self.close_to(self.decode(p, 176, 176), box(want, 176, 141), 6.0, what='Siemens 1/8')

    def test_jpeg_scaled(self):
        """A large baseline JPEG to a small box: libjpeg-turbo's 2/8 scale, then the box
        filter."""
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

    def test_gif_local_palettes(self):
        """Every frame with a palette of its own."""
        frames = [scene(48, 36, i).quantize(16 + 40 * i) for i in range(4)]
        p = self.path('local.gif')
        frames[0].save(p, save_all=True, append_images=frames[1:], duration=100, loop=0,
                       optimize=False)
        src = Image.open(p)
        for n in range(1, 5):
            with self.subTest(frame=n):
                src.seek(n - 1)
                self.close_to(self.decode(p, frames=n), np.asarray(src.convert('RGB')), 0.01, 1,
                              f'frame {n}')

    def test_gif_still(self):
        """PIC_OPEN_STILL: an animation's first frame as the plain open shows it, without the rest of
        the file; a preview is refused and a cancelled open ends without it too."""
        STILL, THUMB, PREVIEW = 4, 8, 1
        frames = [scene(200, 150, i).quantize(128) for i in range(30)]
        big = self.path('long.gif')
        frames[0].save(big, save_all=True, append_images=frames[1:], duration=50, loop=0)
        size = big.stat().st_size
        self.assertGreater(size, 300000)
        self.assertEqual(self.probe(big)['frames'], 30)
        self.assertGreater(self.bytes_read, size * 0.9)
        info = self.probe(big, 'probe-still')
        self.assertEqual((info['frames'], info['flags'] & F_ANIMATED, info['w'], info['h']),
                         (1, 0, 200, 150))
        self.assertLess(self.bytes_read, 20000)
        want = self.decode(big)
        for flags in (STILL, STILL | THUMB):
            np.testing.assert_array_equal(self.decode(big, flags=flags), want)
            self.assertLess(self.bytes_read, size // 4)
        self.assertEqual(self.decode(big, flags=PREVIEW), -ENOENT)
        self.assertLess(self.bytes_read, 20000)
        self.assertIn(f'error {-ECANCELED}', self.run_tool('cancel', big).stdout)
        self.assertLess(self.bytes_read, 40000)

        # A first frame that is transparent, and one smaller than the screen.
        clear = [Image.new('RGBA', (32, 32), (0, 0, 0, 0)) for _ in range(2)]
        for i, im in enumerate(clear):
            im.paste((255, 40 * i, 0, 255), (4 * i, 4, 4 * i + 12, 16))
        p = self.path('clear.gif')
        clear[0].save(p, save_all=True, append_images=clear[1:], duration=100, transparency=0)
        small = self.path('small-first.gif')
        data = bytearray(self.save(scene(40, 30).quantize(64), 'part.gif').read_bytes())
        data[6:10] = struct.pack('<HH', 50, 44)
        at = data.index(b'\x2c', 13 + 3 * (2 << (data[10] & 7)))
        data[at + 1:at + 5] = struct.pack('<HH', 7, 9)
        frame = bytes(data[at:-1])
        small.write_bytes(bytes(data[:-1]) + frame + b';')
        for p in (p, small):
            with self.subTest(p.name):
                self.assertTrue(self.probe(p)['flags'] & F_ANIMATED)
                np.testing.assert_array_equal(self.decode(p, flags=STILL), self.decode(p))
                # Scaled, an animation rounds to RGB565 before, a still after.
                d = np.abs(self.decode(p, 20, 20, flags=STILL) - self.decode(p, 20, 20))
                self.assertLessEqual(d.max(), 16)

    def test_gif_memory(self):
        """Memory follows the picture: a still streams (a few KB beside the copy, however
        large), an animation holds a 2-byte canvas whatever its frame count (D76)."""
        big = scene(2000, 2000).quantize(256)
        p = self.save(big, 'still-2000.gif', interlace=False)
        self.assertEqual(self.decode(p, 246, 246).shape, (246, 246, 3))
        self.assertLess(self.peak - 246 * 246 * 2, 64 * 1024)
        # Interlaced (Pillow's default): bands of 1 MB, read in passes, the same picture.
        q = self.save(big, 'still-2000-i.gif', interlace=True)
        want = self.decode(p, 246, 246)
        self.close_to(self.decode(q, 246, 246), want.astype(np.uint8), 0.01, 1, 'interlaced')
        self.assertLess(self.peak - 246 * 246 * 2, 1024 * 1024 + 64 * 1024)
        peaks = []
        for n in (3, 40):
            frames = [scene(240, 240, i).quantize(64) for i in range(n)]
            q = self.path(f'anim-{n}.gif')
            frames[0].save(q, save_all=True, append_images=frames[1:], duration=50, loop=0)
            self.assertEqual(self.decode(q, 240, 240, frames=2).shape, (240, 240, 3))
            peaks.append(self.peak)
        self.assertEqual(peaks[0], peaks[1])
        self.assertLess(peaks[0], 240 * 240 * 4 + 64 * 1024)

    def test_gif_frame_past_screen(self):
        """A frame reaching past the logical screen is clipped to it (stb_image refused it)."""
        base = scene(50, 40).quantize(64)
        p = self.save(base, 'past.gif')
        data = bytearray(p.read_bytes())
        data[6:10] = struct.pack('<HH', 40, 30)
        p.write_bytes(bytes(data))
        want = np.asarray(base.convert('RGB'))[:30, :40]
        self.close_to(self.decode(p), want, 0.01, 1, 'clipped')

    def test_crop(self):
        """pic_opts.crop: a part of the picture, at full size or fitted to the box, from every
        kind of decoder (the zoomed viewer's window)."""
        big = smooth(400, 300)
        cases = [(self.save(big, 'crop.png'), 0.01), (self.save(big, 'crop.bmp'), 0.01),
                 (self.save(big.quantize(256), 'crop.gif', interlace=False), 0.01),
                 (self.save(big, 'crop.jpg', quality=95), 3.0)]
        for p, tol in cases:
            src = np.asarray(Image.open(p).convert('RGB'))
            for crop, box_ in (((100, 50, 120, 90), 10000), ((17, 33, 200, 160), 100),
                               ((350, 250, 200, 200), 10000)):
                with self.subTest(p.name, crop=crop, box=box_):
                    x, y, w, h = crop
                    w, h = min(w, 400 - x), min(h, 300 - y)
                    got = self.decode(p, box_, box_, crop=crop)
                    part = np.ascontiguousarray(src[y:y + h, x:x + w])
                    want = part if got.shape[:2] == (h, w) else box(part, got.shape[1],
                                                                     got.shape[0])
                    self.assertLessEqual(max(got.shape[:2]), max(min(box_, w), min(box_, h)))
                    scaled = got.shape[:2] != (h, w)
                    self.close_to(got, want, max(tol, 2.0) if scaled else tol,
                                  what=f'{p.name} {crop}')
        self.assertEqual(self.decode(cases[0][0], crop=(400, 0, 10, 10)), -EINVAL)

    def test_open_preview(self):
        """PIC_OPEN_PREVIEW: a JPEG's Exif thumbnail only, at once; -ENOENT without one."""
        big = smooth(1280, 1024)
        thumb = io.BytesIO()
        big.resize((160, 128), Image.BOX).save(thumb, 'JPEG', quality=80)
        p = self.save(big, 'with-thumb.jpg', quality=85, exif=exif(1, thumb.getvalue()))
        got = self.decode(p, 246, 246, flags=1)
        self.assertEqual(got.shape, (128, 160, 3))
        self.assertTrue(self.flags & F_PREVIEW)
        self.assertEqual(self.decode(self.save(big, 'no-thumb.jpg'), 246, 246, flags=1), -ENOENT)
        self.assertEqual(self.decode(self.save(scene(20, 20), 'x.png'), 246, 246, flags=1),
                         -ENOENT)

    def test_open_thumb(self):
        """PIC_OPEN_THUMB: a JPEG's Exif thumbnail if it has one that decodes, else the picture, in
        a box for the picture turned upright."""
        THUMB = 8
        big = smooth(640, 480)
        thumb = io.BytesIO()
        big.resize((160, 120), Image.BOX).save(thumb, 'JPEG', quality=80)
        thumb = thumb.getvalue()
        for name, turned, inside, want in (
                ('up.jpg', 1, thumb, (100, 75)), ('side.jpg', 6, thumb, (133, 100)),
                ('bare.jpg', 1, None, (100, 75)), ('bare-side.jpg', 6, None, (133, 100)),
                ('bad.jpg', 6, thumb[:2] + bytes(len(thumb) - 2), (133, 100))):
            with self.subTest(name):
                p = self.save(big, name, quality=85, exif=exif(turned, inside))
                got = self.decode(p, 100, 140, flags=THUMB)
                self.assertEqual(got.shape, (want[1], want[0], 3))
                self.assertEqual(bool(self.flags & F_PREVIEW), inside is thumb)
                self.close_to(got, box(np.asarray(big), *want), 4.0, what=name)
        p = self.save(scene(60, 30), 'thumb.png')
        np.testing.assert_array_equal(self.decode(p, 30, 30, flags=THUMB), self.decode(p, 30, 30))

    def test_open_native(self):
        """PIC_OPEN_NATIVE: a JPEG's copy at the M/8 scale that covers the box, RGB565 straight
        from libjpeg-turbo; a crop too; CMYK and other formats keep the scaler."""
        big = smooth(1280, 1024)
        p = self.save(big, 'native.jpg', quality=90)
        got = self.decode(p, 246, 246, flags=2)
        self.assertEqual(got.shape, (256, 320, 3))
        self.close_to(got, box(np.asarray(Image.open(p).convert('RGB')), 320, 256), 3.0,
                      what='native 2/8')
        got = self.decode(p, 300, 300, flags=2, crop=(640, 512, 300, 300))
        self.assertEqual(got.shape, (300, 300, 3))
        src = np.asarray(Image.open(p).convert('RGB'))
        self.close_to(got, np.ascontiguousarray(src[512:812, 640:940]), 3.0, what='native crop')
        q = self.save(big, 'native.png')
        self.assertEqual(self.decode(q, 246, 246, flags=2).shape, (197, 246, 3))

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

    def test_bmp_top_down(self):
        im = scene(61, 40)  # rows padded to four bytes
        a = np.asarray(im)[..., ::-1]
        rows = b''.join(r.tobytes() + b'\0' for r in a)
        p = self.path('down.bmp')
        p.write_bytes(b'BM' + struct.pack('<IIIIiiHHIIiiII', 54 + len(rows), 0, 54, 40, 61, -40, 1,
                                          24, 0, len(rows), 0, 0, 0, 0) + rows)
        self.close_to(self.decode(p), np.asarray(im), 0.0, 0, 'top-down')

    def test_read_ahead(self):
        """Files of many reads, which a thread does ahead of the decoder."""
        im = scene(700, 500)
        for name, limit in (('a.png', 0), ('a.bmp', 0), ('a.ppm', 0), ('a.tga', 0), ('a.jpg', 40)):
            p = self.save(im, name, **({'quality': 98, 'subsampling': 0} if limit else {}))
            self.assertGreater(p.stat().st_size, 100_000, name)
            self.close_to(self.decode(p), np.asarray(im), 2.0 if limit else 0.0, limit, name)
            self.run_tool('decode-mem', p, 4096, 4096, self.path('mem.ppm'))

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
        # An interlaced PNG inside.
        png = png_adam7(self.path('ico-inside.png'), base).read_bytes()
        p = self.path('interlaced.ico')
        p.write_bytes(struct.pack('<HHHBBBBHHII', 0, 1, 1, 64, 64, 0, 0, 1, 32, len(png), 22) + png)
        self.assertTrue(self.probe(p)['flags'] & F_INTERLACED)
        for side in (64, 20):
            np.testing.assert_array_equal(self.decode(p, side, side),
                                          self.decode(self.path('ico-inside.png'), side, side))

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

    def test_fit_detail(self):
        """The scaler is a mean by area: lines a pixel wide come out even at every reduction."""
        y, x = np.mgrid[0:330, 0:250]
        a = np.full((330, 250, 3), 255, np.uint8)
        a[(x % 7 == 0) | (y % 5 == 0)] = (10, 40, 90)
        rgb = self.save(Image.fromarray(a, 'RGB'), 'lines.png')
        alpha = self.save(Image.fromarray(a, 'RGB').convert('RGBA'), 'lines-alpha.png')
        for box_ in (240, 200, 176, 150, 132, 97, 60, 11):
            for p in (rgb, alpha):
                with self.subTest(p.name, box=box_):
                    got = self.decode(p, box_, box_)
                    self.close_to(got, area(a, got.shape[1], got.shape[0]), 1.5, 9, 'lines')

    def test_oversized(self):
        # Headers that claim more than the limits, with no data behind them.
        chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', 0)
        big = self.path('big.png')
        big.write_bytes(b'\x89PNG\r\n\x1a\n' +
                        chunk(b'IHDR', struct.pack('>IIBBBBB', 20000, 20000, 8, 2, 0, 0, 0)) +
                        chunk(b'IDAT', zlib.compress(b'\0' * 100)) + chunk(b'IEND', b''))
        self.assertEqual(self.decode(big, 176, 176), -EFBIG)
        # A still GIF streams, interlaced too (in bands); an animation's canvas past 4 MP is
        # refused.
        def big_gif(flags, frames=1):
            image = b',' + struct.pack('<HHHHB', 0, 0, 4000, 4000, flags) + b'\x02\x02\x4c\x01\x00'
            return (b'GIF89a' + struct.pack('<HHBBB', 4000, 4000, 0x80, 0, 0) + bytes(6) +
                    image * frames + b';')
        for name, data in (('big.gif', big_gif(0)), ('big-interlaced.gif', big_gif(0x40))):
            with self.subTest(name):
                self.path(name).write_bytes(data)
                self.assertEqual(self.decode(self.path(name), 176, 176).shape, (176, 176, 3))
        self.path('big-anim.gif').write_bytes(big_gif(0, 2))
        self.assertEqual(self.decode(self.path('big-anim.gif'), 176, 176), -EFBIG)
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

    def siemens(self):
        p = self.path('cs.jpg')
        p.write_bytes(siemens_jpeg(scene(64, 48, 7)))
        return p

    def corpus(self):
        base = scene(64, 48, 7)
        out = [self.save(base, 'c.png'), png_adam7(self.path('ci.png'), base.convert('RGBA')),
               self.save(base, 'c.jpg', quality=80),
               self.save(base, 'cp.jpg', quality=80, progressive=True),
               JPEGS / 'arith.jpg', self.siemens(),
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
                    # Cut-short data is an error; a GIF may still show the frames it has, a JPEG
                    # cut inside its scan the rows it has.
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
