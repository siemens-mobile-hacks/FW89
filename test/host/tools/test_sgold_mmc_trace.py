# SPDX-License-Identifier: MIT
"""Offline S66 bridge trace decoder checks, using synthetic events only."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from tools.sgold.mmc_trace import launches, writes


def gpio(pin, level):
    return f'[   1.0] [GPIO] WRITE[4] ABCD: {level << 9:08X} (GPIO_PIN{pin}_X)'


def word(rs, value):
    return [gpio(54, 0), gpio(25, rs),
            f'[   1.0] [DIF] WRITE[4] ABCD: {value:08X} (DIF_TB)', gpio(54, 1)]


def command(index, arg, start):
    data = [*arg.to_bytes(4, 'big'), index, start]
    return [('1.0', reg, value) for reg, value in zip(
        [0x6110, 0x6112, 0x6114, 0x6116, 0x610C, 0x6104], data)]


class TestMmcTrace(unittest.TestCase):
    def test_stock_launch(self):
        lines = [gpio(55, 1)]
        for _, reg, value in command(13, 0x10000, 0x60):
            lines.extend(word(0, 0) + word(1, reg) + word(1, value))
        self.assertEqual(list(launches(writes(lines))), [('1.0', 13, 0x10000, 0x60)])

    def test_shared_bus(self):
        write = word(0, 0) + word(1, 0x6104) + word(1, 0x40)
        read = word(0, 0x4000) + word(1, 0x6104) + word(1, 0) + word(0, 0x8000)
        lines = write + [gpio(55, 0)] + write + [gpio(55, 1)] + read
        self.assertEqual(list(writes(lines)), [])

    def test_bad_rs(self):
        lines = [gpio(55, 1)] + word(0, 0) + word(0, 0x6104) + word(1, 0x40)
        self.assertEqual(list(writes(lines)), [])

    def test_partial_and_reset(self):
        idle = command(0, 0, 0x40)
        ocr = command(1, 0xFF8000, 0x60)
        self.assertEqual(list(launches(idle[:-1] + ocr[1:])), [])
        self.assertEqual(list(launches(command(0, 0, 1))), [])
        self.assertEqual(list(launches(idle[:-1] + ocr)), [('1.0', 1, 0xFF8000, 0x60)])

    def test_sector_read(self):
        self.assertEqual(list(launches(command(17, 0x12345600, 0x68))),
                         [('1.0', 17, 0x12345600, 0x68)])


if __name__ == '__main__':
    unittest.main()
