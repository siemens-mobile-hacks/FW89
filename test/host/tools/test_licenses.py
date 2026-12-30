# SPDX-License-Identifier: MIT
"""tools/licenses/gen_licenses.py: the real tree passes its checks and gives each density's
components, packed (raw deflate); NuttX's LICENSE is narrowed to what is linked; a vendored
directory without a licence file, a missing licence file, a manifest row THIRD_PARTY.md lacks
or a submodule pin THIRD_PARTY.md does not name fail. test/host/ui/test_licenses.c unpacks the texts with the firmware's fw89_inflate."""
import importlib.util
import re
import shutil
import sys
import tomllib
import unittest
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / 'tools' / 'licenses' / 'gen_licenses.py'
WORK = ROOT / 'build' / 'host-tests' / 'licenses'

spec = importlib.util.spec_from_file_location('gen_licenses', TOOL)
gen = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gen)

NUTTX = """Apache License text.

======================================================================
Third party notices
======================================================================

libs/libc/a.c
=============

  Notice A.

General notice
==============

  Notice for no file in particular.

Section B
  libs/libc/b.c
  libs/libc/b.h
==============

  Notice B.
"""


def names(c_file):
    return re.findall(r'^\t\{"([^"]+)", "', c_file.read_text(), re.M)


class Licenses(unittest.TestCase):
    def setUp(self):
        shutil.rmtree(WORK, ignore_errors=True)

    def test_tree_passes(self):
        self.assertEqual(gen.main(['--check']), 0)

    def test_densities(self):
        for density, has, lacks in (('regular', 'Noto fonts', 'Ark Pixel Font'),
                                    ('compact', 'Ark Pixel Font', 'Noto fonts')):
            out = WORK / density
            self.assertEqual(gen.main(['--density', density, '--out', str(out), '--plain']), 0)
            got = names(out / 'fw89_licenses.c')
            self.assertEqual(got[0], 'FW89')
            self.assertIn('Apache NuttX', got)
            self.assertIn(has, got)
            self.assertNotIn(lacks, got)
            self.assertNotIn('Osmocom', got)
            text = (out / 'fw89_licenses_plain.c').read_text()
            self.assertTrue(text.isascii())
            self.assertIn('Permission is hereby granted', text)
            # The optional C output holds the texts packed only.
            self.assertNotIn('Permission is hereby granted', (out / 'fw89_licenses.c').read_text())

    def test_firmware_text(self):
        WORK.mkdir(parents=True)
        out = WORK / 'firmware.txt'
        self.assertEqual(gen.main(['--density', 'regular', '--text', '--out', str(out)]), 0)
        self.assertIn('Permission is hereby granted', out.read_text())
        self.assertEqual(list(WORK.iterdir()), [out])

    def test_every_package_has_its_texts(self):
        manifest = tomllib.loads(gen.MANIFEST.read_text())
        out = WORK / 'LICENSES.txt'
        out.parent.mkdir(parents=True)
        packages = {}
        for c in manifest['component']:
            homes = c.get('package', [])
            for package in [homes] if isinstance(homes, str) else homes:
                packages.setdefault(package, []).append(c['name'])
        self.assertIn('j2me', packages)
        for package, components in packages.items():
            with self.subTest(package=package):
                self.assertEqual(gen.main(['--package', package, '--out', str(out)]), 0)
                for name in components:
                    self.assertIn(name + ' (', out.read_text())
        out.unlink()
        self.assertEqual(gen.main(['--package', 'nothing', '--out', str(out)]), 1)
        self.assertFalse(out.exists())

    def test_packed(self):
        text = 'Copyright (c) 2026\n\nPermission is hereby granted, ' * 40
        data = gen.packed(text)
        self.assertLess(len(data), len(text) // 4)
        self.assertEqual(zlib.decompress(data, -15).decode(), text)

    def test_every_manifest_row_is_in_third_party(self):
        rows = gen.third_party_rows()
        manifest = tomllib.loads(gen.MANIFEST.read_text())
        for c in manifest['component']:
            if c['row'] != 'FW89':
                self.assertIn(c['row'], rows)

    def test_nuttx_filter(self):
        kept = gen.nuttx_license(NUTTX, {'b'})
        self.assertIn('Apache License text.', kept)
        self.assertIn('Notice B.', kept)
        self.assertIn('Notice for no file in particular.', kept)
        self.assertNotIn('Notice A.', kept)
        kept = gen.nuttx_license(NUTTX, {'a'})
        self.assertIn('Notice A.', kept)
        self.assertNotIn('Notice B.', kept)

    def test_apache_only(self):
        dual = 'Mbed TLS files are provided under a dual license.\n\nApache License\n' \
               'Version 2.0\n\nEND OF TERMS\n\n=============\n\nGNU GENERAL PUBLIC LICENSE\n'
        kept = gen.apache_only(dual)
        self.assertIn('END OF TERMS', kept)
        self.assertNotIn('GNU GENERAL', kept)
        self.assertTrue(kept.endswith('under the Apache License 2.0.\n'))
        self.assertEqual(gen.apache_only('plain\n'), 'plain\n\nFW89 takes this code '
                         'under the Apache License 2.0.\n')

    def test_other_scripts(self):
        self.assertEqual(gen.plain('Copyright © 2026\n此字\n型\n'),
                         'Copyright (c) 2026\n' + gen.OTHER_SCRIPT + '\n')

    def tree(self):
        """A copy of the files check() reads, in WORK, as the generator's ROOT."""
        for rel in ('THIRD_PARTY.md', 'LICENSE'):
            (WORK / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(ROOT / rel, WORK / rel)
        manifest = tomllib.loads(gen.MANIFEST.read_text())
        for c in manifest['component']:
            for f in c['files']:
                if not f.startswith('{'):
                    (WORK / f).parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy(ROOT / f, WORK / f)
        for d in manifest['exempt']:
            (WORK / d).mkdir(parents=True, exist_ok=True)
        for d in gen.VENDORED_DIRS:
            (WORK / d).mkdir(parents=True, exist_ok=True)
        return manifest

    def check_in(self, manifest):
        saved = gen.ROOT, gen.THIRD_PARTY
        gen.ROOT, gen.THIRD_PARTY = WORK, WORK / 'THIRD_PARTY.md'
        try:
            gen.check(manifest)
        finally:
            gen.ROOT, gen.THIRD_PARTY = saved

    def test_copy_passes(self):
        self.check_in(self.tree())

    def test_vendored_without_licence(self):
        manifest = self.tree()
        (WORK / 'third_party/newlib').mkdir()
        (WORK / 'third_party/newlib/x.c').write_text('')
        with self.assertRaisesRegex(gen.Error, 'third_party/newlib: vendored without a licence'):
            self.check_in(manifest)

    def test_missing_licence_file(self):
        manifest = self.tree()
        (WORK / 'third_party/lvgl/LICENCE.txt').unlink()
        with self.assertRaisesRegex(gen.Error, 'LVGL v9: licence file'):
            self.check_in(manifest)

    def test_unknown_row(self):
        manifest = self.tree()
        manifest['component'].append({'row': 'Nothing', 'name': 'x', 'license': 'x',
                                      'files': ['LICENSE']})
        with self.assertRaisesRegex(gen.Error, "'Nothing' is not a row"):
            self.check_in(manifest)

    def test_stale_pin(self):
        pinned = gen.submodule_pins()['third_party/sieffs']
        gen.check_pins({'third_party/sieffs': pinned})
        with self.assertRaisesRegex(gen.Error, f"'sieffs' names {pinned[:7]}, but third_party/sieffs "
                                    "is at 1234567"):
            gen.check_pins({'third_party/sieffs': '1234567' + '0' * 33})


if __name__ == '__main__':
    sys.exit(unittest.main())
