# SPDX-License-Identifier: MIT
"""tools/re/stock_display.py: finds the display descriptor tables in a synthetic flash (hand-made
records, no stock bytes), reads the model beside the bootcore, and --check fails when a board's panel
or size is missing from its stock's table. With FW89_STOCK_DUMPS set (a directory of the owner's
fullflashes), every dump's board must pass (doc/hw/sgold-small-panels.md)."""
import importlib.util
import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_display', ROOT / 'tools/re/stock_display.py')
stock_display = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_display)

BASE = 0xA0000000
MAIN = [(0x26, 132, 176), (0x29, 130, 130), (0x2A, 130, 130), (0x28, 130, 130), (0x39, 128, 160)]
SUB = [(0x26, 132, 176), (0x38, 96, 64)]


def flash(model=b'C65', tables=(MAIN, SUB)):
    data = bytearray(b'\xff' * 0x40000)
    data[0x870:0x878] = b'BC65\0\0\0\0'
    data[0x210:0x218] = model.ljust(8, b'\0')
    geometry = 0x30000
    off = 0x1000
    data[off - 8:off] = struct.pack('<2I', 0, 0x40)  # a lone type 0 that is not a record
    for table in tables:
        for i, (code, width, height) in enumerate(table):
            g = geometry
            struct.pack_into('<7I', data, g, 1, 1, 16, 1, 1, width, height)
            geometry += 0x40
            code_ptrs = [BASE + 0x2000 + 4 * j for j in range(9)]
            struct.pack_into('<14I', data, off, i, code, *code_ptrs, BASE + g, BASE + g, BASE + g)
            off += 56
        off += 0x40
    return bytes(data)


class StockDisplayTest(unittest.TestCase):
    def scan(self, data):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'flash.bin'
            path.write_bytes(data)
            return stock_display.scan(path)

    def test_tables(self):
        r = self.scan(flash())
        self.assertEqual(r['model'], 'C65')
        self.assertEqual(r['main']['address'], 'A0001000')
        self.assertEqual([(t['type'], t['code'], t['width'], t['height']) for t in r['main']['types']],
                         [(i, *t) for i, t in enumerate(MAIN)])
        self.assertEqual([t['panel'] for t in r['main']['types']],
                         [None, None, 'l2f50250', 'lh15kah2', 's6b33b2'])
        self.assertEqual([(t['code'], t['width'], t['height']) for t in r['sub']['types']], SUB)

    def test_boards_pass(self):
        for model in (b'C65', b'C6V', b'C72', b'SL65', b'CF75'):
            self.assertEqual(stock_display.check(self.scan(flash(model))), [], model)

    def test_missing_panel_fails(self):
        r = self.scan(flash(b'SL65', (MAIN[:2] + MAIN[3:], SUB)))
        self.assertTrue(any('l2f50250' in p for p in stock_display.check(r)))
        with patch.object(stock_display, 'board_display',
                          return_value=('s1d13716', False, 's6b33b2', 128, 128)):
            self.assertTrue(any('128x128' in p for p in stock_display.check(self.scan(flash()))))

    def test_no_table(self):
        r = self.scan(b'\xff' * 0x1000)
        self.assertEqual((r['model'], r['main'], r['sub']), (None, None, None))
        r = self.scan(flash(b'C65', ()))
        self.assertEqual(stock_display.check(r), [f'{r["file"]}: no display table'])
        self.assertEqual(stock_display.check(self.scan(flash(b'CX75', ()))), [])

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS'), 'FW89_STOCK_DUMPS not set')
    def test_owner_dumps(self):
        problems, seen = [], 0
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).glob('*.bin')):
            r = stock_display.scan(path)
            if r['model'] and stock_display.board_display(r['model']) is not None:
                seen += 1
                problems += stock_display.check(r)
        self.assertEqual(problems, [])
        self.assertTrue(seen, 'no dump of a supported SGOLD phone in FW89_STOCK_DUMPS')


if __name__ == '__main__':
    unittest.main()
