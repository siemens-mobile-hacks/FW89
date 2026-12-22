# SPDX-License-Identifier: MIT
"""audiod's player on direct output (doc/mp3-dsp.md) with the C models of the DSP's MP3, AAC and
FLAC decoders: queues, a changed next track, pauses and seeks, as the phone plays them. Each
sequence must play what the plain queue plays, sample for sample.

Environment: AUDIOD_SEQ (the tool), FW89_AUDIO_WORK (scratch).
"""
import os
import re
import shutil
import subprocess
import unittest
from pathlib import Path

import numpy as np

from test_audiod_render import audio, write_wav

SEQ = os.environ.get('AUDIOD_SEQ')
WORK = Path(os.environ.get('FW89_AUDIO_WORK', '/tmp')) / 'audiod-seq'
RATE = 44100
STOPPED, PLAYING, PAUSED = 0, 1, 2
# Without PNS: a seek doesn't rewind the decoder's noise generator.
ENCODERS = {
    'mp3': ['lame', '--quiet', '-b', '128', '{src}', '{out}'],
    'm4a': ['ffmpeg', '-nostdin', '-v', 'error', '-y', '-i', '{src}', '-c:a', 'aac', '-b:a', '128k',
            '-aac_pns', '0', '{out}'],
    'flac': ['flac', '-s', '-f', '{src}', '-o', '{out}'],
}
FORMATS = [f for f, cmd in ENCODERS.items() if shutil.which(cmd[0])]


def tone(freq, seconds, rate=RATE):
    t = np.arange(int(rate * seconds)) / rate
    left = 0.4 * np.sin(2 * np.pi * freq * t)
    return np.stack([left, 0.5 * left], 1)


class Result:
    def __init__(self, text, x, rate):
        self.x, self.rate = x, rate
        lines = [dict(re.findall(r'(\w+)=(-?\d+|\w+)', line)) for line in text.splitlines()]
        self.events = [e for e in lines if 'event' in e]
        self.steps = [s for s in lines if 'state' in s]
        self.direct = int(lines[-1]['direct_frames'])
        self.text = text

    def last(self, key):
        return int(self.steps[-1][key])

    def names(self):
        return [e['event'] for e in self.events]


def play(*commands):
    out = WORK / 'out.wav'
    r = subprocess.run([SEQ, str(out), *commands], capture_output=True, text=True, timeout=120)
    if r.returncode:
        raise AssertionError(f'{commands}: exit {r.returncode}\n{r.stdout}\n{r.stderr}')
    rate, x = audio.read_wav(out)
    return Result(r.stdout, x, rate)


@unittest.skipUnless(SEQ, 'AUDIOD_SEQ not set')
class Sequences(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        shutil.rmtree(WORK, ignore_errors=True)
        WORK.mkdir(parents=True)
        for name, freq, seconds in (('a', 700, 0.8), ('b', 1000, 1.5), ('c', 2500, 0.7)):
            src = WORK / f'{name}.wav'
            write_wav(src, RATE, tone(freq, seconds))
            for fmt in FORMATS:
                cmd = [w.format(src=src, out=WORK / f'{name}.{fmt}') for w in ENCODERS[fmt]]
                subprocess.run(cmd, check=True)

    def files(self, fmt):
        return [str(WORK / f'{n}.{fmt}') for n in 'abc']

    def assertPlayed(self, r, want):
        """Everything went to the end on direct output, as in the plain queue."""
        self.assertEqual(r.steps[-1]['idle'], '0', r.text)
        self.assertEqual(r.last('state'), STOPPED)
        self.assertNotIn('error', r.names())
        self.assertEqual(r.names().count('end'), 2)
        self.assertEqual(r.direct, len(r.x))
        self.assertEqual(len(r.x), len(want.x))
        self.assertTrue(np.array_equal(r.x, want.x))

    def test_changed_next(self):
        """The next track changes after the decoder has gone on into it: replaced, cancelled, and
        both again and again. None of the removed track may play (M11)."""
        for fmt in FORMATS:
            a, b, c = self.files(fmt)
            want = play(f'open={a}', f'next={c}', 'play', 'idle')
            self.assertPlayed(want, want)
            self.assertAlmostEqual(len(want.x) / RATE, 1.5, delta=0.06)
            into_b = f'decoded={int(0.8 * RATE) + 8192}'
            again = f'decoded={int(0.8 * RATE) + 3 * 8192}'
            for name, steps in {
                'replace': (f'next={b}', into_b, f'next={c}', 'play'),
                'cancel': (f'next={b}', into_b, 'cancel', f'next={c}', 'play'),
                'repeat': (f'next={b}', into_b, f'next={c}', 'cancel', f'next={b}', again, 'cancel',
                           f'next={c}', 'play'),
                'paused': (f'next={b}', 'limit=11025', 'play', 'played=11025', into_b, 'pause',
                           f'next={c}', 'release', 'play'),
                'seek': (f'next={b}', into_b, 'cancel', 'seek=0', f'next={c}', 'play'),
                'playing': (f'next={b}', 'limit=11025', 'play', 'played=11025', into_b, 'cancel',
                            f'next={c}'),
            }.items():
                with self.subTest(fmt=fmt, case=name):
                    self.assertPlayed(play(f'open={a}', *steps, 'idle'), want)

    def test_cancelled_next(self):
        """Without a new next track the current one plays to its end and stops."""
        for fmt in FORMATS:
            a, b, _ = self.files(fmt)
            with self.subTest(fmt=fmt):
                want = play(f'open={a}', 'play', 'idle')
                r = play(f'open={a}', f'next={b}', f'decoded={int(0.8 * RATE) + 8192}', 'cancel',
                         'play', 'idle')
                self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED))
                self.assertEqual(r.names().count('end'), 1)
                self.assertTrue(np.array_equal(r.x, want.x))

    def test_beep_after_end(self):
        """A beep after the end leaves the track stopped there, and the next play starts it over
        (L22)."""
        for fmt in FORMATS:
            a = self.files(fmt)[0]
            with self.subTest(fmt=fmt):
                want = play(f'open={a}', 'play', 'idle')
                r = play(f'open={a}', 'play', 'idle', 'beep', 'idle', 'clear', 'play', 'idle')
                self.assertEqual([s['state'] for s in r.steps if 'idle' in s], ['0'] * 3, r.text)
                self.assertEqual(r.steps[4]['position'], r.steps[4]['duration'])
                self.assertEqual(r.names().count('end'), 2)
                n = len(want.x)
                self.assertGreaterEqual(len(r.x), n)
                self.assertLess(np.abs(r.x[:n].astype(int) - want.x[:n]).max(), 8)


if __name__ == '__main__':
    unittest.main()
