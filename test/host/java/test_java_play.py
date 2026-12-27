#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Checks for the S75 game scripts. Does not need game files or the emulator."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'emu'))
import java_play as play  # noqa: E402


class GameRoutes(unittest.TestCase):
    def test_catalog(self):
        catalog = play.routes(play.ROUTES)
        self.assertTrue(set(range(81)) <= catalog.keys())
        self.assertEqual(len(catalog), len({r['sha256'] for r in catalog.values()}))
        for r in catalog.values():
            self.assertIn('s', r['play'].split(), r['title'])

    def test_actions(self):
        self.assertEqual(list(play.actions('s w1.5 c l+5:800 a b f')), [
            ('s', None, 0), ('w1.5', None, 1.5), ('c', ['center'], 100),
            ('l+5:800', ['left', '5'], 800), ('a', ['soft_left'], 100),
            ('b', ['soft_right'], 100), ('f', ['5'], 100)])
        for bad in ('1:', 'c:-1', 'u:0', 'r+u+', 'a+a', 'w-1', 'end', 's:4', 'abc'):
            with self.assertRaises(ValueError, msg=bad):
                list(play.actions(bad))

    def test_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'different.jar').write_bytes(b'other')
            jar = root / 'renamed.JAR'
            jar.write_bytes(b'example')
            digest = play.digest_of(jar)
            route = dict(id=0, title='Example', setup='w1', play='c s',
                         status='example', evidence='moved', sha256=digest)
            self.assertEqual(play.locate(root, [route]), {digest: jar})
            catalog = root / 'routes.json'
            for items in ([route, route], [dict(route, play='s w2')], [dict(route, id=True)],
                          [dict(route, sha256='x')], [dict(route, evidence='')]):
                catalog.write_text(json.dumps(items))
                with self.assertRaises(ValueError):
                    play.routes(catalog)

    def test_startup(self):
        self.assertEqual(play.startup(['javad: startup pre 100 scan 80 first 490 ms']),
                         dict(pre_scan_ms=100, scan_ms=80, first_flush_ms=490))
        self.assertEqual(play.startup(['javad: made /data/Java 0']), {})

    def test_startup_screen(self):
        from PIL import Image

        phone = Mock()
        phone.since.return_value = ['javad: startup pre 90 scan 60 first 440 ms']
        frames = iter([[(0, 0, 0)] * 2, [(255, 255, 255)] * 2, [(0, 0, 0), (255, 0, 0)]])

        def shot(name, path):
            frame = Image.new('RGB', (2, 1))
            frame.putdata(next(frames))
            frame.save(path)

        with tempfile.TemporaryDirectory() as tmp, patch.object(play, 'emu') as emu:
            emu.PhoneDeadline.return_value.expired.return_value = False
            emu.PhoneClock.return_value.elapsed.side_effect = [0.55, 0.62, 0.68]
            emu.shot.side_effect = shot
            self.assertEqual(play.startup_screen(phone, 0, Path(tmp)), 680)
            with Image.open(Path(tmp) / 'startup.png') as result:
                self.assertEqual(result.getpixel((1, 0)), (255, 0, 0))
            emu.PhoneDeadline.return_value.expired.return_value = True
            with self.assertRaisesRegex(ValueError, 'only solid frames'):
                play.startup_screen(phone, 0, Path(tmp))

    def test_measurement(self):
        result = play.counters([
            'gfx-stats: window 2000 ms frames 12 (6.0/s)',
            'gfx-stats: java_direct n 10 total 153000 avg 15300 max 15400 us px 232320 load 76',
            'gfx-stats: java_write n 20 total 10000 avg 500 max 550 us px 464640 load 5'])
        self.assertEqual(result, dict(window_ms=2000, ui_frames=12, java_direct=10,
                                     java_direct_us=153000, direct_pixels=232320,
                                     java_write=20, java_write_us=10000,
                                     java_wait=0, java_wait_us=0))
        with self.assertRaises(ValueError):
            play.counters(['gfx-stats: reset'])


if __name__ == '__main__':
    unittest.main()
