# SPDX-License-Identifier: MIT
"""tools/apps_image.py: the apps area's spans from a board's map and the image's size (D111), and
the apps-area files: one per contiguous run (one since flash map 5), erased, never covering a region
that is not the apps area."""
import json
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tools/boardgen'))
sys.path.insert(0, str(ROOT / 'tools/appstore'))
import apps_image  # noqa: E402
import appstore  # noqa: E402
import boardgen  # noqa: E402
import overlay  # noqa: E402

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
        # PC files may reach the default border, the same on every phone (D154).
        upper = (0xA1000000, 8 * MiB)
        self.assertEqual(apps_image.apps_spans(self.s75, 7 * MiB), [(0xA0800000, 8 * MiB), upper])
        self.assertEqual(apps_image.apps_spans(self.el71, 7 * MiB), [(0xA0800000, 8 * MiB), upper])
        # The EL71 image may run past fw (image_into_apps): its apps area starts at the next block.
        self.assertEqual(apps_image.apps_spans(self.el71, 8 * MiB + 4),
                         [(0xA08C0000, 0xA1000000 - 0xA08C0000), upper])
        with self.assertRaisesRegex(ValueError, 'runs into the apps region'):
            apps_image.apps_spans(self.s75, 8 * MiB)

    def files(self, fmap, image_size, flash=None):
        spans = apps_image.apps_spans(fmap, image_size)
        with tempfile.TemporaryDirectory() as out:
            files = apps_image.apps_area_image(
                spans, lambda n, s: Path(out) / apps_image.file_name('Apps{n}_From_{from}.bin', n, s),
                flash=flash, block=fmap['flash']['block'], least=fmap['flash']['apps_min'])
            self.assertEqual(sorted(p.name for p in Path(out).iterdir()), sorted(p.name for *_, p in files))
            return [(s, d, p.name) for s, d, p in files]

    def test_windows(self):
        """Packages put into an image use the same addresses as those the phone installs."""
        store = (ROOT / 'sdk/src/store.c').read_text()
        text = store + (ROOT / 'platform/include/platform/memprot.h').read_text()
        macros = dict(re.findall(r'^#define (MEMPROT_WINDOW_\w+|WINDOW_HALF|RAM_WINDOW)\s+(.+)$',
                                 text, re.M))

        def value(expr):
            while re.search(r'[A-Z]{3}', expr):
                expr = re.sub(r'\b[A-Z][A-Z_]{2,}\b', lambda m: f'({macros[m[0]]})', expr)
            return eval(re.sub(r'(0x[0-9A-Fa-f]+)u', r'\1', expr).replace('/', '//'))

        def window(name):
            return tuple(value(re.search(rf'^\s+\.{name}{field} = (.+),$', store, re.M)[1])
                         for field in ('', '_size'))
        self.assertEqual(appstore.DATA_WINDOW, window('data_window'))
        self.assertEqual(appstore.HOT_WINDOW, window('hot_window'))

    def test_file(self):
        flash = bytearray(b'\x5a' * (64 * MiB))
        files = self.files(self.el71, 8 * MiB + 4, flash)
        self.assertEqual([(s, len(d), n) for s, d, n in files], [
            (0xA08C0000, 0xA1000000 - 0xA08C0000, 'Apps1_From_008C.bin')])
        self.assertEqual({b for _, d, _ in files for b in set(d)}, {0xff})
        self.assertEqual(apps_image.apps_runs([(0x100, 0x100), (0, 0x100), (0x300, 0x10)]),
                         [(0, 0x200), (0x300, 0x10)])

    def test_file_end(self):
        """After the last block in use, at the smallest area's end at the earliest."""
        spans, block, least = [(0xA0800000, 8 * MiB), (0xA1000000, 8 * MiB)], 0x20000, 0xA1000000

        def install(top):
            def write(data, *args, **kw):
                data[:top] = b'\0' * top
                return ''
            return write
        for used, end in ((1, least), (8 * MiB, least), (8 * MiB + 1, least + block),
                          (9 * MiB - 1, least + MiB), (16 * MiB, least + 8 * MiB)):
            with self.subTest(used=used), tempfile.TemporaryDirectory() as out, \
                    patch.object(appstore, 'install', install(used)):
                (start, data, path), = apps_image.apps_area_image(
                    spans, lambda n, s: Path(out) / 'apps.bin', ['a.elf'], partition=0x200000,
                    block=block, least=least)
                self.assertEqual((start, start + len(data)), (0xA0800000, end))
                self.assertEqual(path.read_bytes(), data)

    def test_no_file_covers_another_region(self):
        """On every NewSGold board, with and without an image extending into the apps area: the apps files cover apps regions only."""
        boards = {}
        for board in ('el71', 'e71', 's75', 's68', 'c81'):
            image = boardgen.image_of(board)
            boards[board] = overlay.load(board, boardgen.DEFAULT_BOARDS, boardgen.DEFAULT_HWDB)
            for into in (False, True):
                fmap = json.loads(json.dumps(flashmap(board, image)))
                fmap['flash']['image_into_apps'] = into
                regions = fmap['flash']['region']
                others = [(r['start'], r['start'] + r['size'], r['name']) for r in regions if r['kind'] != 'apps']
                apps = [(r['start'], r['start'] + r['size']) for r in regions if r['kind'] == 'apps']
                self.assertFalse({'stock', 'crashlog'} & {r['kind'] for r in regions})
                for size in (6 * MiB, 7.5 * MiB) + ((9 * MiB,) if into else ()):
                    with self.subTest(board=board, into=into, size=size):
                        files = self.files(fmap, int(size))
                        self.assertEqual(len(files), 1, 'flash map 5: one apps run')
                        self.assertEqual(files[0][0] + len(files[0][1]), fmap['flash']['apps_min'],
                                         'an empty one ends at the smallest area')
                        self.assertLessEqual(max(b for _, b in apps), min(
                            v['start'] for v in boards[board].stock_ffs), 'below every stock volume')
                        for s, d, _ in files:
                            e = s + len(d)
                            covered = sum(max(0, min(e, b) - max(s, a)) for a, b in apps)
                            self.assertEqual(covered, e - s, f'{s:#x}-{e:#x} is all apps area')
                            for a, b, name in others:
                                if name == 'fw' and into:
                                    continue
                                self.assertFalse(a < e and s < b, f'{s:#x}-{e:#x} covers {name}')

    def test_sgold_apps_clear_of_stock(self):
        """The SGOLD layouts' apps ranges miss every stock volume, the kept sectors, EXIT and FW89's windows."""
        sys.path.insert(0, str(ROOT / 'tools/re'))
        import stock_volumes
        for lay, ranges in boardgen.SGOLD_APPS.items():
            used = [r for v in boardgen.SGOLD_MAPS[lay].values() for r in v]
            used += [boardgen.SGOLD_EXIT[lay], *stock_volumes.WINDOWS]
            for s, e in ranges:
                for a, b in used:
                    with self.subTest(layout=lay, range=f'{s:#x}-{e:#x}'):
                        self.assertFalse(a < e and s < b, f'covers {a:#x}-{b:#x}')



class Pieces(unittest.TestCase):
    def test_map5_pieces(self):
        """Flash map 5 (fw89_apps_flash.c): a partition that is all apps area is writable; one
        that also holds code (fw, the image's tail) is flasher only."""
        # S75: partitions 4-7 of 2 MiB, all apps area.
        self.assertEqual(apps_image.apps_pieces([(0xA0800000, 0x800000)], 0x200000),
                         [(0xA0800000, 0x800000, True)])
        # An S75 image whose tail reaches A083FFFF: partition 4 is flasher only.
        self.assertEqual(apps_image.apps_pieces([(0xA0840000, 0x7C0000)], 0x200000),
                         [(0xA0840000, 0x1C0000, False), (0xA0A00000, 0x600000, True)])
        # EL71/E71/S68: 8 MiB partitions; with the image in fw, partitions 1 and 2 are writable.
        runs = [(0xA0800000, 0x1000000)]
        self.assertEqual(apps_image.apps_pieces(runs, 0x800000), [(0xA0800000, 0x1000000, True)])
        # With the image's tail in partition 1, only partition 2 is writable.
        tail = [(0xA08C0000, 0xA1800000 - 0xA08C0000)]
        self.assertEqual(apps_image.apps_pieces(tail, 0x800000),
                         [(0xA08C0000, 0xA1000000 - 0xA08C0000, False), (0xA1000000, 0x800000, True)])


if __name__ == '__main__':
    unittest.main()
