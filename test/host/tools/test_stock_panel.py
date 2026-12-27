# SPDX-License-Identifier: MIT
"""tools/re/stock_panel.py: groups a synthetic display trace into commands, data and pixel runs, per
panel and bridge, and stops after the second frame."""
import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_panel', ROOT / 'tools/re/stock_panel.py')
stock_panel = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_panel)

OUT_LOW, OUT_HIGH = 0x400, 0x600


class Trace:
    def __init__(self):
        self.lines, self.t = [], 0.1

    def pin(self, pin, high):
        self.lines.append(f'[ {self.t:.9f}] [GPIO] WRITE[4] F4300000: '
                          f'{OUT_HIGH if high else OUT_LOW:08X} (GPIO_PIN{pin}): x')
        return self

    def words(self, *words):
        for w in words:
            self.t += 0.00001
            self.lines.append(f'[ {self.t:.9f}] [DIF] WRITE[4] F4B00000: {w:08X} (DIF_TB): x')
        return self


class StockPanelTest(unittest.TestCase):
    def test_commands_and_data(self):
        t = Trace().pin(stock_panel.RESET, True).pin(stock_panel.RS, False).words(0x11)
        t.pin(stock_panel.RS, True).words(0x05, 0x06)
        found = stock_panel.groups(t.lines)
        self.assertEqual(stock_panel.words(found), [(0, 8, 0x11), (1, 8, 0x05), (1, 8, 0x06)])
        self.assertEqual(found[0][1][0], 1)  # out of reset

    def test_bridge_words_are_not_the_panels(self):
        t = Trace().pin(stock_panel.BRIDGE_CS, False).words(0x44)
        t.pin(stock_panel.BRIDGE_CS, True).words(0x2C)
        self.assertEqual([w[2] for w in stock_panel.words(stock_panel.groups(t.lines))], [0x2C])
        # A phone without a bridge uses that pin for something else.
        self.assertEqual(len(stock_panel.words(stock_panel.groups(t.lines, direct=True))), 2)

    def test_ends_after_two_frames(self):
        t = Trace().pin(stock_panel.RS, True)
        frame = [i & 0xFF for i in range(128 * 128)]
        for command in (0x2C, 0x2C, 0x99):
            t.pin(stock_panel.RS, False).words(command).pin(stock_panel.RS, True).words(*frame)
        got = stock_panel.words(stock_panel.groups(t.lines))
        self.assertEqual(got, [(0, 8, 0x2C), ('pixels', len(frame))] * 2)

    def test_bytes_through_the_sirius_bridge(self):
        key = (1, 16, 1, 0, 0)
        found = [[0.1, key, [0x3110, 0x1050] + [0x1000] * 20, 22]]
        self.assertEqual(stock_panel.bridge_bytes(found), [(False, 0x11), (True, 0x05)])


if __name__ == '__main__':
    unittest.main()
