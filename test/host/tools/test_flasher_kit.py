# SPDX-License-Identifier: MIT
"""Offline distribution tests. Synthetic images only."""
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
import embedded_audio  # noqa: E402
import flasher_kit as kit  # noqa: E402
import flasher_132 as selector  # noqa: E402
import flasher_ranges as ranges  # noqa: E402
from unittest.mock import patch  # noqa: E402


class Portable(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def test_bundle(self):
        files = {}
        for board in ('s75', 's68', 's66'):
            out = self.root / board
            files[board] = out / f'{board}.zip'
            out.mkdir()
            entries = {f'fw89-{board}.img': b'shared' if board != 's66' else b's66',
                       'gen/flashmap.json': board.encode(), 'flasher.py': b'helper', 'LICENSE': b''}
            kit.archive(files[board], entries)
            (out / 'private').mkdir()
            (out / 'private/backup.bin').write_bytes(b'personal')
        bundle = self.root / 'combined.zip'
        kit.bundle_132(files, bundle)
        with zipfile.ZipFile(bundle) as z:
            self.assertEqual(sum(name.endswith('.img') for name in z.namelist()), 2)
            self.assertEqual(z.read('sgold2/fw89-132x176.img'), b'shared')
            self.assertFalse(any('private' in name or name.endswith('.bin') for name in z.namelist()))
        files['s75'] = self.root / 'different.zip'
        entries['fw89-s75.img'] = b'other'
        kit.archive(files['s75'], entries)
        with self.assertRaises(ValueError):
            kit.bundle_132(files, bundle)

    def test_select(self):
        for model, size, offset in [('s66', 32, 0x210), ('s75', 64, 0x210), ('s68', 64, 0x3e000)]:
            backup = self.root / model
            with backup.open('wb') as f:
                f.truncate(size << 20)
                f.seek(offset)
                f.write(model.upper().encode())
            self.assertEqual(selector.identify(backup), model)
        with backup.open('r+b') as f:
            f.seek(0x210)
            f.write(b'S75')
        with self.assertRaises(ValueError):
            selector.identify(backup)

    def test_no_donor(self):
        header = self.root / 'fw89_embedded.h'
        header.write_bytes(b'stale private bytes')
        with patch.dict('os.environ', {}, clear=True):
            embedded_audio.generate(['s75', 's68'], self.root)
        self.assertNotIn(b'stale', header.read_bytes())
        self.assertNotIn(b'resources_', header.read_bytes())

    def test_reject_damaged_index(self):
        for tail in (b'', b'F89S', bytes(4096), ranges.marker('s75')):
            with self.assertRaises(ValueError):
                ranges.embedded(ranges.marker('s75') + tail, 's75', {})

    def test_preserve_local_files(self):
        out = kit.destination(self.root, 's68')
        out.mkdir(parents=True)
        (out / 'FW89-s68-Flasher.zip').write_bytes(b'kit')
        (out / '.generated').write_text(kit.inventory(out))
        extra = out / 'backup.bin'
        extra.write_bytes(b'personal')
        with self.assertRaises(ValueError):
            kit.clear(self.root, 's68')
        self.assertEqual(extra.read_bytes(), b'personal')
        extra.unlink()
        kit.clear(self.root, 's68')
        self.assertFalse(out.exists())
