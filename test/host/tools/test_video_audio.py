# SPDX-License-Identifier: MIT
"""Continuity checks for the video player's two-tone emulator capture."""
import sys
import unittest
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'emu'))
from video_test import stereo_span  # noqa: E402


class StereoSpan(unittest.TestCase):
    def test_speaker_fade(self):
        # Observed S75 levels around the first crossing, relative to threshold.
        left = np.array([0.84, 0.95, 1.001, 0.99, 1.07, 1.07, 1.21]) * 0.18
        right = np.ones_like(left)
        self.assertEqual(stereo_span([left, right], True).tolist(), [True] * 5)
        self.assertFalse(stereo_span([left, right], False).all())
        left[3] = 0
        self.assertFalse(stereo_span([left, right], True).all())

    def test_mixed_opus_onset(self):
        left = np.array([0.19, 0.16, 0.20, 0.30, 0.25, 0.40])
        right = np.ones_like(left)
        self.assertEqual(stereo_span([left, right], True, opus=True).tolist(), [True] * 3)
        left[4] = 0.179
        self.assertFalse(stereo_span([left, right], True, opus=True).all())
        self.assertFalse(stereo_span([left, right], False, opus=True).all())

    def test_gaps(self):
        for index in (1, 2, 3, 44, 450):
            left = np.ones(500)
            right = np.ones(500)
            right[index] = 0 if index < 3 else 0.179
            self.assertFalse(stereo_span([left, right], True).all())
            self.assertFalse(stereo_span([left, right], False).all())

    def test_missing_channel(self):
        for gain in (0, 0.01):
            self.assertEqual(stereo_span([np.ones(500), np.full(500, gain)], True).size, 0)
