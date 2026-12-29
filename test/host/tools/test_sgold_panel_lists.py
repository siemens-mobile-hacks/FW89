# SPDX-License-Identifier: MIT
"""What the SGOLD display driver sends for the reduced mode and the periodic register list
(FW89_PANEL_LISTS, the program of test/host/hal/fake/test_sgold_panel_lists.c) is what
tools/re/stock_panel_rest.py says the stocks send, which its --check compares with the dumps."""
import errno
import os
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/re'))
import stock_panel_rest as rest  # noqa: E402

NOTHING = (-errno.ENOTSUP, -errno.EAGAIN)


@unittest.skipUnless(os.environ.get('FW89_PANEL_LISTS'), 'FW89_PANEL_LISTS not set')
class PanelListsTest(unittest.TestCase):
    def test_lists(self):
        text = subprocess.run([os.environ['FW89_PANEL_LISTS']], check=True, capture_output=True,
                              text=True).stdout
        seen = set()
        for line in text.splitlines():
            code, case, result, *words = line.split()
            code, result, words = int(code, 16), int(result), [int(w, 16) for w in words]
            tables = rest.WORDS if case in ('reduced', 'full') else rest.REFRESH
            want = (rest.OFF.get(code, []) if case == 'off'
                    else tables.get(code, ([], []))[case in ('full', 'refresh-reduced')])
            seen.add(code)
            with self.subTest(code=f'{code:02X}', case=case):
                if code == 0x32 and 'refresh' in case:
                    want = [0x26, 4, 0x3A, 5]  # not the stock's: it starts the panel again
                self.assertEqual(words, want)
                self.assertIn(result, (0,) if want else NOTHING)
        self.assertGreaterEqual(seen, set(rest.WORDS) | set(rest.REFRESH) | set(rest.OFF))


if __name__ == '__main__':
    unittest.main()
