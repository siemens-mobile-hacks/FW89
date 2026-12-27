# SPDX-License-Identifier: MIT
"""FW89's charging next to the SGOLD stocks' own, executed (tools/re/charge_compare.py). Runs
only where a developer has installed Unicorn (GPL-2.0, optional, not part of FW89) and set
FW89_STOCK_DUMPS (a directory of the owner's fullflashes); else ctest shows it as skipped. One dump
of each regulator form is run. The tool by itself runs every scenario on any dump."""
import importlib.util
import os
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/re'))
import charge_compare as cc  # noqa: E402
import stock_card  # noqa: E402

DUMPS = os.environ.get('FW89_STOCK_DUMPS')
RUNS = ('ramp, taper, full, restart', 'cold board, correction', 'hot, back, restart')


@unittest.skipUnless(importlib.util.find_spec('unicorn'),
                     'Unicorn is not installed (optional, not part of FW89): nothing was compared')
@unittest.skipUnless(DUMPS, 'FW89_STOCK_DUMPS not set: nothing was compared')
class ChargeCompareTest(unittest.TestCase):
    def test_both_forms(self):
        dumps = {}
        for path in sorted(Path(DUMPS).glob('*.bin')):
            board = stock_card.identity(path.read_bytes())[0]
            if board in ('s66', 's65', 'sl65', 'cx70', 'c65'):
                dumps.setdefault(cc.own_form(path)[0], path)
        self.assertEqual(sorted(dumps), ['s65', 's66'])
        with tempfile.TemporaryDirectory() as tmp:
            fw = cc.build(tmp)
            for name, path in dumps.items():
                data, form = path.read_bytes(), cc.own_form(path)
                for run in RUNS:
                    with self.subTest(path=path.name, run=run):
                        self.assertEqual(cc.compare(data, fw, form, cc.SCENARIOS[run], False), [])
                self.assertEqual(cc.never_more(data, fw, form), [])
                other = ('s66', 100) if name == 's65' else ('s65', 102)
                self.assertTrue(cc.compare(data, fw, other, cc.SCENARIOS[RUNS[0]], False),
                                'the other form passed as this one')


if __name__ == '__main__':
    unittest.main()
