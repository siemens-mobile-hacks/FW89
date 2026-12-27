# SPDX-License-Identifier: MIT
"""tools/re/stock_dsp_stream.py on made-up fullflashes, and the board data it checks against."""
import hashlib
import struct
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools/re'))
import stock_dsp_stream as tool  # noqa: E402


def stream(records):
    return (b''.join(struct.pack('<3H', 0, 0x100 * n, 0x100) + bytes([n]) * 0x200 for n in range(records))
            + struct.pack('<2H', 2, 0x20))


class StockDspStream(unittest.TestCase):
    def test_every_board(self):
        import boardgen
        self.assertEqual(set(tool.R65_DSP_STREAM), set(boardgen.R65))
        self.assertEqual({len(sha) for sha in tool.R65_DSP_STREAM.values()}, {64})

    def test_check(self):
        good, old = stream(12), stream(11)
        flash = bytearray(b'\xff' * 0x8000)
        flash[0x210:0x214] = b'C65\0'
        flash[0x1002:0x1002 + len(good)] = good
        flash[0x4000:0x4000 + len(stream(2))] = stream(2)
        with mock.patch.dict(tool.R65_DSP_STREAM, c65=hashlib.sha256(good).hexdigest()):
            lines, problem = tool.report(bytes(flash))
            self.assertEqual([ln.split()[:3] for ln in lines], [['C65', 'A0001002', str(len(good))]])
            self.assertIsNone(problem)
            flash[0x1002:0x4000] = old + b'\xff' * (0x4000 - 0x1002 - len(old))
            lines, problem = tool.report(bytes(flash))
            self.assertEqual(len(lines), 1)
            self.assertIn('not in this version', problem)
            flash[0x210] = ord('X')
            self.assertIn('no SGOLD board', tool.report(bytes(flash))[1])


if __name__ == '__main__':
    unittest.main()
