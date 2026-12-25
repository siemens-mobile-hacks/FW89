# SPDX-License-Identifier: MIT
"""tools/emu/haltest.py's verdict on synthetic serial logs and GPIO traces."""
import contextlib
import io
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools' / 'emu'))

import haltest  # noqa: E402

PASSING = '''TAP version 13
# FW89 HAL tests board=el71
# --- stm ---
ok 1 - stm: one
# a diagnostic
ok 2 - stm: two # SKIP not on this board
# --- vic ---
ok 3 - vic: three
1..3
# result: PASS (0 failed)
'''

FAILING = '''TAP version 13\r
# --- fail ---\r
ok 1 - fail: before\r
not ok 2 - fail: deliberately failing assertion\r
# expected: 00000001\r
ok 3 - fail: after\r
1..3\r
# result: FAIL (1 failed)\r
\0'''

# Two toggles a second apart after the take-over (low, then high), in the emulator's trace format.
TRACE = '''[    0.100000] [GPIO] WRITE[4] F4300118: 00000D00 (PC A0080200)
[    0.100001] [GPIO] WRITE[4] F4300118: 00000F00 (PC A0080200)
[    1.100001] [GPIO] WRITE[4] F4300118: 00000D00 (PC A0080300)
[    1.200000] [GPIO] WRITE[4] F4300120: 00000000 (PC A0080300)
[    2.100001] [GPIO] WRITE[4] F4300118: 00000F00 (PC A0080300)
'''


def verdict(log, trace=TRACE, expect_fail=None, allow_skip=('stm: two',), board='el71',
            card=False, **kw):
    with contextlib.redirect_stdout(io.StringIO()):
        return haltest.check(board, log, trace, expect_fail, allow_skip, card, **kw)


class Verdict(unittest.TestCase):
    def test_pass(self):
        failures, summary = verdict(PASSING)
        self.assertEqual(failures, [])
        self.assertEqual(summary, '3 tests, 0 failed, 1 skipped')

    def test_unexpected_skip_fails(self):
        failures, summary = verdict(PASSING, allow_skip=None)
        self.assertEqual(failures, ['skipped 2 - stm: two # SKIP not on this board'])
        self.assertEqual(summary, '3 tests, 0 failed, 1 skipped')

    def test_allowed_skips_per_board(self):
        log = PASSING.replace('stm: two # SKIP not on this board',
                              'dif: GRAM read-back # SKIP no read')
        self.assertEqual(verdict(log, allow_skip=None, board='s75')[0], [])
        self.assertEqual(verdict(log, allow_skip=None, board='el71')[0],
                         ['skipped 2 - dif: GRAM read-back # SKIP no read'])
        log = PASSING.replace('stm: two # SKIP not on this board', 'cfi: cfi write tests # SKIP '
                              'the first data block is not blank')
        self.assertEqual(len(verdict(log, allow_skip=None, board='s68')[0]), 1)

    def test_card_skip_fails_with_a_card(self):
        log = PASSING.replace('stm: two # SKIP not on this board', 'mmci: SD card # SKIP no card')
        self.assertEqual(verdict(log, allow_skip=None)[0], [])
        self.assertEqual(verdict(log, allow_skip=None, card=True)[0],
                         ['skipped 2 - mmci: SD card # SKIP no card'])

    def test_failed_test_is_named(self):
        failures, _ = verdict(FAILING)
        self.assertEqual(failures, ['not ok 2 - fail: deliberately failing assertion'])

    def test_expected_failure(self):
        self.assertEqual(verdict(FAILING, expect_fail=['fail: deliberately failing assertion'])[0],
                         [])
        self.assertEqual(len(verdict(FAILING, expect_fail=['fail: after'])[0]), 1)
        self.assertEqual(len(verdict(PASSING, expect_fail=['stm: one'])[0]), 1)

    def test_panic_names_suite_and_last_test(self):
        log = PASSING.split('# --- vic ---')[0] + '# --- vic ---\nPANIC data abort at pc=a0080000\n'
        failures, _ = verdict(log)
        self.assertEqual(len(failures), 1)
        self.assertIn('PANIC data abort', failures[0])
        self.assertIn("in suite vic, after test 2 'stm: two'", failures[0])

    def test_no_result_line(self):
        failures, _ = verdict(PASSING.split('1..3')[0])
        self.assertEqual(failures, ["no result line (in suite vic, after test 3 'vic: three')"])

    def test_reset(self):
        failures, _ = verdict('TAP version 13\nok 1 - a: b\n' + PASSING)
        self.assertTrue(any('reset' in f for f in failures))

    def test_lost_line(self):
        failures, _ = verdict(PASSING.replace('ok 3 - vic: three\n', 'garbage ok 3 - vic: three\n'))
        self.assertIn('plan 1..3 but 2 tests', failures)

    def test_result_line_must_match(self):
        failures, _ = verdict(PASSING.replace('ok 3 -', 'not ok 3 -'))
        self.assertIn("result line ('PASS', 0) but 1 tests failed", failures)

    def test_no_output(self):
        self.assertIn('no TAP output', verdict('')[0])


class Watchdog(unittest.TestCase):
    def test_intervals(self):
        self.assertEqual([round(i, 6) for i in haltest.wadog_intervals(TRACE)], [1.0, 1.0])

    def test_late_toggle_fails(self):
        late = TRACE.replace('    2.100001', '    3.400001')
        self.assertTrue(any('PM_WADOG' in f for f in verdict(PASSING, trace=late)[0]))

    def test_short_run_is_not_a_failure(self):
        self.assertEqual(verdict(PASSING, trace=TRACE.splitlines()[0])[0], [])

    def test_all_suites_need_an_interval(self):
        self.assertEqual(verdict(PASSING, all_suites=True)[0], [])
        for trace in ('', TRACE.replace('WRITE[4]', 'WR')):
            self.assertEqual(verdict(PASSING, trace=trace, all_suites=True)[0],
                             ['no PM_WADOG interval in the GPIO trace'])


class Suites(unittest.TestCase):
    def test_default_order_starts_with_boot(self):
        names = haltest.default_suites()
        self.assertEqual(names[0], 'boot')
        self.assertEqual(sorted(names[1:]), names[1:])
        self.assertNotIn('fail', names)

    def test_selftests_resolve(self):
        self.assertEqual(haltest.suite_file('fail'), ROOT / 'test/hal/selftest/fail.c')
        self.assertEqual(haltest.suite_file('stm'), ROOT / 'test/hal/suites/stm.c')


if __name__ == '__main__':
    unittest.main()
