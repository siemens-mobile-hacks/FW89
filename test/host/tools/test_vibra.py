# SPDX-License-Identifier: MIT
"""Test ROM-to-EELITE conversion with synthetic rows and a local verification digest."""
import hashlib
from pathlib import Path
import struct
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools/re'))
import vibra


class Vibra(unittest.TestCase):
    def test_fallback(self):
        row = struct.pack('<BxHH5sx', 5, 3400, 200, bytes([99, 76, 60, 51, 33]))
        table = row * 5
        expected = bytes([0, 5]) + bytes(8) + bytes([5, 13, 72, 0, 200, 99, 76, 60, 51, 33]) * 5
        with patch.object(vibra, 'DIGEST', hashlib.sha256(table).hexdigest()):
            self.assertEqual(vibra.extract(row + b'gap' + table), expected)
            self.assertIsNone(vibra.extract(table[:-1]))
            self.assertIsNone(vibra.extract(table[:-1] + b'!'))
