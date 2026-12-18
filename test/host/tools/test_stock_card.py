# SPDX-License-Identifier: MIT
"""tools/re/stock_card.py: finds the card driver's start-code routine, controller init and bridge
identity check in a synthetic flash (instruction words assembled here, no stock bytes), in another
rotation of the immediates and with an instruction scheduled into the init; --check fails when
R65_CARD_SLOT and the stock disagree. With FW89_STOCK_DUMPS set (a directory of the owner's
fullflashes), every SGOLD dump must agree with R65_CARD_SLOT (doc/hw/sgold-board-facts.md)."""
import importlib.util
import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_card', ROOT / 'tools/re/stock_card.py')
stock_card = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_card)

BX_LR, BL = 0xE12FFF1E, 0xEB000010


def mov(rd, v, which=0):
    return 0xE3A00000 | rd << 12 | stock_card.encodings(v)[which]


def cmp(rn, v, which=0):
    return 0xE3500000 | rn << 16 | stock_card.encodings(v)[which]


START_CODE = [cmp(0, 0x11), 0x0A000010, cmp(0, 0x26), 0x1A000010, mov(0, 0x68), BX_LR,
              mov(0, 0x70), BX_LR, mov(0, 0x40), BX_LR, mov(0, 0x60), BX_LR]
INIT = [mov(1, 1), 0xE5840004, mov(0, 0x6000, 1), BL, mov(1, 9), mov(0, 0x6000), BL]
BRIDGE = [mov(2, 0x3F00, 1), 0xE3C110FF, 0xE0020304, cmp(0, 0x1A00, 1)]


def flash(model=b'S66', parts=(START_CODE, INIT, BRIDGE)):
    data = bytearray(b'\xff' * 0x40000)
    data[0x870:0x874] = b'BC65'
    data[0x210:0x218] = model.ljust(8, b'\0')
    for i, words in enumerate(parts):
        struct.pack_into(f'<{len(words)}I', data, 0x10000 + i * 0x1000, *words)
    return bytes(data)


class StockCardTest(unittest.TestCase):
    def scan(self, data):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'flash.bin'
            path.write_bytes(data)
            return stock_card.scan(path)

    def test_driver(self):
        r = self.scan(flash())
        self.assertEqual((r['board'], r['card']), ('s66', True))
        self.assertEqual(r['found'], {'start_code': 'A0010000', 'init': ['A0011000'],
                                      'bridge_id': ['A001200C']})
        self.assertEqual(stock_card.check(r), [])

    def test_encodings(self):
        self.assertEqual(stock_card.encodings(0x6000), [0x0A06, 0x0B18, 0x0C60])
        self.assertEqual(stock_card.encodings(0x1A00), [0x0C1A, 0x0D68])

    def test_partial(self):
        for missing in range(3):
            parts = [p for i, p in enumerate((START_CODE, INIT, BRIDGE)) if i != missing]
            self.assertFalse(self.scan(flash(parts=parts))['card'], missing)
        wrong = START_CODE[:-2] + [mov(0, 0x61), BX_LR]
        self.assertIsNone(self.scan(flash(parts=(wrong, INIT, BRIDGE)))['found']['start_code'])

    def test_check(self):
        r = self.scan(flash(b'CX65'))
        self.assertIn('R65_CARD_SLOT says no card, the stock drives one', stock_card.check(r)[0])
        r = self.scan(flash(b'S65', parts=()))
        self.assertIn('says a card, the stock has no card driver', stock_card.check(r)[0])
        with patch.object(stock_card, 'board_card', return_value=False):
            self.assertEqual(stock_card.check(r), [])
        self.assertEqual(stock_card.check(self.scan(b'\xff' * 0x1000)), [])

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS'), 'FW89_STOCK_DUMPS not set')
    def test_owner_dumps(self):
        problems, seen = [], 0
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).glob('*.bin')):
            r = stock_card.scan(path)
            if r['board']:
                seen += 1
                problems += stock_card.check(r)
        self.assertEqual(problems, [])
        self.assertTrue(seen, 'no SGOLD dump in FW89_STOCK_DUMPS')


if __name__ == '__main__':
    unittest.main()
