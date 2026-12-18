# SPDX-License-Identifier: MIT
"""tools/apps_image.py: the apps area's spans from a board's map and the image's size (D111), and
the apps-area file: erased spans, the flash's bytes between them, nothing of the core image."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
import apps_image  # noqa: E402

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
        both = [(0xA0800000, 7.5 * MiB), (0xA1000000, 8 * MiB)]
        self.assertEqual(apps_image.apps_spans(self.s75, 7 * MiB), both)
        self.assertEqual(apps_image.apps_spans(self.el71, 7 * MiB), both)
        # The EL71 image may run past fw (image_into_apps): its apps area starts at the next block.
        self.assertEqual(apps_image.apps_spans(self.el71, 8 * MiB + 4),
                         [(0xA08C0000, 0xA0F80000 - 0xA08C0000), (0xA1000000, 8 * MiB)])
        with self.assertRaisesRegex(ValueError, 'runs into the apps region'):
            apps_image.apps_spans(self.s75, 8 * MiB)

    def test_file(self):
        spans = apps_image.apps_spans(self.el71, 8 * MiB + 4)
        flash = bytearray(b'\x5a' * (64 * MiB))
        with tempfile.TemporaryDirectory() as out:
            path = Path(out) / 'apps.bin'
            start, _ = apps_image.apps_area_image(spans, path, flash=flash)
            data = path.read_bytes()
        self.assertEqual(start, 0xA08C0000)
        self.assertEqual(len(data), 0xA1800000 - start)
        self.assertEqual(data[:0xA0F80000 - start], b'\xff' * (0xA0F80000 - start))
        self.assertEqual(data[0xA0F80000 - start:0xA1000000 - start], b'\x5a' * 0x80000)
        self.assertEqual(data[0xA1000000 - start:], b'\xff' * (8 * MiB))
        with tempfile.TemporaryDirectory() as out:
            apps_image.apps_area_image(spans, Path(out) / 'erased.bin')
            self.assertEqual(set((Path(out) / 'erased.bin').read_bytes()), {0xff})


if __name__ == '__main__':
    unittest.main()
