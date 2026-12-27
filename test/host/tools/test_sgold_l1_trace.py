# SPDX-License-Identifier: MIT
"""tools/re/sgold_l1_trace.py on traces made up here: the DSP's clock between paging blocks, and that a
command only one of the two sends is told."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/re'))
import sgold_l1_trace as t  # noqa: E402

ON, OFF = 0x2000E172, 0x1000E177


def trace(on, first=0x0101, late=False):
    """A paging block every half second, the clock on for ON seconds, before or (LATE) after the command."""
    lines = []
    for i in range(24):
        at = i * .5
        clock, send = at + (.002 if late else 0), at + .001
        ops = [(clock, 'CGU', 0xF45000AC, ON), (send - .0001, 'DSP', 0xF600100A, 7),
               (send - .0001, 'DSP', 0xF600100C, first), (send, 'DSP', 0xF600001C, 1),
               (at + on, 'CGU', 0xF45000AC, OFF)]
        lines += [f'[{when:14.9f}] [{unit}] WRITE[4] {address:08X}: {value:08X} (X)'
                  for when, unit, address, value in sorted(ops)]
    with tempfile.NamedTemporaryFile('w', suffix='.trace') as f:
        f.write('\n'.join(lines))
        f.flush()
        return t.read(f.name)


def report(ours, stock=None):
    with contextlib.redirect_stdout(io.StringIO()) as out:
        n = t.report(stock or trace(.01), ours)
    return n, out.getvalue()


class Trace(unittest.TestCase):
    def test_same(self):
        n, out = report(trace(.01))
        self.assertEqual(n, 0, out)
        self.assertIn('the stock 2.0 %, FW89 2.0 %', out)

    def test_a_frame_longer(self):
        self.assertEqual(report(trace(.0146))[0], 0)

    def test_clock_stays_on(self):
        self.assertEqual(report(trace(.1))[0], 1)

    def test_command_to_a_stopped_dsp(self):
        n, out = report(trace(.012, late=True))
        self.assertGreater(n, 20, out)

    def test_another_command(self):
        n, out = report(trace(.01, first=0x0202))
        self.assertGreater(n, 0, out)


if __name__ == '__main__':
    unittest.main()
