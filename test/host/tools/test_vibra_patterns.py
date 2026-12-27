# SPDX-License-Identifier: MIT
"""The stock's vibration patterns from a fullflash (tools/re/vibra_patterns.py), with made-up ones."""
import hashlib
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools/re'))
import vibra_patterns as v


def seff(*records):
    return b'SEFF' + b''.join(struct.pack('>IHBB', d, 0, k, s) for d, k, s in records)


def tune(notes, beat=120, style='S1'):
    return (f'BEGIN:IMELODY\r\nVERSION:1.2\r\nFORMAT:CLASS1.0\r\nBEAT:{beat}\r\nSTYLE:{style}\r\n'
            f'MELODY:({notes}@0)\r\nEND:IMELODY\r\n').encode()


# On at 80 at once, a light's record, a pause after 100 ms, the end 50 ms later.
PULSE = seff((0, 0xfe, 80), (40, 3, 100), (60, 0xfe, 0), (50, 0xff, 0))
TUNE = tune('*4c2*4b3r3')


def table(**files):
    return {int(n[1:]): (n, len(raw), hashlib.sha256(raw).hexdigest()) for n, raw in files.items()}


class Patterns(unittest.TestCase):
    def test_seff(self):
        steps = v.seff_steps(PULSE)
        self.assertEqual(steps[-1], (v.SEFF_GAP, 0))
        on = sum(t for t, s in steps if s == 80)
        self.assertEqual({s for _, s in steps}, {80, 0})
        self.assertEqual(on, v.ticks(40) + v.ticks(60) + 1)

    def test_seff_broken(self):
        for raw in (b'SEFX' + PULSE[4:], PULSE[:-8], seff((0, 0xff, 0)), seff((0, 0xfe, 101), (9, 0xff, 0)),
                    seff((0, 0x20, 1), (9, 0xff, 0)), seff((70000, 0xfe, 1), (9, 0xff, 0))):
            with self.assertRaises(ValueError):
                v.seff_steps(raw)

    def test_tune(self):
        # The lowest note is no strength at all, the highest full; a rest is a pause.
        self.assertEqual(v.tune_steps(TUNE),
                         [(v.ticks(500), 0), (v.ticks(250), 100), (v.ticks(250) + 1, 0)])
        for raw in (tune('*4c2', beat=90), tune('*4c2', style='S0'), tune('*4c2V9'), tune('')):
            with self.assertRaises(ValueError):
                v.tune_steps(raw)

    def test_find(self):
        files = table(n2=PULSE)
        plain = b'\xff' * 99 + b'SEFF not this one' + PULSE + b'\0' * 64
        self.assertEqual(v.find(plain, files, b'SEFF'), {2: PULSE})
        halves = b''.join(PULSE[i:i + v.HALF].ljust(v.HALF, b'\0') + b'\xff' * v.HALF
                          for i in range(0, len(PULSE), v.HALF))
        self.assertEqual(v.find(b'\0' * 2 * v.HALF + halves, files, b'SEFF'), {2: PULSE})
        self.assertEqual(v.find(plain.replace(PULSE[-9:], b'!' * 9), files, b'SEFF'), {})

    def build(self, data, files):
        said = []
        with tempfile.TemporaryDirectory() as d, patch.object(v, 'SEFF', files), \
                patch.dict(os.environ, {'FW89_FULLFLASH_EL71': f'{d}/dump'}, clear=True):
            Path(d, 'dump').write_bytes(data)
            v.generate(['el71', 's75'], Path(d), said.append)
            return Path(d, v.HEADER).read_text(), said

    def test_generate(self):
        other = seff((0, 0xfe, 30), (100, 0xfe, 0), (0, 0xff, 0))
        files = table(n2=PULSE, n3=other)
        text, said = self.build(PULSE + b'gap' + other, files)
        self.assertEqual(said, [])
        self.assertIn('{2, ', text)
        self.assertIn('{3, ', text)
        # Without a file the image is built, and the log names it.
        text, said = self.build(PULSE, files)
        self.assertNotIn('pattern_3', text)
        self.assertRegex(said[0], 'WARNING.*n3')
        text, said = self.build(b'', files)
        self.assertNotIn('vibra_step', text)
        self.assertIn('{0, 0, 0}', text)


if __name__ == '__main__':
    unittest.main()
