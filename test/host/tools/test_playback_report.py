# SPDX-License-Identifier: MIT
import contextlib
import io
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools' / 'video'))
from playback_report import rows, stages  # noqa: E402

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

    def test_stages(self):
        stage = 'video stage: key n=2 total_us=301 p95_le_us=210 max_us=210'
        profile = ('video h263: stages=1 read_bytes=42 lag0_us=5000 lag1_us=0 '
                   'lag2_us=0 lag3_us=0')
        row, = stages([stage, 'powerd: charging', profile, TIMING, SUMMARY], 'test')
        self.assertEqual(row['avg_us'], '150.50')
        self.assertEqual(row['forward_ms'], '')
        clocks = profile + ' forward_ms=7 back_ms=3'
        timed, = stages([stage, clocks, TIMING, SUMMARY], 'test')
        self.assertEqual((timed['forward_ms'], timed['back_ms']), ('7', '3'))
        self.assertEqual(row['line'], 5)
        self.assertEqual(row['audio'], 'AAC')
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertFalse(list(stages([stage, profile.replace('stages=1', 'stages=2'),
                                          TIMING, SUMMARY, SUMMARY], 'test')))
