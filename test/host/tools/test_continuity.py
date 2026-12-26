# SPDX-License-Identifier: MIT
"""The continuity check finds every kind of break a player can make, and nothing in clean sound."""
import sys
import unittest
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools/emu'))
import audio  # noqa: E402
import continuity  # noqa: E402

RATE = 48000


class Continuity(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ref = continuity.noise(12, 44100)
        rng = np.random.default_rng(5)
        x = audio.resample(cls.ref[int(1.5 * 44100):int(9 * 44100)], 44100, RATE)
        cls.x = np.concatenate((np.zeros(RATE // 2), 0.4 * x + 0.002 * rng.standard_normal(len(x)),
                                np.zeros(RATE)))
        cls.at = 3 * RATE + 123

    def follow(self, x):
        return continuity.follow(x[:, None], RATE, self.ref, 44100)

    def one(self, x, kinds, ms):
        r = self.follow(x)
        self.assertEqual(len(r.events), 1, r)
        self.assertIn(r.events[0].kind, kinds)
        self.assertAlmostEqual(r.events[0].ms, ms, delta=0.1)
        self.assertAlmostEqual(r.events[0].at, self.at / RATE, delta=0.03)
        self.assertGreater(r.played, 7.3)

    def test_clean(self):
        r = self.follow(self.x)
        self.assertEqual(r.events, [], r)
        self.assertAlmostEqual(r.first, 1.5, delta=0.02)
        self.assertAlmostEqual(r.played, 7.5, delta=0.05)
        self.assertLess(abs(r.ppm), 30)

    def test_silence_put_in(self):
        for ms in (3, 7.25, 60, 700):
            with self.subTest(ms=ms):
                n = int(ms * RATE / 1000)
                self.one(np.insert(self.x, self.at, np.zeros(n)), ('silence',), n * 1000 / RATE)

    def test_skipped(self):
        for n in (40, 348, 5000):
            with self.subTest(n=n):
                self.one(np.delete(self.x, slice(self.at, self.at + n)), ('skipped',), n * 1000 / RATE)

    def test_repeated(self):
        for n in (40, 348, 5000):
            with self.subTest(n=n):
                self.one(np.insert(self.x, self.at, self.x[self.at - n:self.at]), ('repeated',),
                         n * 1000 / RATE)

    def test_zeroed(self):
        """Sound replaced by silence without a shift, down to a part of a step."""
        for ms in (1.5, 7.25):
            with self.subTest(ms=ms):
                x = self.x.copy()
                x[self.at:self.at + int(ms * RATE / 1000)] = 0
                r = self.follow(x)
                self.assertEqual(len(r.events), 1, r)
                self.assertIn(r.events[0].kind, ('quiet', 'damaged'))

    def test_speed(self):
        r = self.follow(audio.resample(self.x[:, None], RATE, RATE * 1.0005))
        self.assertEqual(r.events, [], r)
        self.assertAlmostEqual(r.ppm, -500, delta=40)

    def test_other_sound(self):
        r = self.follow(audio.mono(continuity.noise(5, RATE, seed=9)))
        self.assertEqual([e.kind for e in r.events], ['lost'])


if __name__ == '__main__':
    unittest.main()
