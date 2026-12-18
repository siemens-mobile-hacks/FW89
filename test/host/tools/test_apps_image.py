# SPDX-License-Identifier: MIT
"""tools/apps_image.py: the apps area's spans from a board's map and the image's size (D111), and
the apps-area files: one per contiguous run, erased, never covering the stock region, the crash log
or any other region that is not the apps area."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tools/boardgen'))
import apps_image  # noqa: E402
import boardgen  # noqa: E402

MiB = 0x100000


def flashmap(board, image):
    with tempfile.TemporaryDirectory() as out:
        subprocess.run([sys.executable, ROOT / 'tools/boardgen/boardgen.py', '--board', board,
                        '--image', image, '--out', out], check=True, capture_output=True)
        return json.loads((Path(out) / 'flashmap.json').read_text())


class AppsImage(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.el71 = flashmap('el71', 'sgold2-240x320')
        cls.s75 = flashmap('s75', 'sgold2-132x176')

    def test_spans(self):
        # Flash map 4 on the S75 (D114): one apps range; the EL71 keeps two until its image fits.
        self.assertEqual(apps_image.apps_spans(self.s75, 7 * MiB), [(0xA0800000, 7.5 * MiB)])
        self.assertEqual(apps_image.apps_spans(self.el71, 7 * MiB),
                         [(0xA0800000, 7.5 * MiB), (0xA1000000, 8 * MiB)])
        # The EL71 image may run past fw (image_into_apps): its apps area starts at the next block.
        self.assertEqual(apps_image.apps_spans(self.el71, 8 * MiB + 4),
                         [(0xA08C0000, 0xA0F80000 - 0xA08C0000), (0xA1000000, 8 * MiB)])
        with self.assertRaisesRegex(ValueError, 'runs into the apps region'):
            apps_image.apps_spans(self.s75, 8 * MiB)

    def files(self, fmap, image_size, flash=None):
        spans = apps_image.apps_spans(fmap, image_size)
        with tempfile.TemporaryDirectory() as out:
            files = apps_image.apps_area_image(
                spans, lambda n, s: Path(out) / apps_image.file_name('Apps{n}_From_{from}.bin', n, s),
                flash=flash)
            self.assertEqual(sorted(p.name for p in Path(out).iterdir()), sorted(p.name for *_, p in files))
            return [(s, d, p.name) for s, d, p in files]

    def test_file(self):
        flash = bytearray(b'\x5a' * (64 * MiB))
        files = self.files(self.el71, 8 * MiB + 4, flash)
        self.assertEqual([(s, len(d), n) for s, d, n in files], [
            (0xA08C0000, 0xA0F80000 - 0xA08C0000, 'Apps1_From_008C.bin'),
            (0xA1000000, 8 * MiB, 'Apps2_From_0100.bin')])
        self.assertEqual({b for _, d, _ in files for b in set(d)}, {0xff})
        self.assertEqual(apps_image.apps_runs([(0x100, 0x100), (0, 0x100), (0x300, 0x10)]),
                         [(0, 0x200), (0x300, 0x10)])

    def test_no_file_covers_another_region(self):
        """On every NewSGold board, release and debug: the apps files cover apps regions only."""
        for board in ('el71', 'e71', 's75', 's68'):
            image = boardgen.image_of(board)
            for into in (False, True):
                fmap = json.loads(json.dumps(flashmap(board, image)))
                fmap['flash']['image_into_apps'] = into
                regions = fmap['flash']['region']
                others = [(r['start'], r['start'] + r['size'], r['name']) for r in regions if r['kind'] != 'apps']
                apps = [(r['start'], r['start'] + r['size']) for r in regions if r['kind'] == 'apps']
                self.assertIn('crashlog', {r['kind'] for r in regions})
                for size in (6 * MiB, 7.5 * MiB) + ((9 * MiB,) if into else ()):
                    with self.subTest(board=board, into=into, size=size):
                        for s, d, _ in self.files(fmap, int(size)):
                            e = s + len(d)
                            self.assertTrue(any(a <= s and e <= b for a, b in apps), f'{s:#x}-{e:#x}')
                            for a, b, name in others:
                                if name == 'fw' and into:
                                    continue
                                self.assertFalse(a < e and s < b, f'{s:#x}-{e:#x} covers {name}')

    def test_sgold_apps_clear_of_stock(self):
        """The SGOLD layouts' apps ranges miss every stock volume, the kept sectors and the crash log."""
        sys.path.insert(0, str(ROOT / 'tools/re'))
        import stock_volumes
        for lay, ranges in boardgen.SGOLD_APPS.items():
            used = [r for v in boardgen.SGOLD_MAPS[lay].values() for r in v]
            used += stock_volumes.APPS_RESERVED['a' if lay == 'a' else 'b']
            for s, e in ranges:
                s = 0x840000 if s is None else s
                for a, b in used:
                    with self.subTest(layout=lay, range=f'{s:#x}-{e:#x}'):
                        self.assertFalse(a < e and s < b, f'covers {a:#x}-{b:#x}')



class Pieces(unittest.TestCase):
    def test_unread_regions_leave_a_partition_writable(self):
        """The stock region and the crash log aren't read at run time (D124): a partition holding
        only them and apps is writable; one with the image's tail is flasher only."""
        spans = [(0xA0800000, 0x780000)]
        unread = [(0xA0F80000, 0x40000), (0xA0FC0000, 0x40000)]
        self.assertEqual(apps_image.apps_pieces(spans, 0x200000),
                         [(0xA0800000, 0x600000, True), (0xA0E00000, 0x180000, False)])
        self.assertEqual(apps_image.apps_pieces(spans, 0x200000, unread),
                         [(0xA0800000, 0x780000, True)])
        tail = [(0xA08C0000, 0xA0F80000 - 0xA08C0000)]
        self.assertEqual(apps_image.apps_pieces(tail, 0x800000, unread),
                         [(0xA08C0000, 0xA0F80000 - 0xA08C0000, False)])


if __name__ == '__main__':
    unittest.main()
