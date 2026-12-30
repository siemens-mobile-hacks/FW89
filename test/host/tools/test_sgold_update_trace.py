# SPDX-License-Identifier: MIT
"""Large SGOLD update traces share the reset and flash checks."""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / 'test/emu'), str(ROOT / 'tools/emu')]
from sgold_update import UpdateTrace, stock_restart as sr  # noqa: E402


def write(when, block, address, value):
    return f'[{when}] [{block}] WRITE[4] {address:08X}: {value:08X}\n'


def reset(two=False):
    steps = sr.TAIL[:4] + (sr.CS2 if two else []) + sr.TAIL[4:]
    for address, value in steps:
        yield write(3, 'SCU', sr.WDTCON0, 0)
        yield write(3, 'X', address, value)


class UpdateTraceTest(unittest.TestCase):
    def test_first_reset_after_last_probe(self):
        def lines():
            yield write(1, 'GPIO', sr.PM_WADOG, 0)
            yield 'cmd read cfi (98)\n'
            yield 'unlock block A00A0000\n'
            yield 'cmd read cfi (98)\n'
            yield 'unlock block A00C0000\n'
            yield from reset()
            self.fail('scanned past reset')

        trace = UpdateTrace(False, 32 << 20)
        self.assertEqual(sr.problems_of(trace.read(lines())), [])
        self.assertTrue(trace.probed)
        self.assertEqual(trace.opened, [0xC0000])

    def test_spansion(self):
        trace = UpdateTrace(True, 32 << 20)
        writes = trace.read([write(1, 'GPIO', sr.PM_WADOG, sr.DATA), write(2.8, 'GPIO', sr.PM_WADOG, 0),
                             write(2.9, 'PMIC', 0x0E, 4), 'configuration register: 1FC0\n', 'PPB\n',
                             'CFI query mode\n', 'DYB A0040000: unprotected\n', 'DYB A0040000: protected\n',
                             *reset(two=True)])
        self.assertEqual(sr.problems_of(writes), ['PM_WADOG 0.200 s old', 'PMIC switch-off asked for'])
        self.assertEqual(trace.config, {'1FC0'})
        self.assertEqual(trace.other, 'PPB')
        self.assertEqual(trace.opened, [0x40000])
        self.assertEqual(trace.closed, trace.opened)

    def test_missing_steps(self):
        trace = UpdateTrace(False, 32 << 20)
        self.assertIsNone(trace.read(['flash activity\n']))
        self.assertFalse(trace.probed)
        self.assertIn('steps ', sr.problems_of(trace.read(list(reset())[2:]))[0])
