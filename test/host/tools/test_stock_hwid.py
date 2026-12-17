# SPDX-License-Identifier: MIT
"""tools/re/stock_hwid.py: finds the hardware check, the strap table and the type folding in a
synthetic flash (hand-assembled, no stock bytes), and --check fails when boardgen's R65 table
and the stock disagree. With FW89_STOCK_DUMPS set (a directory of the owner's fullflashes), every
SGOLD dump in it must agree with boardgen (doc/hw/sgold-hwid.md, D84 amendment 2026-12-16)."""
import importlib.util
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_hwid', ROOT / 'tools/re/stock_hwid.py')
stock_hwid = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_hwid)
sys.path.insert(0, str(ROOT / 'tools'))
from boardgen import boardgen  # noqa: E402


def flash(model=b'S65', mobile_type=6, inline=False):
    data = bytearray(b'\xff' * 0x4000)
    data[0x210:0x214] = model + b'\0'
    for i, pin in enumerate([68, 67, 66, 69, 70, 71, 72, 73]):
        data[0x1000 + i * 8:0x1008 + i * 8] = bytes([i, pin, 0x00, 0x01, 1, 0, 0, 0])
    words = [0xE3A04000 | mobile_type,          # 2000 mov r4, #type
             0xE1D002BA,                        # 2004 ldrh r0, [r0, #0x2A]
             0xE1500004,                        # 2008 cmp r0, r4
             0x08BD8010,                        # 200C popeq {r4, pc}
             0xE28F00E8]                        # 2010 add r0, pc, #0xE8 -> 2100
    if inline:
        words[0], words[2] = 0xE1A00000, 0xE3500000 | mobile_type
    struct.pack_into(f'<{len(words)}I', data, 0x2000, *words)
    data[0x2100:0x210B] = b'Invalid HW\0'
    struct.pack_into('<3I', data, 0x3000, 0xE200201F, 0xE3520001, 0xE1C322BA)
    return bytes(data)


class StockHwidTest(unittest.TestCase):
    def scan(self, data):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'flash.bin'
            path.write_bytes(data)
            return stock_hwid.scan(path)

    def test_register_compare(self):
        r = self.scan(flash())
        self.assertEqual(r['model'], 'S65')
        self.assertEqual([(c['field'], c['value']) for c in r['checks']], [(0x2A, 6)])
        self.assertEqual(r['strap_tables'], [{'address': 'A0001000', 'setup': '0100'}])
        self.assertEqual(r['type_folding'], {'writer': 'A0003000', 'folded_types': [1]})
        self.assertEqual(stock_hwid.check_r65(r), [])

    def test_inline_compare(self):
        r = self.scan(flash(b'S66', 6, inline=True))
        self.assertEqual([(c['field'], c['value']) for c in r['checks']], [(0x2A, 6)])

    def test_mismatch(self):
        r = self.scan(flash(b'M65', 5))
        self.assertEqual(stock_hwid.check_r65(r), ['m65: boardgen requires type 4, the stock 5'])
        with patch.dict(boardgen.R65, {'m65': (321, None, 0x0200)}):
            self.assertIn('requires type None', stock_hwid.check_r65(r)[0])

    def test_no_check(self):
        data = bytearray(flash(b'CX70'))
        data[0x2100:0x210B] = b'\xff' * 11
        r = self.scan(bytes(data))
        self.assertEqual(r['checks'], [])
        self.assertEqual(stock_hwid.check_r65(r), [])
        r['model'] = 'S65'
        self.assertIn('the stock has no check', stock_hwid.check_r65(r)[0])

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS'), 'FW89_STOCK_DUMPS not set')
    def test_owner_dumps(self):
        problems, seen = [], set()
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).glob('*.bin')):
            r = stock_hwid.scan(path)
            if r['model'] and r['model'].lower() in boardgen.R65:
                seen.add(r['model'].lower())
                problems += stock_hwid.check_r65(r)
        self.assertEqual(problems, [])
        self.assertTrue(seen, 'no SGOLD dump in FW89_STOCK_DUMPS')


if __name__ == '__main__':
    unittest.main()
