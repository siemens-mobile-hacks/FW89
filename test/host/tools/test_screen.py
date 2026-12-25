# SPDX-License-Identifier: MIT
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[3]
EMU = ROOT / 'tools' / 'emu'
sys.path.insert(0, str(EMU))

import emu  # noqa: E402
import screen  # noqa: E402


def image(w=24, h=16):
    rng = np.random.default_rng(1)
    return rng.integers(0, 256, (h, w, 3), dtype=np.uint8)


def phone_screen(title='A', rows=5, count=1):
    """A 132 x 176 screen: status bar, title with a count, ROWS lines of text, soft keys."""
    a = np.zeros((176, 132, 3), dtype=np.uint8)
    a[2:10, 4:30] = 255
    a[18:28, 4:4 + 8 * len(title)] = 255
    a[18:28, 110:110 + 4 * count] = 128
    for row in range(rows):
        a[36 + row * 12:44 + row * 12, 4:90] = 200
    a[164:172, 4:40] = 255
    return a


class CompareFrame(unittest.TestCase):
    def ok(self, actual, golden=None, **options):
        golden = phone_screen() if golden is None else golden
        return screen.compare_frame(actual, golden, **options).ok

    def test_other_text_and_count_pass(self):
        self.assertTrue(self.ok(phone_screen(rows=7, count=3)))

    def test_blank_or_overfull_body_fails(self):
        self.assertFalse(self.ok(phone_screen(rows=0)))
        self.assertFalse(self.ok(phone_screen(rows=2)))
        self.assertFalse(self.ok(phone_screen(rows=5), phone_screen(rows=2)))

    def test_background_must_match(self):
        a = phone_screen()
        a[32:160][(a[32:160] == 0).all(axis=2)] = (255, 0, 0)
        self.assertFalse(self.ok(a))

    def test_title_and_soft_keys_must_match(self):
        self.assertFalse(self.ok(phone_screen(title='AB')))
        self.assertTrue(self.ok(phone_screen(title='AB'), titled=False))
        a = phone_screen()
        a[166, 100] = 255
        self.assertFalse(self.ok(a))

    def test_below_status(self):
        a = phone_screen()
        a[5, 100] = 255
        self.assertTrue(screen.below_status(a, phone_screen()).ok)
        a[100, 100] = 255
        self.assertFalse(screen.below_status(a, phone_screen()).ok)


class CompareArrays(unittest.TestCase):
    def test_identical(self):
        a = image()
        r = screen.compare(a, a.copy())
        self.assertTrue(r.ok)
        self.assertEqual(r.compared, 24 * 16)

    def test_one_pixel_changed(self):
        a = image()
        b = a.copy()
        b[3, 5, 1] ^= 0x80
        r = screen.compare(b, a)
        self.assertFalse(r.ok)
        self.assertEqual(r.differing, 1)
        self.assertEqual(tuple(r.diff[3, 5]), (255, 0, 0))

    def test_tolerance(self):
        a = image()
        a[2, 2] = (100, 100, 100)
        b = a.copy()
        b[2, 2] = (103, 98, 100)
        self.assertFalse(screen.compare(b, a, tolerance=2).ok)
        self.assertTrue(screen.compare(b, a, tolerance=3).ok)

    def test_mask_hides_difference(self):
        a = image()
        b = a.copy()
        b[0:4, 0:4] = 255 - b[0:4, 0:4]
        mask = np.zeros((16, 24), dtype=bool)
        mask[0:4, 0:4] = True
        r = screen.compare(b, a, mask)
        self.assertTrue(r.ok)
        self.assertEqual(r.compared, 24 * 16 - 16)
        mask[0, 0] = False
        self.assertEqual(screen.compare(b, a, mask).differing, 1)

    def test_mask_hiding_most_pixels_fails(self):
        a = image()
        mask = np.ones((16, 24), dtype=bool)
        r = screen.compare(255 - a, a, mask)
        self.assertFalse(r.ok)
        self.assertEqual(r.message, 'the mask hides 384 of 384 pixels, more than half')
        mask[8:, :] = False
        self.assertTrue(screen.compare(a, a, mask).ok)
        mask[8, 0] = True
        self.assertFalse(screen.compare(a, a, mask).ok)

    def test_size_mismatch(self):
        r = screen.compare(image(24, 16), image(16, 24))
        self.assertFalse(r.ok)
        self.assertIn('size', r.message)


class CompareFiles(unittest.TestCase):
    def setUp(self):
        base = ROOT / 'build' / 'host-tests'
        base.mkdir(parents=True, exist_ok=True)
        self.tmp = tempfile.TemporaryDirectory(dir=base)
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def run_compare(self, *args):
        return subprocess.run([sys.executable, str(EMU / 'emu.py'), 'compare', *map(str, args)],
                              capture_output=True, text=True)

    def test_ppm_to_png_round_trip(self):
        a = image(7, 5)
        ppm = self.dir / 'x.ppm'
        ppm.write_bytes(b'P6\n7 5\n255\n' + a.tobytes())
        emu.ppm_to_png(ppm, self.dir / 'x.png')
        np.testing.assert_array_equal(screen.load_rgb(self.dir / 'x.png'), a)

    def test_cli_identical_and_changed_golden(self):
        a = image()
        screen.save_png(a, self.dir / 'shot.png')
        screen.save_png(a, self.dir / 'golden.png')
        self.assertEqual(self.run_compare(self.dir / 'shot.png', self.dir / 'golden.png')
                         .returncode, 0)

        b = a.copy()
        b[8, 8] = 255 - b[8, 8]
        screen.save_png(b, self.dir / 'changed.png')
        r = self.run_compare(self.dir / 'shot.png', self.dir / 'changed.png')
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertTrue((self.dir / 'shot.diff.png').exists())

    def test_cli_mask_file(self):
        a = image()
        b = a.copy()
        b[8, 8] = 255 - b[8, 8]
        m = np.zeros_like(a)
        m[8, 8] = 255
        screen.save_png(a, self.dir / 'shot.png')
        screen.save_png(b, self.dir / 'golden.png')
        screen.save_png(m, self.dir / 'mask.png')
        r = self.run_compare(self.dir / 'shot.png', self.dir / 'golden.png',
                             '--mask', self.dir / 'mask.png')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


if __name__ == '__main__':
    unittest.main()
