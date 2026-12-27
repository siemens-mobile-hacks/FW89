# SPDX-License-Identifier: MIT
"""tools/re/stock_poweroff.py: classifies a stock's switch-off from PMIC trace lines (synthetic
here, no stock bytes) and compares it with FW89's."""
import importlib.util
import tempfile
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
        late = stock_poweroff.classify(True, OFF + '\n' + trace((301.0, '12', '00')))
        self.assertTrue(stock_poweroff.check({'phone': 'sk65', 'poweroff': late}))
        missed = stock_poweroff.classify(False, trace((0.15, '0E', '10')))
        self.assertEqual(stock_poweroff.check({'phone': 'sk65', 'poweroff': missed}), [])
        self.assertEqual(stock_poweroff.check({'phone': 'el71', 'poweroff': late}), [])

    def test_code(self):
        # Made up: 32 NOPs, the routine's shape, its call, and a polled write that is not a stock's.
        nop, call = (0xE1A00000).to_bytes(4, 'little'), (0xEB000000).to_bytes(4, 'little')
        routine = b''.join(w.to_bytes(4, 'little') for w in (
            0xE51F0000, 0xE92D4008, 0xE5D0100E, 0xE3A030FF, 0xE280200E, 0xE3811004, 0xE5C0100E))
        image = routine + 4 * nop + call + nop + stock_poweroff.DEVICE_31.to_bytes(4, 'little') + call
        with tempfile.NamedTemporaryFile() as f:
            f.write(image + 100 * nop)
            f.flush()
            got = stock_poweroff.code(f.name)
        self.assertEqual((got['power_off'], got['polled']), ('A0000000', 'A0000040'))
        self.assertTrue(stock_poweroff.check_code({'phone': 'm65', 'code': got}))
        self.assertFalse(stock_poweroff.check_code(
            {'phone': 'm65', 'code': {'hash': stock_poweroff.POLLED_WRITE}}))
        self.assertTrue(stock_poweroff.check_code({'phone': 'm65', 'code': {'found': 0}}))


if __name__ == '__main__':
    unittest.main()
