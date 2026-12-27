# SPDX-License-Identifier: MIT
"""tools/re/stock_battery.py: finds the battery calibration loader (block lookup, copy, the two
scalings of values below 200), the polled PMIC write's I2C address and the block in a hand-made
EELITE partition of a synthetic flash (instruction words assembled here, no stock bytes); --check
fails on another block, size or address than R65_BATTERY. With FW89_STOCK_DUMPS set (a directory
of the owner's fullflashes), every SGOLD dump must match R65_BATTERY
(doc/hw/sgold-board-facts.md)."""
import importlib.util
import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_battery', ROOT / 'tools/re/stock_battery.py')
stock_battery = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_battery)

BL = 0xEB000040
# ldrsh; mov r1,#10; cmp r0,#200; mullt; strhlt
SCALE = [0xE1D600F8, 0xE3A0100A, 0xE35000C8, 0xB0000091, 0xB1C600B8]


def loader(block=0x43, size=0x14):
    return [0xE3A07000, 0xE3A00000 | block, BL, 0xE1B04000, 0x0A000010, 0xE59F6040,
            0xE3A02000 | size, 0xE1A01004, 0xE1A00006, BL, 0xE3A00001, *SCALE, *SCALE[2:]]


PMIC = [0xE5D52000, 0xE1A01006, 0xE3A00031, BL]


def eelite(data, at, block=67, payload=20, version=0):
    data[at:at + 16] = b'EELITE\0\0' + bytes(4) + struct.pack('<I', 0xFFFFFFF0)
    end = at + 0x20000
    struct.pack_into('<4I', data, end - 16, 0xFFFFFFC0, block, payload + 1, 0x100)
    data[at + 0x100:at + 0x100 + payload] = bytes(range(payload))
    data[at + 0x100 + payload] = version


LEVELS = [4200 - 25 * i for i in range(29)]


def flash(model=b'S66', words=None, block=67, payload=20, levels=LEVELS):
    data = bytearray(b'\xff' * 0x60000)
    data[0x870:0x874] = b'BC65'
    data[0x210:0x218] = model.ljust(8, b'\0')
    for i, part in enumerate(words if words is not None else (loader(), PMIC)):
        struct.pack_into(f'<{len(part)}I', data, 0x10000 + 0x1000 * i, *part)
    if levels:
        pairs = [v for pair in zip(levels, stock_battery.PERCENTS) for v in pair]
        struct.pack_into(f'<{len(pairs)}H', data, 0x20002, *pairs)
    eelite(data, 0x40000, block, payload)
    return bytes(data)


class StockBatteryTest(unittest.TestCase):
    def scan(self, data):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'flash.bin'
            path.write_bytes(data)
            return stock_battery.scan(path)

    def test_found(self):
        r = self.scan(flash())
        self.assertEqual(r['calibration'], [{'address': 'A0010004', 'block': 67, 'size': 20}])
        self.assertEqual(r['pmic'], [{'address': 'A0011000', 'i2c': 0x31}])
        self.assertEqual(r['eelite'], {'67': {'eelite': 'A0040000', 'version': 0, 'size': 20}})
        self.assertEqual(r['levels'], [{'at': 'A0020002', 'mv': LEVELS}])
        with patch.object(stock_battery, 'board_battery', return_value=({
                'block': 67, 'size': 20, 'eelite': 0xA0040000, 'pmic_i2c': 0x31}, tuple(LEVELS))):
            self.assertEqual(stock_battery.check(r), [])
        self.assertIn('level tables [{', stock_battery.check(r)[0])
        self.assertIn('EELITE block 67 at A0040000', stock_battery.check(r)[1])

    def test_needs_both_scalings(self):
        one = loader()[:-3]
        self.assertEqual(self.scan(flash(words=(one, PMIC)))['calibration'], [])

    def test_check(self):
        r = self.scan(flash(words=(loader(0x44, 0x18), [*PMIC[:2], 0xE3A00032, BL]), payload=24,
                            block=68, levels=stock_battery.board_battery('s66')[1]))
        self.assertEqual(stock_battery.check(r), [
            's66: calibration block/size [(68, 24)], R65_BATTERY (67, 20)',
            's66: PMIC address [50], R65_BATTERY 0x31',
            's66: EELITE block 68 at A0040000, R65_BATTERY A0FE0000',
            's66: EELITE block 68 holds 24 bytes, the stock copies 20'])
        self.assertEqual(stock_battery.check(self.scan(b'\xff' * 0x1000)), [])

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS'), 'FW89_STOCK_DUMPS not set')
    def test_owner_dumps(self):
        problems, seen = [], 0
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).glob('*.bin')):
            r = stock_battery.scan(path)
            if r['board']:
                seen += 1
                problems += stock_battery.check(r)
        self.assertEqual(problems, [])
        self.assertTrue(seen, 'no SGOLD dump in FW89_STOCK_DUMPS')


if __name__ == '__main__':
    unittest.main()
