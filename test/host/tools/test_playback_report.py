# SPDX-License-Identifier: MIT
import contextlib
import io
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools' / 'video'))
from playback_report import rows  # noqa: E402

SUMMARY = ('up=621.000 video summary: stop H.263 132x176@25.00 ms=18470 segments=1 '
           'decoded=434 shown=176 dropped=258 skipped=24 ui=174 copied=98 direct=76')
TIMING = ('video timing: screen=240x320 audio=AAC hz=22050 channels=1 key_ms=480 '
          'decode_ms=15 late=12 very_late=5 max_late_ms=356')


class PlaybackReport(unittest.TestCase):
    def test_old_log(self):
        row, = rows([SUMMARY], 'old')
        self.assertEqual(row['ui_fps'], '9.42')
        self.assertEqual(row['decoded_fps'], '23.50')
        self.assertEqual(row['drop_pct'], '59.45')
        self.assertEqual(row['direct_pct'], '43.68')
        self.assertNotIn('audio', row)

    def test_adjacent_only(self):
        a, b, c = rows([TIMING, SUMMARY, SUMMARY, TIMING, 'boot', SUMMARY], 'serial')
        self.assertEqual(a['key_ms'], '480')
        self.assertNotIn('key_ms', b)
        self.assertNotIn('key_ms', c)

    def test_truncated(self):
        with contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(list(rows([SUMMARY[:-6]], 'x')), [])
        self.assertIn('x:1', err.getvalue())

    def test_empty(self):
        row, = rows([SUMMARY.replace('ms=18470', 'ms=0').replace('ui=174', 'ui=0')], 'x')
        self.assertEqual(row['decoded_fps'], '')
        self.assertEqual(row['direct_pct'], '')
