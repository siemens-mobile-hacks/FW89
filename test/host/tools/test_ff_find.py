# SPDX-License-Identifier: MIT
"""tools/re/ff_find.py: word patterns with wildcards."""
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parents[3] / 'tools/re/ff_find.py'


class Find(unittest.TestCase):
    def test_wildcards(self):
        with tempfile.NamedTemporaryFile() as f:
            f.write(struct.pack('<5I', 0x11, 5, 0x11, 0x22, 0x33))
            f.flush()
            for words, hits in (('0x11 0x22', '1 hits: 0xa0000008'), ('? 0x11 0x22', '1 hits: 0xa0000004'),
                                ('0x11 ? 0x33', '1 hits: 0xa0000008'), ('? ? 0x11', '1 hits: 0xa0000000'),
                                ('? 0x11 ? 0x33', '1 hits: 0xa0000004'), ('0x33 ?', '0 hits: ')):
                with self.subTest(words=words):
                    r = subprocess.run([sys.executable, TOOL, f'{f.name}:0xA0000000', '--', *words.split()],
                                       capture_output=True, text=True, check=True)
                    self.assertEqual(r.stdout.split(': ', 1)[1].rstrip('\n'), hits)


if __name__ == '__main__':
    unittest.main()
