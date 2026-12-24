# SPDX-License-Identifier: MIT
"""tools/upd89.py: what it packs and refuses; tools/check_updater.py on readelf's output."""
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import check_updater  # noqa: E402
import upd89  # noqa: E402

CORE = b'\xff' * 0x3C + b'CJKTFW89' + bytes(16) + b'240x320\0' + bytes(100)


class Pack(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)

    def pack(self, *parts, name='FW89', description='', images=()):
        files = []
        for i, (offset, data) in enumerate(parts):
            (self.dir / f'{i}').write_bytes(data)
            files.append((offset, self.dir / f'{i}'))
        return upd89.pack(self.dir / 'u.upd89', name, '1', description, list(images), files)

    def test_contents(self):
        text = self.pack((0x800000, b'apps'), (0x80000, CORE), description='One\nTwo')
        self.assertEqual(text, 'Name: FW89\nVersion: 1\nDescription: One\nDescription: Two\n'
                               'Image: 240x320\nFile: 0x80000 00080000.bin\n'
                               'File: 0x800000 00800000.bin\n')
        with zipfile.ZipFile(self.dir / 'u.upd89') as z:
            self.assertEqual(z.namelist(), ['manifest', '00080000.bin', '00800000.bin'])
            self.assertEqual(z.read('00080000.bin'), CORE)
            self.assertEqual(z.read('manifest').decode(), text)
        first = (self.dir / 'u.upd89').read_bytes()
        self.pack((0x800000, b'apps'), (0x80000, CORE), description='One\nTwo')
        self.assertEqual((self.dir / 'u.upd89').read_bytes(), first)

    def test_refused(self):
        for parts, kw in (([], {}),
                          ([(0x80000, b'no image')], {}),
                          ([(0x80000, CORE), (0x80010, b'x')], {}),
                          ([(0x800001, b'x')], {}),
                          ([(0x800000, b'')], {}),
                          ([(0x800000, b'x')], {'name': 'two\nlines'}),
                          ([(0x800000, b'x')], {'name': 'n' * 64}),
                          ([(0x800000, b'x')], {'description': 'd' * 512})):
            with self.assertRaises(upd89.UpdateError):
                self.pack(*parts, **kw)


ELF = """
  [ 0]                   NULL            00000000 000000 000000 00      0   0  0
  [ 1] .table            NOBITS          00080000 001000 004000 00  WA  0   0 16384
  [ 2] .text             PROGBITS        00084000 001000 00d7e0 00 WAX  0   0 32
  [ 3] .bss              NOBITS          {bss} 002000 05e000 00  WA  0   0 32
  [ 4] .debug_info       PROGBITS        00000000 00e800 022b6b 00      0   0  1
"""


class Updater(unittest.TestCase):
    def test_in_ram(self):
        self.assertEqual(check_updater.check(ELF.format(bss='a8f00000')), [])

    def test_in_flash(self):
        self.assertEqual(len(check_updater.check(ELF.format(bss='a0080000'))), 1)

    def test_nothing_read(self):
        self.assertTrue(check_updater.check(''))


if __name__ == '__main__':
    unittest.main()
