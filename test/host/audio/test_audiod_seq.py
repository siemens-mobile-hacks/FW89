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
        self.starts, self.output = int(lines[-1]['starts']), int(lines[-1]['output'])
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

    def assertTones(self, x, tones):
        """x is these (frequency, seconds) back to back."""
        self.assertAlmostEqual(len(x) / RATE, sum(s for _, s in tones), delta=0.06)
        at = 0
        for freq, seconds in tones:
            part = x[int((at + 0.2 * seconds) * RATE):int((at + 0.8 * seconds) * RATE)]
            # A switch to the ARM shifts the phase by less than a millisecond.
            self.assertLess(abs(audio.dominant_frequency(part, RATE) - freq) / freq, 0.005)
            at += seconds

    def test_direct_fails_before_next(self):
        """The DSP fails for good at the end of a track, with the decoder in the next one already:
        both play to their ends through the ARM (A2-1). The same when the output can't start."""
        into_b = f'decoded={int(0.8 * RATE) + 8192}'
        for fmt in FORMATS:
            a, b, _ = self.files(fmt)
            for name, steps in {
                'granule': ('fail=30000:5', 'play'),
                'start': ('limit=11025', 'play', 'played=11025', 'pause', 'release', 'stopped',
                          'fail=0:5', 'play'),
            }.items():
                with self.subTest(fmt=fmt, case=name):
                    r = play(f'open={a}', f'next={b}', into_b, *steps, 'idle')
                    self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text[:4000])
                    self.assertNotIn('error', r.names())
                    self.assertEqual(r.names().count('end'), 2)
                    self.assertLess(r.text.count('direct output failed'), 4)
                    self.assertTones(r.x, [(700, 0.8), (1000, 1.5)])

    def test_flac_fails_inside_frame(self):
        """The ARM goes on after what a FLAC frame has played, not at the frame's start (A2-3)."""
        if 'flac' not in FORMATS:
            self.skipTest('no flac')
        a = self.files('flac')[0]
        want = play(f'open={a}', 'play', 'idle')
        r = play(f'open={a}', 'fail=20000:5', 'play', 'idle')
        self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text)
        self.assertEqual(r.direct, 20000)
        n = min(len(r.x), len(want.x))
        self.assertGreaterEqual(n, len(want.x) - 640)
        self.assertTrue(np.array_equal(r.x[:n], want.x[:n]))

    def test_passthrough(self):
        """A queue of M4A files goes to an AAC sink as it is, with the last frame's padding, also
        after a seek, which goes to the start of a frame (A2-1)."""
        if 'm4a' not in FORMATS:
            self.skipTest('no ffmpeg')
        a, b, _ = self.files('m4a')
        r = play('passthrough=320000', f'open={a}', f'next={b}', 'play', 'idle')
        self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text[:4000])
        self.assertNotIn('to PCM', r.text)
        self.assertEqual(r.names().count('end'), 2)
        self.assertEqual((r.direct, r.starts), (len(r.x), 1))
        self.assertAlmostEqual(len(r.x) / RATE, 2.3, delta=0.06)
        r = play('passthrough=320000', f'open={a}', 'seek=100', 'limit=11025', 'play',
                 'played=11025', f'next={b}', 'idle')
        self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text)
        self.assertNotIn('to PCM', r.text)
        self.assertEqual(r.direct, len(r.x))

    def test_passthrough_metadata(self):
        """M4A artwork and unused space don't go over the air."""
        if 'm4a' not in FORMATS:
            self.skipTest('no ffmpeg')
        source = bytearray((WORK / 'a.m4a').read_bytes())
        padded = WORK / 'padded.m4a'
        for declared in (True, False):
            if not declared:
                start = source.index(b'esds')
                avg = source.index(b'\x40\x15', start, start + 128) + 9
                source[avg:avg + 4] = bytes(4)
            padded.write_bytes(source + (32768 + 8).to_bytes(4, 'big') + b'free' + bytes(32768))
            for limit, direct in ((320000, True), (64000, False)):
                with self.subTest(declared=declared, limit=limit):
                    r = play(f'passthrough={limit}', f'open={padded}', 'play', 'idle')
                    self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text)
                    self.assertGreater(len(r.x), RATE // 2)
                    self.assertEqual(r.direct, len(r.x) if direct else 0, r.text)

    def test_sink_comes(self):
        """The music that plays moves to a wireless output that connects, a track of its own codec
        as the file has it. So does paused music whose sink came back with another codec."""
        for fmt in FORMATS + ['wav']:
            a, b, _ = self.files(fmt)
            for limit in (0, 320000):
                begin = (f'open={a}', 'limit=11025', 'play', 'played=11025')
                aac = (f'passthrough={limit}', 'wireless=44100')
                for name, steps in (
                        ('playing', (*begin, *aac, 'release')),
                        ('next opened', (*begin, f'next={b}', *aac, 'release')),
                        ('other codec', ('wireless=44100', *begin, 'pause', 'release', 'stopped',
                                         *aac, 'play'))):
                    with self.subTest(fmt=fmt, limit=limit, case=name):
                        r = play(*steps, 'idle')
                        self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text)
                        self.assertEqual([e for e in r.events if e['event'] == 'error'], [], r.text)
                        self.assertNotIn('failed', r.text)
                        self.assertGreaterEqual(r.starts, 2, r.text)
                        length = 2.3 if name == 'next opened' else 0.8
                        self.assertAlmostEqual(len(r.x) / RATE, length, delta=0.12)
                        if fmt == 'm4a':
                            self.assertNotIn('to PCM', r.text)
                            self.assertEqual(r.direct, len(r.x), r.text)

    def test_codec_change(self):
        """A codec change ends the wireless output for a moment. A song that had to go through the
        ARM with the old codec goes direct with the new one, without waiting for the next song."""
        if 'm4a' not in FORMATS or 'mp3' not in FORMATS:
            self.skipTest('no ffmpeg')
        for fmt, old, new in (('mp3', 320000, 0), ('m4a', 0, 320000), ('m4a', 320000, 0)):
            with self.subTest(fmt=fmt, limit=new):
                r = play('returns=1', f'passthrough={old}', 'wireless=44100',
                         f'open={self.files(fmt)[0]}', 'limit=11025', 'play', 'played=11025',
                         'wireless=0', 'release', 'stopped', f'passthrough={new}', 'clear',
                         'wireless=44100', 'idle')
                self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text)
                self.assertNotIn('error', r.names())
                self.assertGreaterEqual(r.direct, len(r.x), r.text)

    def test_direct_after_aac_sink(self):
        """A song an AAC sink can't take as it is goes through the ARM only as long as that sink
        plays: the next output, wireless or not, gets it direct, also a next song opened meanwhile."""
        for fmt in FORMATS:
            if fmt == 'm4a':
                continue
            a, b, _ = self.files(fmt)
            for name, wireless in (('sbc', 44100), ('wired', 0)):
                for queue in ((), (f'next={b}',)):
                    with self.subTest(fmt=fmt, to=name, queue=len(queue)):
                        r = play('passthrough=320000', 'wireless=44100', f'open={a}', *queue,
                                 'limit=11025', 'play', 'played=11025', 'pause', 'release',
                                 'stopped', 'passthrough=0', f'wireless={wireless}', 'clear',
                                 'play', 'idle')
                        self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text)
                        self.assertNotIn('error', r.names())
                        self.assertGreaterEqual(r.direct, len(r.x), r.text)

    def test_deep_queue(self):
        """The output's queue is deep, so that a late thread isn't heard, but a pause, a seek, another
        volume or EQ and a beep are heard at once, and nothing of the song is lost or repeated."""
        block, queue, at = 320, 32, 11025
        soon = at + 4 * block
        for fmt in FORMATS:
            a, b, _ = self.files(fmt)
            head = ('queue=32', f'open={a}', 'play', f'heard={at}')
            want = play('queue=32', f'open={a}', 'play', 'idle').x

            with self.subTest(fmt=fmt, case='depth'):
                r = play(*head, 'idle')
                self.assertGreater(int(re.search(r'queued=(\d+)', r.text)[1]), (queue - 1) * block)
                self.assertTrue(np.array_equal(r.x, want), r.text)
                heard = next(s for s in r.steps if 'heard' in s)
                self.assertAlmostEqual(int(heard['position']), at * 1000 / RATE, delta=10)
            with self.subTest(fmt=fmt, case='pause'):
                r = play(*head, 'pause', 'stopped')
                self.assertLessEqual(len(r.x), soon, r.text)
                r = play(*head, 'pause', 'stopped', 'play', 'idle')
                self.assertTrue(np.array_equal(r.x, want), r.text)
            with self.subTest(fmt=fmt, case='pauses with a full ring'):
                # What goes back into the ring must not make room for the decoder.
                song = ('ring=500', 'queue=32', f'open={b}', 'play')
                pauses = [c for n in range(3)
                          for c in (f'heard={at + n * 9000}', 'pause', 'stopped', 'wait=100', 'play')]
                r = play(*song, *pauses, 'idle')
                self.assertTrue(np.array_equal(r.x, play(*song, 'idle').x), r.text)
            with self.subTest(fmt=fmt, case='seek'):
                r = play(*head, 'seek=0', 'idle')
                self.assertLessEqual(len(r.x), soon + len(want), r.text)
                self.assertTrue(np.array_equal(r.x[-len(want) + 4 * block:], want[4 * block:]))
            with self.subTest(fmt=fmt, case='another song'):
                r = play(*head, f'open={b}', 'play', 'idle')
                self.assertLessEqual(len(r.x), soon + int(1.5 * RATE) + 2 * 1152, r.text)
            with self.subTest(fmt=fmt, case='volume'):
                r = play(*head, 'volume=5', 'idle')
                self.assertEqual(len(r.x), len(want), r.text)
                quiet = int(np.flatnonzero(np.abs(r.x[:, 0] - want[:, 0]) > 0.002)[0])
                self.assertLessEqual(quiet, soon)
                # The PMIC takes the steps; the samples get only what lies between two of them.
                ratio = np.abs(r.x[soon:-2000, 0]).max() / np.abs(want[soon:-2000, 0]).max()
                self.assertLess(ratio, 0.99)
                self.assertTrue(np.allclose(r.x[soon:-2000], want[soon:-2000] * ratio, atol=0.001))
            with self.subTest(fmt=fmt, case='eq'):
                r = play(*head, 'eq=6', 'idle')
                self.assertEqual(len(r.x), len(want), r.text)
                changed = int(np.flatnonzero(np.abs(r.x[:, 0] - want[:, 0]) > 0.01)[0])
                self.assertLessEqual(changed, soon)
                # The EQ's state goes back with the samples: a pause under it changes nothing.
                whole = play('queue=32', 'eq=6', f'open={a}', 'play', 'idle').x
                r = play('queue=32', 'eq=6', *head[1:], 'pause', 'stopped', 'play', 'idle')
                self.assertTrue(np.array_equal(r.x, whole), r.text)
            with self.subTest(fmt=fmt, case='beep'):
                r = play(*head, 'beep', 'idle')
                self.assertEqual(len(r.x), len(want), r.text)
                changed = np.flatnonzero(np.abs(r.x[:, 0] - want[:, 0]) > 0.002)
                self.assertLessEqual(int(changed[0]), soon)
                self.assertTrue(np.array_equal(r.x[changed[-1] + block:], want[changed[-1] + block:]))

    def test_sink_goes_away(self):
        """A wireless output that goes away pauses the music, whichever way it plays and wherever the
        decoder is; the next play goes on aloud from there (A2-2)."""
        cases = [(fmt, ()) for fmt in FORMATS]
        if 'm4a' in FORMATS:
            cases.append(('m4a', ('passthrough=320000',)))
        cases.append(('wav', ()))
        into_b = f'decoded={int(0.8 * RATE) + 8192}'
        for fmt, setup in cases:
            a, b, _ = self.files(fmt)
            for queue in ((), (f'next={b}', into_b)):
                with self.subTest(fmt=fmt, setup=setup, queue=len(queue)):
                    r = play(*setup, 'wireless=44100', f'open={a}', *queue, 'limit=11025', 'play',
                             'played=11025', 'wireless=0', 'passthrough=0', 'release', 'stopped',
                             'play', 'idle')
                    lost = next(s for s in r.steps if 'stopped' in s)
                    self.assertEqual((lost['stopped'], int(lost['state'])), ('0', PAUSED), r.text)
                    self.assertLess(int(lost['position']), 400)
                    self.assertEqual([e['error'] for e in r.events if e['event'] == 'error'],
                                     ['-107'], r.text)
                    self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text)
                    self.assertAlmostEqual(len(r.x) / RATE, 2.3 if queue else 0.8, delta=0.06)

    def test_switched_output(self):
        """Another wired output and a call leave the music playing, on a wireless sink too; one that
        went away during the call pauses it."""
        for fmt in FORMATS + ['wav']:
            a = self.files(fmt)[0]
            begin = (f'open={a}', 'limit=11025', 'play', 'played=11025')
            for name, steps, starts in (
                    ('output', (*begin, 'output=1', 'release'), 2),
                    ('call', (*begin, 'call=1', 'release', 'stopped', 'call=0'), 2),
                    ('wireless call', ('wireless=44100', *begin, 'call=1', 'release', 'stopped',
                                       'call=0'), 2)):
                with self.subTest(fmt=fmt, case=name):
                    r = play(*steps, 'idle')
                    self.assertEqual((r.last('idle'), r.last('state')), (0, STOPPED), r.text)
                    self.assertNotIn('error', r.names())
                    self.assertEqual((r.starts, r.output), (starts, int(name == 'output')), r.text)
                    self.assertAlmostEqual(len(r.x) / RATE, 0.8, delta=0.06)
            with self.subTest(fmt=fmt, case='gone in the call'):
                r = play('wireless=44100', *begin, 'call=1', 'release', 'stopped', 'wireless=0',
                         'call=0', 'idle')
                self.assertEqual((r.last('idle'), r.last('state'), r.starts), (0, PAUSED, 1), r.text)


if __name__ == '__main__':
    unittest.main()
