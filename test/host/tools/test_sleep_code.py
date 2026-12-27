# SPDX-License-Identifier: MIT
"""tools/check_sleep_code.py: which loads and stores it lets run while SDRAM refreshes itself."""

import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('check_sleep_code', ROOT / 'tools/check_sleep_code.py')
check_sleep_code = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check_sleep_code)

HEAD = """
00089788 <routine>:
   89788:\tpush\t{r4, r5, lr}
   8978c:\tldr\tr5, [pc, #56]\t@ 897cc <routine+0x44>
   89790:\tldr\tr4, [pc, #56]\t@ 897d0 <routine+0x48>
   89794:\tmcr\t15, 0, r3, cr7, cr10, {4}
   89798:\tmov\tr2, #-268435456\t@ 0xf0000000
   8979c:\tstr\tr3, [r2, #64]\t@ 0x40
   897a0:\tldr\tr3, [r4, #168]\t@ 0xa8
"""
TAIL = """
   897b0:\tmov\tr2, #-268435456\t@ 0xf0000000
   897b4:\tstr\tr3, [r2, #64]\t@ 0x40
   897b8:\tstr\tr3, [r1]
   897bc:\tpop\t{r4, r5, pc}
   897cc:\t.word\t0x00081234
   897d0:\t.word\t0xf4500000
"""


class SleepCode(unittest.TestCase):
    def errors(self, *middle):
        lines = [f'   {0x897A4 + 4 * i:x}:\t{line}' for i, line in enumerate(middle)]
        return check_sleep_code.check(HEAD + '\n'.join(lines) + TAIL)

    def test_devices(self):
        self.assertEqual(self.errors('mov\tr2, #-167772160', 'orr\tr2, r2, #4194304', 'ldr\tr3, [r2, #248]'), [])

    def test_sram(self):
        self.assertEqual(len(self.errors('str\tr3, [r5]', 'ldr\tr3, [r5, #8]')), 2)

    def test_literal(self):
        self.assertEqual(len(self.errors('ldr\tr3, [pc, #32]')), 1)

    def test_stack(self):
        self.assertEqual(len(self.errors('str\tr3, [sp, #4]', 'push\t{r3}')), 2)

    def test_lost_base(self):
        self.assertEqual(len(self.errors('and\tr2, r3, #196608', 'ldr\tr3, [r2]')), 1)

    def test_places(self):
        good = '00089788 t sleep_routine\n00084000 b g_l1\n00088000 b g_l2\na8040000 b g_l2dyn\n'
        self.assertEqual(check_sleep_code.check_places(good), [])
        self.assertEqual(len(check_sleep_code.check_places(good.replace('00088000', 'a8041000'))), 1)
        self.assertEqual(len(check_sleep_code.check_places(good.replace('00084000 b g_l1\n', ''))), 1)
        self.assertEqual(check_sleep_code.check_places('a0000000 T main\n'), [])

    def test_copied(self):
        self.assertEqual(len(check_sleep_code.check_places('a0000000 T sgold_sleep_routine\n')), 2)
        inside = '   100:\tb\t104 <r+0x4>\n   104:\tbx\tlr\n'
        self.assertEqual(check_sleep_code.check_branches(inside), [])
        self.assertEqual(len(check_sleep_code.check_branches(inside.replace('b\t104 <r+0x4>', 'blne\t2000 <memcpy>'))), 1)

    def test_nothing_checked(self):
        self.assertEqual(len(check_sleep_code.check('')), 1)


if __name__ == '__main__':
    unittest.main()
