# SPDX-License-Identifier: MIT
"""tools/re/stock_accessory.py: its reading of a trace, which test/emu/sgold_accessory.py uses too,
and the stocks' code tables. The tables run only where a developer has installed Unicorn (GPL-2.0,
optional, not part of FW89) and set FW89_STOCK_DUMPS."""
import importlib.util
import os
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/re'))
import stock_accessory as sa  # noqa: E402

DUMPS = os.environ.get('FW89_STOCK_DUMPS')
CTS_EDGE, RTS_DCD = 0xF4100014, {sa.RTS: 0xF4000018, sa.DCD: 0xF4100018}


def pin(t, n, v):
    return t, 0xF4300020 + 4 * n, v


def stereo(settle=0.21, low=0.0102, end=()):
    return [pin(1.0, sa.TX, 0x700), pin(1 + settle, sa.TX, 0x500),
            pin(1 + settle + low, sa.TX, 0x700),
            *[pin(1.3, n, 0x100) for n in (sa.RX, sa.RTS, sa.CTS, sa.DCD)],
            pin(1.31, sa.RTS, 3), (1.32, RTS_DCD[sa.RTS], 0x100), (1.32, RTS_DCD[sa.DCD], 0),
            pin(1.33, sa.CTS, 3), (1.34, CTS_EDGE, 0x301), *end]


class TraceTest(unittest.TestCase):
    def problems(self, writes, name='stereo'):
        return sa.sequence_problems(name, sa.sequence_of(writes))

    def test_stock(self):
        self.assertEqual(self.problems(stereo()), [])

    def test_wrong(self):
        self.assertIn('AC_TX low 0.005 s', self.problems(stereo(low=0.005))[0])
        self.assertIn('after the plug', self.problems(stereo(settle=0.1))[0])
        self.assertIn('pins', self.problems(stereo(end=[pin(1.4, sa.TX, 0x210)]))[0])
        self.assertIn('edges', self.problems(stereo(end=[(1.4, CTS_EDGE, 0x101)]))[0])
        self.assertEqual(len(self.problems(stereo(), 'mono')), 2)
        self.assertTrue(self.problems([]))


@unittest.skipUnless(importlib.util.find_spec('unicorn') and DUMPS,
                     'needs Unicorn and FW89_STOCK_DUMPS')
class TableTest(unittest.TestCase):
    def test_every_stock(self):
        phones = set()
        for dump in sorted(Path(DUMPS).glob('*.bin')):
            data = dump.read_bytes()
            if not (at := sa.table_routines(data)):
                continue
            self.assertEqual(len(at), 1, dump.name)
            self.assertEqual(sa.table_problems(sa.table_of(data, at[0])), [], dump.name)
            phones.add(sa.stock_light.phone_of(dump))
        self.assertGreaterEqual(len(phones), 14)


if __name__ == '__main__':
    unittest.main()
