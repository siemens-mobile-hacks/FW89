# SPDX-License-Identifier: MIT
"""tools/re/stock_light.py: classifies a stock's first light-on from PMIC trace lines (synthetic
here, no stock bytes): the external step-up on LED2, the PMIC's own VBOOST_EN, or neither; finds
the phone from a synthetic SGOLD header; --check fails when the board data names another switch.
With FW89_STOCK_DUMPS, PMB887X_EMU and FW89_STOCK_TRACE=1 it boots every dump in the emulator and
checks it against FW89's boards (about 30 s each; doc/hw/backlight.md)."""
import importlib.util
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('stock_light', ROOT / 'tools/re/stock_light.py')
stock_light = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stock_light)


def trace(*writes):
    return '\n'.join(f'[{t:12.9f}] [PMIC] WRITE[1] {r}: {v} (X)' for t, r, v in writes)


EXTERNAL = trace((0.27, '0C', '07'), (0.27, '14', '3A'), (2.1004, '12', '40'),
                 (2.1005, '0C', '07'), (2.1006, '14', '3E'), (2.1007, '0C', '05'),
                 (2.1008, '13', '40'))
INTERNAL = trace((0.15, '07', '09'), (0.15, '0C', '06'), (0.15, '14', '00'), (0.77, '14', '20'),
                 (0.991, '07', '0D'), (0.9911, '12', '40'), (0.9912, '13', '40'))


class StockLightTest(unittest.TestCase):
    def test_external(self):
        c = stock_light.classify(stock_light.parse(EXTERNAL))
        self.assertEqual((c['boost'], c['level'], c['control_before'], c['keypad_follows']),
                         ('led2', 0x40, 0x3A, True))

    def test_internal(self):
        c = stock_light.classify(stock_light.parse(INTERNAL))
        self.assertEqual((c['boost'], c['control_before']), ('vboost', 0x20))
        self.assertEqual(c['sequence'], ['07=0D', '12=40', '13=40'])

    def test_unlit_and_ambiguous(self):
        self.assertIsNone(stock_light.classify(stock_light.parse(trace((0.1, '12', '00')))))
        both = trace((1.0, '07', '0D'), (1.0, '14', '3E'), (1.0, '12', '40'))
        self.assertIsNone(stock_light.classify(stock_light.parse(both))['boost'])

    def test_phone_and_check(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'flash.bin'
            path.write_bytes(b'\xff' * 0x210 + b'CX65\0\0\0\0' + b'\xff' * 8)
            self.assertEqual(stock_light.phone_of(path), 'cx65')
        ok = {'phone': 'cx65', 'light': {'boost': 'vboost'}}
        self.assertEqual(stock_light.check(ok), [])
        self.assertIn('the board data says vboost, the stock led2',
                      stock_light.check({'phone': 'cx65', 'light': {'boost': 'led2'}})[0])
        self.assertEqual(stock_light.check({'phone': 'el71', 'light': {'boost': 'led2'}}), [])
        with patch.object(stock_light, 'board_boost', return_value='vboost'):
            self.assertTrue(stock_light.check({'phone': 'el71', 'light': {'boost': 'led2'}}))
        self.assertEqual(stock_light.check({'phone': 'unknown', 'light': None}), [])
        bootcore = stock_light.classify(stock_light.parse(trace((0.12, '12', '10'), (0.12, '13', '08'))))
        self.assertEqual(stock_light.check({'phone': 'm65', 'light': bootcore}), [])

    def test_r65_light(self):
        light = {'boost': 'vboost', 'level': 0x40}
        entry = {'boost': 'vboost', 'master': 0x20, 'level': 0x40}
        with patch.object(stock_light, 'r65_light', return_value=entry):
            self.assertEqual(stock_light.check({'phone': 'c72', 'light': light}), [])
            self.assertEqual(stock_light.check({'phone': 'c72', 'light': dict(light, level=0x20)}),
                             ['c72: R65_LIGHT says level 0x40, the stock 0x20'])
            self.assertEqual(stock_light.check({'phone': 'c72', 'light': dict(light,
                                                                              control_before=0x38)}),
                             ['c72: R65_LIGHT says master 0x20, the stock 0x38'])
        with patch.object(stock_light, 'r65_light', return_value=dict(entry, level=None)):
            self.assertEqual(stock_light.check({'phone': 'c72', 'light': dict(light, level=9)}), [])
        for board in ('s66', 'sp65', 'c6v', 'sk65', 'cf75'):
            self.assertEqual(stock_light.board_boost(board), 'vboost', board)
        self.assertEqual(stock_light.DEVICE, {'sp65': 's65', 'c6v': 'c65'})

    def test_full_scale(self):
        # PASIC_SetLightPWM's clamp and multiply (backlight.md fact 10) at offset 4 of a flash.
        code = bytes.fromhex('640051E3 030000CA 5020A0E3 920101E0'.replace(' ', ''))
        with tempfile.TemporaryDirectory() as tmp:
            dump = Path(tmp) / 'flash.bin'
            dump.write_bytes(b'\0' * 4 + code + b'\0' * 8)
            self.assertEqual(stock_light.full_scale(dump), [['A0000004', 0x50]])
        self.assertEqual(stock_light.fw89_scale(), 0x50)
        light = {'phone': 'unknown', 'light': None, 'file': 'x'}
        self.assertEqual(stock_light.check(dict(light, scale=[['A0000004', 0x50]])), [])
        self.assertEqual(stock_light.check(dict(light, scale=[])), [])
        self.assertTrue(stock_light.check(dict(light, scale=[['A0000004', 0x40]])))

    @unittest.skipUnless(os.environ.get('FW89_STOCK_DUMPS') and os.environ.get('PMB887X_EMU')
                         and os.environ.get('FW89_STOCK_TRACE') == '1',
                         'FW89_STOCK_DUMPS, PMB887X_EMU and FW89_STOCK_TRACE=1 not set')
    def test_owner_dumps(self):
        problems = []
        for path in sorted(Path(os.environ['FW89_STOCK_DUMPS']).glob('*.bin')):
            phone = stock_light.phone_of(path)
            if phone is None or stock_light.board_boost(phone) is None:
                continue
            light = stock_light.classify(stock_light.parse(stock_light.run(path, phone, 30)))
            if light is None:
                continue  # a stock that doesn't reach its light-on in the emulator
            problems += stock_light.check({'phone': phone, 'light': light})
        self.assertEqual(problems, [])


if __name__ == '__main__':
    unittest.main()
