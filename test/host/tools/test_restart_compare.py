# SPDX-License-Identifier: MIT
"""FW89's reset next to an SGOLD stock's, both executed (tools/re/stock_restart.py --code). Runs only
where a developer has installed Unicorn (GPL-2.0, optional, not part of FW89), set FW89_STOCK_DUMPS (a
directory of the owner's fullflashes) and built the SGOLD image, whose updater holds the image's
hal_scu_reset(); else ctest shows it as skipped. The tool by itself takes any dumps and ELFs."""
import importlib.util
import os
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/re'))
import stock_restart as sr  # noqa: E402

DUMPS = os.environ.get('FW89_STOCK_DUMPS')
ELF = ROOT / 'build/sgold-132x176/updater/updater.elf'


@unittest.skipUnless(importlib.util.find_spec('unicorn'),
                     'Unicorn is not installed (optional, not part of FW89): nothing was compared')
@unittest.skipUnless(DUMPS, 'FW89_STOCK_DUMPS not set: nothing was compared')
@unittest.skipUnless(ELF.exists(), 'the SGOLD image is not built: nothing was compared')
class RestartCompareTest(unittest.TestCase):
    def test_same(self):
        dump = next(p for p in sorted(Path(DUMPS).glob('*.bin'))
                    if sr.stock_light.phone_of(p) == 's66')
        data, elf = dump.read_bytes(), sr.elf_of(ELF)
        state = {'pin': 1, 'edge': 'fresh', 'dies': 2}
        stock = sr.stock_reset(data, state)[0].result()
        self.assertEqual(sr.fw89_reset(elf, state, False), stock)
        busap = struct.pack('<I', 0x88F21000)
        self.assertTrue(any(busap in content for _, content in elf[1]))
        wrong = elf[0], [(va, content.replace(busap, struct.pack('<I', 0x88F21001)))
                         for va, content in elf[1]]
        self.assertNotEqual(sr.fw89_reset(wrong, state, False), stock)


if __name__ == '__main__':
    unittest.main()
