# SPDX-License-Identifier: MIT
import struct
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools' / 'emu'))

import audio  # noqa: E402

RATE = 48000


def sine(freq, seconds, amp=0.5, rate=RATE, phase=0.0):
    t = np.arange(int(seconds * rate)) / rate
    return amp * np.sin(2 * np.pi * freq * t + phase)


def silence(seconds, rate=RATE):
    return np.zeros(int(seconds * rate))


class WavFiles(unittest.TestCase):
    def setUp(self):
        base = ROOT / 'build' / 'host-tests'
        base.mkdir(parents=True, exist_ok=True)
        self.tmp = tempfile.TemporaryDirectory(dir=base)
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_missing_capture(self):
        failures = []
        path = self.dir / 'audio.wav'
        self.assertIsNone(audio.read_capture(path, failures, 'headset'))
        self.assertEqual(failures, ['headset: no audio captured in audio.wav'])
        audio.write_wav(path, RATE, sine(440, 0.1))
        self.assertEqual(audio.read_capture(path, failures, 'speaker')[0], RATE)
        self.assertEqual(len(failures), 1)

    def test_round_trip_stereo(self):
        x = np.stack([sine(440, 0.1), sine(880, 0.1, 0.25)], axis=1)
        audio.write_wav(self.dir / 'a.wav', RATE, x)
        rate, y = audio.read_wav(self.dir / 'a.wav')
        self.assertEqual(rate, RATE)
        self.assertEqual(y.shape, x.shape)
        self.assertLess(np.abs(x - y).max(), 1e-4)

    def test_unclosed_capture(self):
        audio.write_wav(self.dir / 'a.wav', RATE, sine(440, 0.1))
        data = bytearray((self.dir / 'a.wav').read_bytes())
        data[40:44] = struct.pack('<I', 0)
        (self.dir / 'b.wav').write_bytes(data)
        _, y = audio.read_wav(self.dir / 'b.wav')
        self.assertEqual(len(y), int(0.1 * RATE))

    def test_float_and_24bit(self):
        x = sine(1000, 0.05)
        pcm32 = x.astype('<f4').tobytes()
        b = (np.round(x * (1 << 23)).astype(np.int32) & 0xFFFFFF)
        pcm24 = np.stack([b & 0xFF, (b >> 8) & 0xFF, b >> 16], axis=1).astype(np.uint8).tobytes()
        for tag, bits, pcm in ((3, 32, pcm32), (1, 24, pcm24)):
            w = bits // 8
            hdr = (b'RIFF' + struct.pack('<I', 36 + len(pcm)) + b'WAVE' + b'fmt '
                   + struct.pack('<IHHIIHH', 16, tag, 1, RATE, RATE * w, w, bits)
                   + b'data' + struct.pack('<I', len(pcm)))
            (self.dir / 'f.wav').write_bytes(hdr + pcm)
            _, y = audio.read_wav(self.dir / 'f.wav')
            self.assertLess(np.abs(y[:, 0] - x).max(), 1e-6, bits)

    def test_tone_cli_duration_and_gaps(self):
        path = self.dir / 't.wav'
        audio.write_wav(path, RATE, np.concatenate([silence(0.1), sine(440, 1.0), silence(0.1)]))
        self.assertEqual(audio.main(['tone', str(path), '--freq', '440', '--duration', '1.0',
                                     '--max-gap-ms', '5']), 0)
        self.assertEqual(audio.main(['tone', str(path), '--freq', '440', '--duration', '1.2']), 1)
        audio.write_wav(path, RATE, np.concatenate([sine(440, 0.5), silence(0.01),
                                                    sine(440, 0.5)]))
        self.assertEqual(audio.main(['tone', str(path), '--freq', '440', '--max-gap-ms', '5']), 1)


class Analysis(unittest.TestCase):
    def test_rms_and_silence(self):
        self.assertAlmostEqual(audio.rms_db(sine(1000, 1.0, 1.0)), -3.01, places=1)
        self.assertTrue(audio.is_silent(silence(1.0)))
        self.assertTrue(audio.is_silent(silence(1.0) + 1e-4))
        self.assertFalse(audio.is_silent(sine(1000, 1.0, 0.01)))
        stereo = np.stack([silence(0.5), sine(500, 0.5)], axis=1)
        self.assertFalse(audio.is_silent(stereo))

    def test_dominant_frequency(self):
        for f in (440.0, 1000.0, 1234.5, 3000.0):
            self.assertAlmostEqual(audio.dominant_frequency(sine(f, 0.5), RATE), f, delta=f * 0.002)

    def test_tone_duration(self):
        x = np.concatenate([silence(0.3), sine(1000, 0.75), silence(0.5)])
        t = audio.longest_tone(x, RATE)
        self.assertAlmostEqual(t.frequency, 1000, delta=2)
        self.assertAlmostEqual(t.start, 0.3, delta=0.021)
        self.assertAlmostEqual(t.duration, 0.75, delta=0.041)
        self.assertIsNone(audio.longest_tone(silence(1.0), RATE))

    def test_tone_span_and_gaps(self):
        # The emulator's capture ends with a DC ramp after the stop.
        ramp = np.linspace(0, -0.05, int(0.02 * RATE))
        x = np.concatenate([silence(0.2), sine(440, 1.0), silence(0.008), sine(440, 0.5),
                            silence(0.011), ramp])
        s = audio.tone_span(x, RATE, 440)
        self.assertAlmostEqual(s.start, 0.2, delta=0.002)
        self.assertAlmostEqual(s.end, 1.708, delta=0.003)
        self.assertEqual(len(s.gaps), 1)
        self.assertAlmostEqual(s.gaps[0][0], 1.2, delta=0.003)
        self.assertAlmostEqual(s.gaps[0][1], 8, delta=2)

    def test_tone_spans_split(self):
        x = np.concatenate([silence(0.1), sine(440, 0.5, 0.5), silence(0.004), sine(440, 0.3, 0.5),
                            silence(0.05), sine(440, 0.4, 0.25), silence(0.1)])
        spans = audio.tone_spans(x, RATE, 440)
        self.assertEqual(len(spans), 2)
        self.assertAlmostEqual(spans[0].end - spans[0].start, 0.804, delta=0.003)
        self.assertEqual(len(spans[0].gaps), 1)
        self.assertAlmostEqual(spans[0].gaps[0][1], 4, delta=1.5)
        self.assertAlmostEqual(spans[1].end - spans[1].start, 0.4, delta=0.003)
        self.assertAlmostEqual(spans[0].level_db - spans[1].level_db, 6.02, delta=0.1)

    def test_tone_span_none(self):
        self.assertIsNone(audio.tone_span(silence(0.0), RATE, 440))

    def test_segments(self):
        x = np.concatenate([sine(500, 0.2), silence(0.2), sine(700, 0.4), silence(0.1)])
        segs = audio.active_segments(x, RATE)
        self.assertEqual(len(segs), 2)
        self.assertAlmostEqual(segs[1][0], 0.4, delta=0.021)

    def test_correlation_aligned(self):
        rng = np.random.default_rng(7)
        ref = rng.normal(0, 0.2, int(0.5 * RATE))
        x = np.concatenate([silence(0.37), 0.3 * ref, silence(0.2)])
        m = audio.correlate(x, RATE, ref, RATE)
        self.assertAlmostEqual(m.offset, 0.37, delta=1 / RATE)
        self.assertGreater(m.ncc, 0.999)

    def test_correlation_different_signal(self):
        rng = np.random.default_rng(8)
        ref = rng.normal(0, 0.2, int(0.5 * RATE))
        other = rng.normal(0, 0.2, int(1.0 * RATE))
        self.assertLess(audio.correlate(other, RATE, ref, RATE).ncc, 0.2)

    def test_correlation_resampled(self):
        x = np.concatenate([silence(0.1), sine(440, 0.5) * np.hanning(int(0.5 * RATE))])
        ref = sine(440, 0.5, rate=44100) * np.hanning(int(0.5 * 44100))
        m = audio.correlate(x, RATE, ref, 44100)
        self.assertAlmostEqual(m.offset, 0.1, delta=0.002)
        self.assertGreater(m.ncc, 0.99)


if __name__ == '__main__':
    unittest.main()
