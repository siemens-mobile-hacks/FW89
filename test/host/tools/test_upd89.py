# SPDX-License-Identifier: MIT
"""tools/upd89.py and tools/sgold/update.py: what they pack and refuse; tools/check_updater.py on
readelf's output."""
import re
import struct
import sys
import tempfile
import unittest
import unittest.mock
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import check_updater  # noqa: E402
import full_update  # noqa: E402
import upd89  # noqa: E402
from sgold import contract, full, start, update  # noqa: E402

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
                               f'SDK: {upd89.sdk_version()}\nImage: 240x320\nFile: 0x80000 00080000.bin\n'
                               'File: 0x800000 00800000.bin\n')
        with zipfile.ZipFile(self.dir / 'u.upd89') as z:
            self.assertEqual(z.namelist(), ['manifest', '00080000.bin', '00800000.bin'])
            self.assertEqual(z.read('00080000.bin'), CORE)
            self.assertEqual(z.read('manifest').decode(), text)
        first = (self.dir / 'u.upd89').read_bytes()
        self.pack((0x800000, b'apps'), (0x80000, CORE), description='One\nTwo')
        self.assertEqual((self.dir / 'u.upd89').read_bytes(), first)

    def test_sdk(self):
        self.assertRegex(upd89.sdk_version(), r'^\d+\.\d+$')
        self.assertNotIn('SDK', self.pack((0x800000, b'apps')))
        text = upd89.pack(self.dir / 'u.upd89', 'FW89', '1', '', [], [(0x80000, CORE)], sdk='1.0')
        self.assertIn('\nSDK: 1.0\n', text)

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


def sgold_image(size=0x1000):
    body = bytearray(CORE[:0x100].ljust(0x100, b'\xff') + b'b' * (size - 0x100 - contract.TAIL))
    struct.pack_into('<II', body, 0, 0xE51FF004, 0xA0840100)
    body[0x44] = 2
    struct.pack_into('<H8s4xI', body, 0x52, 333, b's66full\0', 0xFFFFFFFF)
    return contract.image(start.make(), contract.seal(body))


class Sgold(unittest.TestCase):
    def test_pack(self):
        image = sgold_image()
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / 'u.upd89'
            text = update.pack(out, image, '1')
            self.assertEqual(text, f'Name: FW89\nVersion: 1\nSDK: {upd89.sdk_version()}\nImage: s66full\n'
                                   'Layout: a\nLayout: b88\n'
                                   'Layout: b72\nLayout: b56\nLayout: sk65\nFile: 0x80000 00080000.bin\n'
                                   'File: 0x840000 00840000.bin\n')
            with zipfile.ZipFile(out) as z:
                self.assertEqual(z.read('00080000.bin'), image[:0x20000])
                self.assertEqual(z.read('00840000.bin'), image[0x7C0000:])
                self.assertEqual(len(image), 0x7C1000)

    def test_refused(self):
        # The Start, the gap where the stock's data stays, and the body.
        for at in (0x200, 0x30000, 0x7C0800):
            image = bytearray(sgold_image())
            image[at] = 0
            with self.subTest(at=hex(at)), self.assertRaises(ValueError):
                update.parts(bytes(image))

    def test_id(self):
        """The phone's id is the one tools/sgold/full.py asks of an image."""
        header = Path(__file__).resolve().parents[3] / 'platform/include/platform/updater_runs.h'
        name = re.search(r'UPDATER_SGOLD_IMAGE "(\w+)"', header.read_text())[1]
        full.validate_image(sgold_image())
        for at in (0, full.BODY - full.START):
            self.assertEqual(sgold_image()[at + 0x54:at + 0x5C], name.encode() + b'\0')


class WithApps(unittest.TestCase):
    def test_places(self):
        """Whole apps areas, no app where the phone wouldn't find it, and nothing above apps_min."""
        seen = []

        def install(data, base, spans, core, packages, managed):
            self.assertTrue(managed)
            seen.append([(a - full_update.BASE, a + n - full_update.BASE) for a, n, _, _ in spans])

        with unittest.mock.patch.object(full_update.appstore, 'install', install):
            a, b = full_update.sgold('', [])
            runs = [[(at, at + len(data)) for at, data in parts] for _, parts, _ in (a, b)]
            self.assertEqual(runs, [[(0x1000000, 0x1800000)],
                                    [(0xA0000, 0x200000), (0x220000, 0x800000), (0xE00000, 0x1200000)]])
            self.assertEqual(sorted(a[2] + b[2]), sorted(update.layouts()))
            self.assertEqual(seen, [runs[0], full_update.SGOLD_B_SPANS])
            for phones in full_update.SGOLD2.values():
                (_, [(at, data)], _), = full_update.sgold2('', [], phones, 0x700000)
                self.assertEqual((at, at + len(data)), (0x800000, 0x1000000))


ELF = """
  [ 0]                   NULL            00000000 000000 000000 00      0   0  0
  [ 1] .table            NOBITS          {table} 001000 004000 00  WA  0   0 16384
  [ 2] .text             PROGBITS        00084000 001000 00d7e0 00 WAX  0   0 32
  [ 3] .bss              NOBITS          {bss} 002000 05e000 00  WA  0   0 32
  [ 4] .debug_info       PROGBITS        00000000 00e800 022b6b 00      0   0  1
"""


def elf(bss, table='00080000'):
    return ELF.format(bss=bss, table=table)


class Updater(unittest.TestCase):
    def test_in_ram(self):
        self.assertEqual(check_updater.check(elf('a8f00000')), [])

    def test_in_flash(self):
        self.assertEqual(len(check_updater.check(elf('a0080000'))), 1)

    def test_sgold_end(self):
        self.assertEqual(check_updater.check(elf('a8700000'), 0xA8800000), [])
        self.assertEqual(len(check_updater.check(elf('a8f00000'), 0xA8800000)), 1)

    def test_sgold_table(self):
        self.assertEqual(check_updater.check(elf('a8700000', 'a87f8000'), 0xA8800000), [])
        for table in ('a87f0000', 'a87fc000', 'a0080000'):  # the vectors' page, past the end, the flash
            self.assertEqual(len(check_updater.check(elf('a8700000', table), 0xA8800000)), 1)

    def test_nothing_read(self):
        self.assertTrue(check_updater.check(''))


if __name__ == '__main__':
    unittest.main()
