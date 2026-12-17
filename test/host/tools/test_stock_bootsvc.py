# SPDX-License-Identifier: MIT
"""tools/re/stock_bootsvc.py on synthetic flashes: the bootcore's hook header found through its
"LS" check, the stock's header, the boot key in EELITE and --check's verdict. With
FW89_STOCK_DUMPS set (a directory of the owner's fullflashes), every SGOLD dump must be served by
FW89's hook (doc/hw/uart-boot.md)."""
import hashlib
import importlib.util
import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_bootsvc', ROOT / 'tools/re/stock_bootsvc.py')
stock_bootsvc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_bootsvc)

KEY = bytes(range(0x10, 0x20))


def bl(at, target):
    return 0xEB000000 | (((target - at - 8) >> 2) & 0xFFFFFF)


def flash(header=0xA0080100, eelite=0xFE0000, key=KEY, stock_header=True):
    data = bytearray(b'\xff' * 0x1000000)
    data[0x200:0x204] = struct.pack('<HH', 0x0200, 0x534C)        # bootcore BC 0200
    data[0x238:0x248] = hashlib.md5(KEY).digest()                  # its HASH
    data[0x210:0x214] = b'S66\0'
    data[0x8003C:0x80040] = b'CJKT'
    check, wrapper, caller = 0x3798, 0x37F0, 0x3188
    struct.pack_into('<4I', data, check, *stock_bootsvc.LS_CHECK)
    struct.pack_into('<3I', data, wrapper, 0xE52DE004, 0xE1A03002,
                     bl(0xA0000000 + wrapper + 8, 0xA0000000 + check))
    # push {r4, lr}; ldr r4, [pc, #0x44]; mov r1, #0x200; ldr r2, [r4, #4]; mov r0, r4; bl wrapper
    struct.pack_into('<6I', data, caller, 0xE92D4010, 0xE59F4044, 0xE3A01F80, 0xE5942004,
                     0xE1A00004, bl(0xA0000000 + caller + 20, 0xA0000000 + wrapper))
    struct.pack_into('<I', data, caller + 4 + 8 + 0x44, header)
    if stock_header:
        struct.pack_into('<3I', data, header - 0xA0000000, 0x534C0200, 0xA0838030, 0xA11CF508)
    # One SG EELITE partition: header, block 52 at data offset 0x100, its index entry at the end.
    data[eelite:eelite + 16] = b'EELITE\0\0' + struct.pack('<HHI', 0xFFFF, 0, 0xFFFFFFF0)
    data[eelite + 0x100:eelite + 0x112] = key + b'\0\x01'
    struct.pack_into('<4I', data, eelite + 0x20000 - 16, 0xAAAAAA80, 52, 0x13, 0x100)
    return bytes(data)


class StockBootsvcTest(unittest.TestCase):
    def scan(self, data):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'flash.bin'
            path.write_bytes(data)
            return stock_bootsvc.scan(path)

    def test_sgold(self):
        r = self.scan(flash())
        self.assertEqual((r['model'], r['family'], r['bootcore'], r['hash']),
                         ('S66', 'sgold', '0200', '238'))
        self.assertEqual((r['ls_check'], r['callers'], r['header']),
                         (['A0003798'], ['A000319C'], ['A0080100']))
        self.assertEqual(r['stock_header'], {'valid': True, 'hook': 'A0838030'})
        self.assertEqual(r['key'], {'eelite': 'A0FE0000', 'eelite_size': 0x20000, 'block': 52,
                                    'key': 'A0FE0100', 'contiguous': True, 'md5_matches': True})
        self.assertEqual(stock_bootsvc.check(r), [])

    def test_key_not_printed(self):
        r = self.scan(flash())
        self.assertNotIn(KEY.hex(), repr(r).lower())
        self.assertNotIn(hashlib.md5(KEY).hexdigest(), repr(r).lower())

    def test_wrong_header(self):
        r = self.scan(flash(header=0xA008FE00))
        self.assertEqual(stock_bootsvc.check(r), ["S66: the bootcore reads its hook header at "
                                                  "['A008FE00'], FW89 puts it at ['A0080100']"])

    def test_eelite_elsewhere(self):
        r = self.scan(flash(eelite=0x40000))
        self.assertIn('EELITE at A0040000', stock_bootsvc.check(r)[0])

    def test_not_served_by_the_stock(self):
        self.assertEqual(stock_bootsvc.check(self.scan(flash(stock_header=False))), [])
        r = self.scan(flash(key=bytes(16)))
        self.assertFalse(r['key']['md5_matches'])
        self.assertEqual(stock_bootsvc.check(r), [])

    def test_header_elsewhere(self):
        want = {'headers': (0xA008FE00,), 'eelite': stock_bootsvc.FW89_HOOK['sgold']['eelite']}
        with patch.dict(stock_bootsvc.FW89_HOOK, {'sgold': want}):
            self.assertIn('FW89 puts it at', stock_bootsvc.check(self.scan(flash()))[0])

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS'), 'FW89_STOCK_DUMPS not set')
    def test_owner_dumps(self):
        problems, seen = [], set()
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).glob('*.bin')):
            r = stock_bootsvc.scan(path)
            if r['family']:
                seen.add(r['model'])
                problems += stock_bootsvc.check(r)
        self.assertEqual(problems, [])
        self.assertTrue(seen, 'no SGOLD dump in FW89_STOCK_DUMPS')


if __name__ == '__main__':
    unittest.main()
