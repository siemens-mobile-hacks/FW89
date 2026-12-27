# SPDX-License-Identifier: MIT
"""tools/re/stock_measure.py: finds routines by their masked hash in a synthetic flash (hand-made words,
no stock bytes), reads the channel table and the vibrator's block, and --check names what differs."""
import importlib.util
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_measure', ROOT / 'tools/re/stock_measure.py')
stock_measure = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_measure)

BASE = 0xA0000000
# ldr r0,[pc,#x]; bl x; mov r1,#2; mov r2,#3; mov r3,#4; ldr r1,[pc,#8] (the table); bx lr
CODE = [0xE59F0010, 0xEB000123, 0xE3A01002, 0xE3A02003, 0xE3A03004, 0xE59F1008, 0xE12FFF1E]
ROUTINES = {'adc_select': (len(CODE), 0xE59F0000, stock_measure.digest(CODE))}


def flash(code=CODE, channels=tuple(stock_measure.CHANNELS)):
    data = bytearray(b'\xff' * 0x10000)
    data[0x870:0x874] = b'BC65'
    data[0x210:0x218] = b'S66'.ljust(8, b'\0')
    struct.pack_into(f'<{len(code)}I', data, 0x2000, *code)
    struct.pack_into('<I', data, 0x2000 + 5 * 4 + 8 + 8, BASE + 0x3000)
    struct.pack_into('<10I', data, 0x3000, *channels)
    return bytes(data)


class StockMeasureTest(unittest.TestCase):
    def scan(self, data, vibra=None):
        block = {'version': 0, 'size': 150, 'address': 'x'} if vibra is None else vibra
        with tempfile.TemporaryDirectory() as d, patch.object(stock_measure, 'ROUTINES', ROUTINES), \
                patch.object(stock_measure.stock_battery, 'eelite_block', return_value=block):
            path = Path(d) / 'flash.bin'
            path.write_bytes(data)
            return stock_measure.scan(path)

    def test_found(self):
        r = self.scan(flash())
        self.assertEqual(r['routines'], {'adc_select': ['A0002000']})
        self.assertEqual(r['channels'], stock_measure.CHANNELS)
        self.assertEqual(stock_measure.check(r), [])

    def test_other_addresses_match(self):
        moved = CODE.copy()
        moved[0], moved[1] = 0xE59F0ABC, 0xEBFFFF00  # another literal offset, another branch target
        self.assertEqual(stock_measure.check(self.scan(flash(moved))), [])

    def test_differences(self):
        other = CODE.copy()
        other[3] = 0xE3A02007
        r = self.scan(flash(other))
        self.assertTrue(any('adc_select' in p for p in stock_measure.check(r)))
        r = self.scan(flash(channels=[1] * 10))
        self.assertTrue(any('ADC channels' in p for p in stock_measure.check(r)))
        r = self.scan(flash(), {'version': 1, 'size': 150})
        self.assertTrue(any('147' in p for p in stock_measure.check(r)))

    def test_no_sgold_bootcore(self):
        data = bytearray(flash())
        data[0x870:0x874] = b'BC75'
        r = self.scan(bytes(data))
        self.assertEqual((r['board'], stock_measure.check(r)), (None, []))


if __name__ == '__main__':
    unittest.main()
