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
import unittest.mock
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/re'))
import charge_compare as cc  # noqa: E402
import stock_card  # noqa: E402

DUMPS = os.environ.get('FW89_STOCK_DUMPS')
RUNS = ('ramp, taper, full, restart', 'cold board, correction', 'hot, back, restart',
        'overvoltage guard reset')
# Wrong numbers in FW89's sources, and a scenario that must notice each.
WRONG = (({'CHARGE_S66_PULSE_H_MV': 4300}, 'H 4281'),
         ({'CHARGE_S66_ON_MV': 3960}, 'at 3950 from 4205, a call'),
         ({'CHARGE_FULL_MV': 4160}, 'plugged in at 4151'),
         ({'CHARGE_START_DK': 60}, 'plugged in at 3159 dK'),
         ({'CHARGE_TB_MAX_DK': 3190}, 'plugged in at 3160 dK'))


@unittest.skipUnless(importlib.util.find_spec('unicorn'),
                     'Unicorn is not installed (optional, not part of FW89): nothing was compared')
@unittest.skipUnless(DUMPS, 'FW89_STOCK_DUMPS not set: nothing was compared')
class ChargeCompareTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dumps = {}
        for path in sorted(Path(DUMPS).glob('*.bin')):
            board = stock_card.identity(path.read_bytes())[0]
            if board in ('s66', 's65', 'sl65') and cc.own_form(path) == cc.board_form(board):
                cls.dumps.setdefault(cc.board_form(board)[0], (path, board))
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.fw = cc.build(cls.tmp.name)

    def each(self):
        self.assertEqual(sorted(self.dumps), ['s65', 's66'])
        for path, board in self.dumps.values():
            with self.subTest(path=path.name):
                yield path, board, path.read_bytes(), cc.board_form(board)

    def test_decisions(self):
        free = cc.build(self.tmp.name, **cc.NO_PEAK)
        more = {**cc.ABOVE, **cc.at_edges()}
        for path, board, data, form in self.each():
            for run in RUNS:
                self.assertEqual(cc.compare(data, self.fw, form, cc.SCENARIOS[run], False), [], run)
            for _, run in WRONG:
                self.assertEqual(cc.compare(data, free, form, more[run], False), [], run)
            self.assertEqual(cc.never_more(data, self.fw, form), [])
            self.assertEqual(cc.fw_guard(data, self.fw, form), [])

    def test_s66_charge_ramp(self):
        # The last ten consecutive checks before the S66 reported a previous overvoltage
        # shutdown (doc/hw/charging-overvoltage.md). H, L and board temperature in dK.
        path, board = self.dumps['s66']
        readings = [(3761, 3732, 3006), (3893, 3747, 3006), (3907, 3758, 3006),
                    (3905, 3756, 3006), (3913, 3767, 3007), (3916, 3767, 3007),
                    (3919, 3776, 3007), (3922, 3776, 3007), (3922, 3791, 3007),
                    (3925, 3785, 3009)]
        self.assertEqual(cc.compare(path.read_bytes(), self.fw, cc.board_form(board),
                                   [(*r, 0, 100) for r in readings], False), [])

    def test_measurement(self):
        for path, board, data, form in self.each():
            self.assertEqual(cc.measure(data, self.fw, board), [])

    def test_wrong_numbers_fail(self):
        path, board = self.dumps['s66']
        data, form, more = path.read_bytes(), cc.board_form(board), {**cc.ABOVE, **cc.at_edges()}
        for change, run in WRONG:
            lib = cc.build(self.tmp.name, **cc.NO_PEAK, **change)
            self.assertTrue(cc.compare(data, lib, form, more[run], False), change)
        self.assertTrue(cc.fw_guard(data, cc.build(self.tmp.name, CHARGE_GUARD_MV=4300), form))
        for count in (9, 11):
            lib = cc.build(self.tmp.name, CHARGE_GUARD_COUNT=count)
            self.assertTrue(cc.compare(data, lib, form, cc.SCENARIOS['overvoltage guard reset'], False))
        # The battery's codes as they come from the ADC.
        self.assertTrue(cc.measure(data, cc.build(self.tmp.name, ADC_OFFSET_LIMIT=0), board))

    def test_wrong_board_data_fails(self):
        path, board = self.dumps['s65']
        data = path.read_bytes()
        with unittest.mock.patch.object(cc, 'board_form', lambda _: ('s66', 100)):
            failed, _, _ = cc.check(data, path, board, self.fw, self.fw, walks=0, only=RUNS[:1])
        self.assertIn('board data', failed)
        self.assertIn(RUNS[0], failed)
        with unittest.mock.patch.object(cc.stock_charging, 'limit', lambda _: 1440):
            failed, _, _ = cc.check(data, path, board, self.fw, self.fw, walks=0, only=())
        self.assertEqual(list(failed), ['time limit'])


if __name__ == '__main__':
    unittest.main()
