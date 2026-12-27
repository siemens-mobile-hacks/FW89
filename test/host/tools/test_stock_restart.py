# SPDX-License-Identifier: MIT
"""tools/re/stock_restart.py's check of a restart's trace, which test/emu/sgold_restart.py uses too."""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/re'))
import stock_restart as sr  # noqa: E402


def restart(low_for=0.61, tail=sr.TAIL, level=0, extra=()):
    steps = [(1.0, 'GPIO', sr.PM_WADOG, 0xF00), (2.0, 'GPIO', sr.PM_WADOG, 0xD00 | level), *extra]
    return steps + [(2.0 + low_for, 'X', a, v) for a, v in tail]


class TraceTest(unittest.TestCase):
    def test_stock(self):
        two = sr.TAIL[:4] + sr.CS2 + sr.TAIL[4:]
        self.assertEqual(sr.problems_of(restart()), [])
        self.assertEqual(sr.problems_of(restart(tail=two)), [])

    def test_wrong(self):
        self.assertIn('0.500 s old', sr.problems_of(restart(low_for=0.5))[0])
        self.assertEqual(sr.problems_of(restart(level=sr.DATA)), ['PM_WADOG not low'])
        self.assertEqual(sr.problems_of(restart(extra=[(2.1, 'PMIC', 0x0E, 4)])),
                         ['PMIC switch-off asked for'])
        for i in range(2, len(sr.TAIL) - 1):
            self.assertTrue(sr.problems_of(restart(tail=sr.TAIL[:i] + sr.TAIL[i + 1:])), i)


if __name__ == '__main__':
    unittest.main()
