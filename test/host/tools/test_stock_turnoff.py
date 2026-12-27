# SPDX-License-Identifier: MIT
"""tools/re/stock_turnoff.py: follows a decode of TURNOFF_REASON (synthetic code, no stock bytes) for
every value and compares it with platform/pmic/turnoff.c's rule."""
import importlib.util
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/re'))
spec = importlib.util.spec_from_file_location('stock_turnoff', ROOT / 'tools/re/stock_turnoff.py')
stock_turnoff = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_turnoff)

NOP, BLX = 0xE1A00000, 0xE12FFF31
SINGLE = {0x00: 1, 0x01: 9, 0x02: 8, 0x04: 7, 0x10: 5, 0x20: 4, 0x40: 3}


def code(single=SINGLE, shutdown=6):
    """ldrb, cmp #8, then for each single value a moveq and a branch to the call, then the tst."""
    words = [0xE5D70005, 0xE3500008]
    body = []
    for value, reason in single.items():
        body += [0xE3500000 | value, ('mov', 0x03A00000 | reason), ('beq',)]
    body += [0xE3100008, 0x03A00002, 0x13A00000 | shutdown]
    end = len(words) + len(body)
    for i, w in enumerate(body, len(words)):
        if w == ('beq',):
            # moveq changed r0, not the flags
            w = 0x0A000000 | (end - i - 2)
        elif isinstance(w, tuple):
            w = w[1]
        words.append(w)
    return struct.pack(f'<{len(words) + 1}I', *words, BLX)


class StockTurnoffTest(unittest.TestCase):
    def test_decode(self):
        image = struct.pack('<4I', *[NOP] * 4) + code()
        (at, table), = stock_turnoff.decode(image)
        self.assertEqual(at, 16)
        self.assertEqual(table, [stock_turnoff.fw89(v) for v in range(256)])

    def test_difference(self):
        (_, table), = stock_turnoff.decode(code(shutdown=7))
        self.assertEqual([v for v in range(256) if table[v] != stock_turnoff.fw89(v)],
                         [v for v in range(256) if v & 8])

    def test_other_code(self):
        self.assertEqual(stock_turnoff.decode(struct.pack('<4I', 0xE5D70005, 0xE3500008, NOP, BLX)), [])
        self.assertEqual(stock_turnoff.decode(b''), [])


if __name__ == '__main__':
    unittest.main()
