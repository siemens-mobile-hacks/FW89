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

    def test_gapless(self):
        """A queue plays each track's samples back to back, as they play alone (L27)."""
        for fmt in FORMATS:
            files = self.files(fmt)
            with self.subTest(fmt=fmt):
                alone = [play(f'open={f}', 'play', 'idle').x for f in files]
                r = play(f'open={files[0]}', f'next={files[1]}', 'limit=44100', 'play',
                         'played=44100', f'next={files[2]}', 'idle')
                self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text)
                self.assertEqual(r.names().count('end'), 3)
                self.assertEqual(r.direct, len(r.x))
                self.assertTrue(np.array_equal(r.x, np.concatenate(alone)))

    def test_changed_next(self):
        """The next track changes after the decoder has gone on into it: replaced, cancelled, and
        both again and again. None of the removed track may play (M11)."""
        for fmt in FORMATS:
            a, b, c = self.files(fmt)
            want = play(f'open={a}', f'next={c}', 'play', 'idle')
            self.assertPlayed(want, want)
            self.assertAlmostEqual(len(want.x) / RATE, 1.5, delta=0.06)
            # A stopped output starts the synthesis afresh: compared with a pause at the same sample.
            paused = play(f'open={a}', f'next={c}', 'limit=11025', 'play', 'played=11025', 'pause',
                          'release', 'stopped', 'play', 'idle')
            self.assertIn('stopped=0 ', paused.text)
            into_b = f'decoded={int(0.8 * RATE) + 8192}'
            again = f'decoded={int(0.8 * RATE) + 3 * 8192}'
            for name, steps in {
                'replace': (f'next={b}', into_b, f'next={c}', 'play'),
                'cancel': (f'next={b}', into_b, 'cancel', f'next={c}', 'play'),
                'repeat': (f'next={b}', into_b, f'next={c}', 'cancel', f'next={b}', again, 'cancel',
                           f'next={c}', 'play'),
                'paused': (f'next={b}', 'limit=11025', 'play', 'played=11025', into_b, 'pause',
                           f'next={c}', 'release', 'stopped', 'play'),
                'seek': (f'next={b}', into_b, 'cancel', 'seek=0', f'next={c}', 'play'),
                'playing': (f'next={b}', 'limit=11025', 'play', 'played=11025', into_b, 'cancel',
                            f'next={c}'),
            }.items():
                with self.subTest(fmt=fmt, case=name):
                    self.assertPlayed(play(f'open={a}', *steps, 'idle'),
                                      paused if name == 'paused' else want)

    def test_seek_from_next(self):
        """A seek after the decoder has gone on into the next track plays the current one from
        there and then the whole next one, as the same seek before that does (AU5)."""
        for fmt in FORMATS:
            a, b, _ = self.files(fmt)
            into_b = f'decoded={int(0.8 * RATE) + 8192}'
            again = f'decoded={int(0.8 * RATE) + 3 * 8192 + int(0.4 * RATE)}'
            want = play(f'open={a}', 'seek=400', f'next={b}', 'play', 'idle')
            self.assertPlayed(want, want)
            for name, steps in {
                'paused': (into_b, 'seek=400', 'play'),
                'twice': (into_b, 'seek=200', again, 'seek=400', 'play'),
            }.items():
                with self.subTest(fmt=fmt, case=name):
                    self.assertPlayed(play(f'open={a}', f'next={b}', *steps, 'idle'), want)
            with self.subTest(fmt=fmt, case='playing'):
                r = play(f'open={a}', f'next={b}', 'limit=11025', 'play', 'played=11025', into_b,
                         'seek=400', 'release', 'idle')
                self.assertIn('seek=0 ', r.text)
                self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text)
                self.assertEqual(r.names().count('end'), 2)
                self.assertTrue(np.array_equal(r.x[-len(want.x):], want.x))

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

    def wireless(self, names, freqs, steps, rates):
        """Plays 48 kHz files; the output takes another rate from some step on (M13). Checks each
        track's tone at the rate the output has at the end."""
        r = play(*steps, 'idle')
        self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text)
        self.assertNotIn('error', r.names(), r.text)
        self.assertEqual(r.names().count('end'), len(names), r.text)
        self.assertEqual(r.rate, rates[-1])
        self.assertEqual(r.last('rate'), rates[-1])
        self.assertAlmostEqual(len(r.x) / r.rate, 0.8 * len(names), delta=0.05)
        n = int(0.8 * r.rate)
        for i, freq in enumerate(freqs):
            x = r.x[i * n + n // 5:(i + 1) * n - n // 5]
            self.assertLess(abs(audio.dominant_frequency(x, r.rate) - freq) / freq, 0.002)
        return r

    def test_wireless_rate(self):
        """A track opened on the loudspeaker plays on a 44.1 kHz sink that connected later, from
        where it was, and the other way round; so does a preloaded one, whether the decoder is in
        it yet or not (M13)."""
        for fmt in FORMATS + ['wav']:
            files = []
            for name, freq in (('d', 700), ('e', 1000)):
                src = WORK / f'{name}.wav'
                write_wav(src, 48000, tone(freq, 0.8, 48000))
                files.append(str(WORK / f'{name}.{fmt}'))
                if fmt != 'wav':
                    subprocess.run([w.format(src=src, out=files[-1]) for w in ENCODERS[fmt]],
                                   check=True)
            d, e = files
            into_e = f'decoded={int(0.8 * 48000) + 8192}'
            with self.subTest(fmt=fmt, case='connects'):
                self.wireless('d', [700], (f'open={d}', 'wireless=44100', 'play'), [44100])
            with self.subTest(fmt=fmt, case='position'):
                r = play(f'open={d}', 'seek=400', 'wireless=44100', 'play', 'idle')
                self.assertNotIn('error', r.names(), r.text)
                self.assertAlmostEqual(len(r.x) / 44100, 0.4, delta=0.05)
            with self.subTest(fmt=fmt, case='goes away'):
                self.wireless('d', [700], ('wireless=44100', f'open={d}', 'wireless=0', 'play'),
                              [48000])
            with self.subTest(fmt=fmt, case='preloaded'):
                self.wireless('de', [700, 1000],
                              (f'open={d}', f'next={e}', 'wireless=44100', 'play'), [44100])
            with self.subTest(fmt=fmt, case='preloaded and decoded'):
                self.wireless('de', [700, 1000],
                              (f'open={d}', f'next={e}', into_e, 'wireless=44100', 'play'),
                              [44100])
            with self.subTest(fmt=fmt, case='beep'):
                r = play(f'open={d}', 'wireless=44100', 'beep', 'idle', 'play', 'idle')
                self.assertNotIn('error', r.names(), r.text)
                self.assertEqual(r.last('state'), STOPPED)


if __name__ == '__main__':
    unittest.main()
