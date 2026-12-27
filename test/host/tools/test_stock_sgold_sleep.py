# SPDX-License-Identifier: MIT
"""tools/re/stock_sgold_sleep.py on FW89's own routine, assembled here: the stocks' steps pass, and each
change of a value, an order or a wait doesn't. Skipped without arm-none-eabi-gcc."""

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / 'hal/src/sccu/sccu_sgold.c'


@unittest.skipUnless(shutil.which('arm-none-eabi-gcc'), 'no arm-none-eabi-gcc')
class SgoldSleep(unittest.TestCase):
    def check(self, old='', new=''):
        text = SOURCE.read_text()
        if old:
            self.assertEqual(text.count(old), 1, old)
            text = text.replace(old, new)
        with tempfile.TemporaryDirectory() as tmp:
            source, elf = Path(tmp, 'sccu_sgold.c'), Path(tmp, 'sleep.elf')
            source.write_text(text)
            includes = [f'-I{ROOT / d}' for d in ('hal/src/sccu', 'hal/include', 'hal/regs', 'third_party/bsp/lib/gen')]
            subprocess.run(['arm-none-eabi-gcc', '-mcpu=arm926ej-s', '-marm', '-std=gnu11', '-nostdlib',
                            '-Wl,-Ttext=0x01000000,-e,0', *includes, '-o', elf, source], check=True)
            return subprocess.run([sys.executable, ROOT / 'tools/re/stock_sgold_sleep.py', '--elf', elf],
                                  stdout=subprocess.PIPE, text=True).returncode

    def test_fw89(self):
        self.assertEqual(self.check(), 0)

    def test_value(self):
        self.assertEqual(self.check('", #0x110000\\n', '", #0x100000\\n'), 1)

    def test_order(self):
        steps = 'SLEEP_FRAMES\n        SDRAM_IN(end)'
        self.assertEqual(self.check(steps, 'SDRAM_IN(end)\n        SLEEP_FRAMES'), 1)

    def test_cache(self):
        self.assertEqual(self.check('DCACHE_OFF("c14")', 'DCACHE_OFF("c10")'), 1)

    def test_group(self):
        self.assertEqual(self.check('"streq " R(con1)', '"str " R(con1)'), 1)


if __name__ == '__main__':
    unittest.main()
