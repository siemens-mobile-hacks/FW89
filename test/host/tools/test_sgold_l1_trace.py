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


def trace(on, first=0x0101, late=False, read=None):
    """A paging block every half second, the clock on for ON seconds, before or (LATE) after the command.
    READ: a read of the DSP that long after the block's start."""
    lines = []
    for i in range(24):
        at = i * .5
        clock, send = at + (.002 if late else 0), at + .001
        ops = [(clock, 'CGU', 0xF45000AC, ON), (send - .0001, 'DSP', 0xF600100A, 7),
               (send - .0001, 'DSP', 0xF600100C, first), (send, 'DSP', 0xF600001C, 1),
               (at + on, 'CGU', 0xF45000AC, OFF)]
        if read:
            ops.append((at + read, 'DSP', 0xF6001104, None))
        lines += [f'[{when:14.9f}] [{unit}] {"READ" if value is None else "WRITE"}[4] {address:08X}: {value or 0:08X} (X)'
                  for when, unit, address, value in sorted(ops, key=lambda op: op[0])]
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

    def test_read_without_clock(self):
        self.assertEqual(report(trace(.01, read=.005))[0], 0)
        self.assertEqual(report(trace(.01, read=.1))[0], 1)

    def test_strobe_left_alone(self):
        stock, ours = trace(.01), trace(.01)
        stock.strobes['set before'] = ours.strobes['not set'] = 3
        self.assertEqual(report(ours, stock)[0], 2)

    def test_asleep(self):
        stock, ours = trace(.01), trace(.01)
        stock.sleeps = [(0.0, True)]
        self.assertEqual(report(ours, stock)[0], 1)
        ours.sleeps = [(0.0, True)]
        self.assertEqual(report(ours, stock)[0], 0)

    def test_burst_without_correction(self):
        """One burst of a SACCH period has the profile's own top. Only the stock may send it."""
        def ramp(top):
            return (0, *[203] * 14, 935, top, 0), (0, top, 869, *[0] * 15)

        both, corrected, plain = {ramp(1007): 77, ramp(953): 3}, {ramp(1007): 80}, {ramp(953): 80}
        for theirs, ours, n in ((both, corrected, 0), (corrected, both, 1), (both, plain, 1),
                                ({ramp(1007): 40, ramp(953): 40}, corrected, 1), (both, {ramp(980): 80}, 3)):
            a, b = trace(.01), trace(.01)
            a.ramps.update(theirs)
            b.ramps.update(ours)
            self.assertEqual(report(b, a)[0], n, (theirs, ours))

    def test_another_command(self):
        n, out = report(trace(.01, first=0x0202))
        self.assertGreater(n, 0, out)


if __name__ == '__main__':
    unittest.main()
