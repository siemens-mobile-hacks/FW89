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
from tools.sgold import package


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
        package.check_image(diagnostic(0x20000))
        for invalid in (b'', diagnostic(0x20001), diagnostic()[:-1], diagnostic()[:-1] + b'x'):
            with self.assertRaises(ValueError):
                package.check_image(invalid)
        # A correctly recomputed digest cannot rescue a wrong entry form, model or length.
        for at in (0, 4, 0x38, 0x3C, 0x40, 0x44, 0x52, 0x54, 0x5C):
            with self.subTest(at=at), self.assertRaises(ValueError):
                image = bytearray(diagnostic())
                image[at] ^= 1
                package.check_image(seal(image))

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
