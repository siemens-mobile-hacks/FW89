# SPDX-License-Identifier: MIT
"""tools/re/stock_poweroff.py: classifies a stock's switch-off from PMIC trace lines (synthetic
here, no stock bytes) and checks it against r65_stock.py R65_POWEROFF."""
import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_poweroff', ROOT / 'tools/re/stock_poweroff.py')
stock_poweroff = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_poweroff)


def trace(*writes):
    return '\n'.join(f'[{t:12.9f}] [PMIC] WRITE[1] {r}: {v} (X)' for t, r, v in writes)


OFF = trace((0.15, '0E', '10'), (300.1, '07', '0D'), (300.9, '0E', '14'))


class StockPoweroffTest(unittest.TestCase):
    def test_classify(self):
        self.assertEqual(stock_poweroff.classify(True, OFF),
                         {'switched_off': True, 'power': ['10', '14'], 'last_is_poweroff': True})
        late = OFF + '\n' + trace((301.0, '12', '00'))
        self.assertFalse(stock_poweroff.classify(True, late)['last_is_poweroff'])
        self.assertFalse(stock_poweroff.classify(False, '')['last_is_poweroff'])

    def test_check(self):
        off = stock_poweroff.classify(True, OFF)
        self.assertEqual(stock_poweroff.check({'phone': 's66', 'poweroff': off}), [])
        self.assertTrue(stock_poweroff.check({'phone': 'sk65', 'poweroff': off}))
        missed = stock_poweroff.classify(False, trace((0.15, '0E', '10')))
        self.assertEqual(stock_poweroff.check({'phone': 'sk65', 'poweroff': missed}), [])
        self.assertEqual(stock_poweroff.check({'phone': 'el71', 'poweroff': off}), [])


if __name__ == '__main__':
    unittest.main()
