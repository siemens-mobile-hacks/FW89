# SPDX-License-Identifier: MIT
"""Host-only checks for the shared bare diagnostic's disposable flash overlay."""

import hashlib
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))
from tools.sgold import full, package


def seal(image):
    image[0x64:0x84] = bytes(32)
    image[0x64:0x84] = hashlib.sha256(image).digest()
    return bytes(image)


def diagnostic(size=0x104):
    image = bytearray(size)
    struct.pack_into('<II', image, 0, 0xE51FF004, 0xA0080100)
    struct.pack_into('<I4s4sB', image, 0x38, 0xA0080000, b'CJKT', b'FW89', 1)
    struct.pack_into('<8sI', image, 0x54, b'132x176', size)
    return seal(image)


def synthetic_s66():
    data = bytearray(32 << 20)
    struct.pack_into('<H2s', data, 0x200, 0x0200, b'LS')
    data[0x210:0x213] = b'S66'
    data[0x870:0x874] = b'BC65'
    struct.pack_into('<I', data, 0x80038, 0xA0080000)
    for at in (0xFE0000, 0x220000, 0x240000):
        label = b'EELITE' if at == 0xFE0000 else b'EEFULL'
        struct.pack_into('<8sII', data, at, label, 0, 0xFFFFFFF0)
    return data


class Diagnostic(unittest.TestCase):
    def test_header(self):
        package.check_image(diagnostic(0x20000), 's66', b'')
        for invalid in (b'', diagnostic(0x20001), diagnostic()[:-1], diagnostic()[:-1] + b'x'):
            with self.assertRaises(ValueError):
                package.check_image(invalid, 's66', b'')
        # A correctly recomputed digest cannot rescue a wrong entry form, model or length.
        for at in (0, 4, 0x38, 0x3C, 0x40, 0x44, 0x52, 0x54, 0x5C):
            with self.subTest(at=at), self.assertRaises(ValueError):
                image = bytearray(diagnostic())
                image[at] ^= 1
                package.check_image(seal(image), 's66', b'')

    def test_stock(self):
        base = synthetic_s66()
        package.check_base('s66', base)
        for board in ('s65', 's68', 'el71'):
            with self.assertRaises(ValueError):
                package.check_base(board, base)
        for at in (0x200, 0x210, 0x870, 0x80038, 0xFE0000, 0x220000, 0x24000C):
            base[at] ^= 1
            with self.subTest(at=at), self.assertRaises(ValueError):
                package.check_base('s66', base)
            base[at] ^= 1

    def test_m65_control(self):
        base = synthetic_s66()
        base[0x210:0x213] = b'M65'
        for at, addr in ((0x83A6C4, 0xA0000000), (0x83A6BC, 0xA0FE0000),
                         (0x83A344, 0xA0220000), (0x83A34C, 0xA0240000)):
            struct.pack_into('<II', base, at, addr, 0x20000)
        image = bytearray(diagnostic())
        image[0x54:0x5C] = b'r65diag\0'
        image = seal(image)
        base[0x8003C:0x80040] = b'CJKT'
        package.check_base('m65', base)
        package.check_image(image, 'm65', base)
        base[0x8003C:0x80040] = b'\xff' * 4
        with self.assertRaisesRegex(ValueError, 'CJKT'):
            package.check_image(image, 'm65', base)

    def test_optional_stock_dumps(self):
        checked = 0
        for board in package.BOARDS:
            path = os.environ.get('FW89_FULLFLASH_' + board.upper().removesuffix('RU'))
            if path:
                with self.subTest(board=board):
                    package.check_base(board, Path(path).read_bytes())
                    checked += 1
        if not checked:
            self.skipTest('no FW89_FULLFLASH_* references configured')

    def test_copy(self):
        root = ROOT / 'build/host-tests'
        root.mkdir(parents=True, exist_ok=True)
        base = synthetic_s66()
        image = diagnostic()
        with tempfile.TemporaryDirectory(dir=root) as folder:
            out = Path(folder) / 'out.bin'
            package.package('s66', base, image, out)
            self.assertEqual(out.stat().st_mode & 0o077, 0)
            with self.assertRaises(FileExistsError):
                package.package('s66', base, image, out)
            alias = out.with_suffix('.link')
            alias.symlink_to(out)
            with self.assertRaises(FileExistsError):
                package.package('s66', base, image, alias)
            package.package('s66', base, image, out, verify=True)
            with out.open('r+b') as f:
                for at in (0x7FFFF, 0x80000, 0x80000 + len(image), 0x220000):
                    f.seek(at)
                    old = f.read(1)
                    f.seek(at)
                    f.write(bytes([old[0] ^ 1]))
                    f.flush()
                    with self.subTest(at=at), self.assertRaises(ValueError):
                        package.package('s66', base, image, out, verify=True)
                    f.seek(at)
                    f.write(old)
            package.package('s66', base, image, out, verify=True)


def full_image(end=0x840010):
    image = bytearray(b'\xff' * (end - 0x80000))
    image[:0x104] = diagnostic()
    struct.pack_into('<H8sII', image, 0x52, 333, b's66full', len(image), 0)
    image[0x7C0000:] = b'x' * (end - 0x840000)
    return seal(image)


class Full(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.base = synthetic_s66()
        cls.base[0x8003C:0x80040] = b'CJKT'
        for at, addr in ((0x83A7D8, 0xA0000000), (0x83A7D0, 0xA0FE0000),
                         (0x83A458, 0xA0220000), (0x83A460, 0xA0240000)):
            struct.pack_into('<II', cls.base, at, addr, 0x20000)
        cls.image = full_image()

    def test_layout(self):
        full.validate('s66', self.base, full_image(0xFE0000))
        for data in (diagnostic(), full_image(0x840000), full_image(0xFE0001), self.image[:-1],
                     self.image[:-1] + b'y'):
            with self.assertRaises(ValueError):
                full.validate('s66', self.base, data)
        for offset in (0, 4, 0x38, 0x3C, 0x40, 0x44, 0x52, 0x54, 0x5C, 0x60, 0x20000, 0x7BFFFF):
            image = bytearray(self.image)
            image[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                full.validate('s66', self.base, seal(image))
        for offset in (0x8003C, 0x83A7D8, 0x83A7D4, 0x83A458, 0x83A464):
            base = bytearray(self.base)
            base[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                full.validate('s66', base, self.image)

    def test_restore(self):
        root = ROOT / 'build/host-tests'
        root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=root) as folder:
            out = Path(folder) / 'out.bin'
            restored = Path(folder) / 'stock.bin'
            args = ('s66', self.base, self.image, out)
            full.package(*args)
            full.package(*args, verify=True)
            data = out.read_bytes()
            self.assertEqual(data[:0x80000], self.base[:0x80000])
            self.assertEqual(data[0x80000:0xA0000], self.image[:0x20000])
            self.assertEqual(data[0xA0000:0x840000], self.base[0xA0000:0x840000])
            self.assertEqual(data[0x840000:0x840010], b'x' * 16)
            self.assertEqual(data[0x840010:], self.base[0x840010:])
            with self.assertRaises(FileExistsError):
                full.package(*args)
            with self.assertRaises(FileExistsError):
                full.package(*args, restore=out)
            full.package(*args, restore=restored)
            self.assertEqual(restored.read_bytes(), self.base)
            restored.unlink()
            for at in (0x80000, 0x220000, 0x83A7D8, 0x840000, 0x840010, 0xFE0000):
                with out.open('r+b') as f:
                    f.seek(at)
                    f.write(bytes([data[at] ^ 1]))
                with self.subTest(at=at), self.assertRaises(ValueError):
                    full.package(*args, restore=restored)
                self.assertFalse(restored.exists())
                with out.open('r+b') as f:
                    f.seek(at)
                    f.write(data[at:at + 1])
