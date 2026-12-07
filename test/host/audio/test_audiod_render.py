# SPDX-License-Identifier: MIT
"""The host pipeline, audiod_render (T5.2): output rates, pitch through the resampler, the EQ
presets' measured gains against their design, seeking, and the volume curve, on generated WAV
fixtures (and an MP3 when lame is installed).

Environment: AUDIOD_RENDER (the tool), FW89_AUDIO_WORK (scratch), FW89_ROOT.
"""
import os
import re
import shutil
import subprocess
import sys
import unittest
import wave
from pathlib import Path

import numpy as np

ROOT = Path(os.environ.get('FW89_ROOT', Path(__file__).resolve().parents[3]))
sys.path.insert(0, str(ROOT / 'tools/emu'))
import audio  # noqa: E402

RENDER = os.environ.get('AUDIOD_RENDER')
WORK = Path(os.environ.get('FW89_AUDIO_WORK', '/tmp')) / 'audiod-render'
LINE = re.compile(r'rate=(\d+) src_rate=(\d+) channels=(\d+) frames=(\d+) duration_ms=(\d+)')


def write_wav(path, rate, x):
    s = np.clip(np.round(np.asarray(x) * 32767), -32768, 32767).astype('<i2')
    s = s if s.ndim == 2 else s[:, None]
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(s.shape[1])
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(s.tobytes())


def render(src, *opts):
    out = WORK / (Path(src).stem + '-' + '-'.join(o.strip('-') for o in opts) + '.wav')
    r = subprocess.run([RENDER, str(src), str(out), *opts], capture_output=True, text=True,
                       check=True)
    m = LINE.search(r.stdout)
    rate, x = audio.read_wav(out)
    return {'rate': int(m.group(1)), 'src_rate': int(m.group(2)), 'channels': int(m.group(3))}, \
        rate, x


def noise(rate, seconds, channels, seed=1):
    rng = np.random.default_rng(seed)
    return rng.uniform(-0.25, 0.25, (int(rate * seconds), channels))


def band_db(x, rate, lo, hi):
    spec = np.abs(np.fft.rfft(x, axis=0)) ** 2
    f = np.fft.rfftfreq(len(x), 1 / rate)
    return 10 * np.log10(np.sum(spec[(f >= lo) & (f < hi)]))


@unittest.skipUnless(RENDER, 'AUDIOD_RENDER not set')
class Render(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        shutil.rmtree(WORK, ignore_errors=True)
        WORK.mkdir(parents=True)

    def test_rates_and_pitch(self):
        for rate, ch, want in ((8000, 1, 32000), (11025, 2, 44100), (16000, 1, 32000),
                               (22050, 1, 44100), (24000, 2, 48000), (32000, 2, 32000),
                               (44100, 2, 44100), (48000, 1, 48000), (96000, 2, 48000)):
            freq = 997.0
            t = np.arange(rate * 2) / rate
            src = WORK / f'tone{rate}.wav'
            write_wav(src, rate, np.repeat((0.5 * np.sin(2 * np.pi * freq * t))[:, None], ch, 1))
            info, r, x = render(src)
            with self.subTest(rate=rate):
                self.assertEqual(info['rate'], want)
                self.assertEqual(r, want)
                self.assertEqual(x.shape[1], 2)
                self.assertAlmostEqual(len(x) / r, 2.0, delta=0.02)
                got = audio.dominant_frequency(x[r // 4:-r // 4], r)
                self.assertLess(abs(got - freq) / freq, 0.0005, f'{got:.3f} Hz')
                level = audio.rms_db(x[r // 4:-r // 4, 0])
                self.assertAlmostEqual(level, 20 * np.log10(0.5 / np.sqrt(2)), delta=0.3)
                if ch == 1:
                    self.assertTrue(np.array_equal(x[:, 0], x[:, 1]))

    def test_eq_presets(self):
        """Each preset's gain per band on noise, against the flat render: within 1.5 dB of the
        band's gain (neighbouring bands overlap), and within 1 dB where the band is 0."""
        src = WORK / 'eqnoise.wav'
        write_wav(src, 44100, noise(44100, 8, 2))
        _, r, flat = render(src)
        # The shelves on their plateaus, the peaks at their centres.
        bands = {150: (30, 60), 400: (370, 430), 1000: (950, 1050), 2500: (2400, 2600),
                 6000: (12000, 16000)}
        presets = {'bass': (6, 2, 0, 0, 0), 'treble': (0, 0, 0, 2, 6),
                   'vocal': (-2, 0, 3, 2, -1), 'rock': (4, 1, -2, 1, 4),
                   'pop': (-1, 2, 4, 2, -1), 'jazz': (3, 1, -1, 1, 3),
                   'classical': (4, 3, -1, 2, 3)}
        for name, gains in presets.items():
            _, _, x = render(src, '--eq', name)
            for (centre, (lo, hi)), g in zip(bands.items(), gains):
                with self.subTest(preset=name, band=centre):
                    d = band_db(x, r, lo, hi) - band_db(flat, r, lo, hi)
                    self.assertLess(abs(d - g), 1.5 if g else 1.0, f'{d:+.2f} dB, preset {g:+d}')
        _, _, x = render(src, '--gains', '12,0,0,0,-12')
        self.assertGreater(band_db(x, r, 40, 70) - band_db(flat, r, 40, 70), 10.5)
        self.assertLess(band_db(x, r, 14000, 16000) - band_db(flat, r, 14000, 16000), -10.5)

    def test_seek_and_volume(self):
        src = WORK / 'seeknoise.wav'
        write_wav(src, 48000, noise(48000, 4, 2, seed=2))
        _, r, full = render(src)
        _, _, part = render(src, '--seek', '1500')
        n = len(part) - 1000
        self.assertTrue(np.array_equal(part[:n], full[72000:72000 + n]))
        # The PMIC step isn't in the render: what remains is the digital gain, which makes up
        # the difference between a level's target and its step (audiod_render's steps are
        # 3 dB apart), so it is between -3 and 0 dB; the top level is bit-exact.
        # Over the source's 4 s only: a render may end with one more silent block, depending on
        # when its output thread sees the end, which alone moves the level by 0.007 dB.
        n = 4 * r
        _, _, x = render(src, '--volume', '20')
        self.assertTrue(np.array_equal(x[:n], full[:n]))
        for level in range(1, 20):
            _, _, x = render(src, '--volume', str(level))
            with self.subTest(level=level):
                d = audio.rms_db(x[:n, 0]) - audio.rms_db(full[:n, 0])
                target = -42 * (20 - level) / 19
                step = np.ceil(target / 3 - 1e-9) * 3
                self.assertAlmostEqual(d, target - step, delta=0.05)
        _, _, x = render(src, '--volume', '0')
        self.assertFalse(np.any(x))

    @unittest.skipUnless(shutil.which('lame'), 'lame not installed')
    def test_mp3(self):
        src = WORK / 'mp3src.wav'
        write_wav(src, 22050, noise(22050, 3, 2, seed=3))
        mp3 = WORK / 'n.mp3'
        subprocess.run(['lame', '--quiet', '-b', '64', str(src), str(mp3)], check=True)
        info, r, x = render(mp3)
        self.assertEqual((info['rate'], info['src_rate'], info['channels']), (44100, 22050, 2))
        self.assertAlmostEqual(len(x) / r, 3.0, delta=0.1)


if __name__ == '__main__':
    unittest.main()
