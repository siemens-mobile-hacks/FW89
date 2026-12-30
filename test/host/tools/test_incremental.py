# SPDX-License-Identifier: MIT
"""Incremental kit builds must notice input and output changes."""
import concurrent.futures
import json
import subprocess
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import fw89  # noqa: E402
from java import build_midp  # noqa: E402


class Incremental(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def file(self, name, data='data'):
        f = self.root / name
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_text(data)
        return f

    def test_cached_config_requires_sieffs(self):
        self.file('tree.json', '{}')
        config = self.file('nuttx/.config', '# CONFIG_FS_SIEFFS is not set')
        self.file('gen/defconfig.fragment', '')
        self.file('fw89/os/nuttx/boards/pmb887x/configs/common/boardgen.defconfig', '')
        with patch.object(fw89, 'tree_stamp', return_value={}), \
                patch.object(fw89, 'nuttx_sources', return_value={}), \
                patch.object(fw89, 'config_extra', return_value=b''):
            args = self.root, 'sgold-full', self.root / 'gen', False, None
            with self.assertRaisesRegex(fw89.BuildError, 'CONFIG_FS_SIEFFS'):
                fw89.prepare_tree(*args)
            config.write_text('CONFIG_FS_SIEFFS=y')
            self.assertFalse(fw89.prepare_tree(*args))

    def test_source_set(self):
        source = self.file('hal/driver.c')
        original = fw89.fingerprint([source.parent])
        source.write_text('edit')
        self.assertNotEqual(original, fw89.fingerprint([source.parent]))
        source.write_text('data')
        added = self.file('hal/extra.c')
        self.assertNotEqual(original, fw89.fingerprint([source.parent]))
        added.unlink()
        self.assertEqual(original, fw89.fingerprint([source.parent]))

    def test_shared_archives(self):
        repo = self.root / 'nuttx'
        subprocess.run(['git', 'init', '-q', repo], check=True)
        source = self.file('nuttx/input')

        def commit():
            fw89.git(repo, 'add', 'input')
            fw89.git(repo, '-c', 'user.name=test', '-c', 'user.email=test@example.org',
                     'commit', '-qm', 'test')
            return fw89.git(repo, 'rev-parse', 'HEAD')

        with patch.object(fw89, 'ROOT', self.root):
            rev = commit()
            a, b = self.root / 'a', self.root / 'b'
            with concurrent.futures.ThreadPoolExecutor(2) as pool:
                list(pool.map(lambda d: fw89.archive(repo, d, rev), [a, b]))
            (a / 'input').write_text('patched')
            self.assertEqual((b / 'input').read_text(), 'data')
            source.write_text('changed')
            fw89.archive(repo, self.root / 'c', commit())
            self.assertEqual((self.root / 'c/input').read_text(), 'changed')
            self.assertEqual(len(list((self.root / 'build/nuttx-archives').glob('*.tar'))), 2)

    def test_export(self):
        tree = self.root / 'nuttx-test'
        for name in ('tree.json', 'nuttx/.config', 'head.o', 'ld.script', 'export/libs/libboard.a'):
            self.file('nuttx-test/' + name)
        stamp = tree / 'export.json'
        stamp.write_text(json.dumps({'inputs': 'first', 'outputs': fw89.export_files(tree)}))
        self.assertTrue(fw89.valid_export(tree, 'first'))
        self.assertFalse(fw89.valid_export(tree, 'changed'))
        lib = tree / 'export/libs/libboard.a'
        lib.unlink()
        self.assertFalse(fw89.valid_export(tree, 'first'))
        lib.write_text('data')
        with patch.object(fw89, 'export_key', return_value='changed'), \
                patch.object(fw89, 'prepare_tree', side_effect=fw89.BuildError('interrupted')):
            with self.assertRaises(fw89.BuildError):
                fw89.build_export(self.root, 'test', 'test', None, False, 1, None, True)
        self.assertFalse(fw89.valid_export(tree, 'first'))

    def test_nuttx_make_flags(self):
        config = self.file('os/nuttx/boards/pmb887x/configs/test/defconfig')
        rules = self.file('os/nuttx/boards/pmb887x/scripts/Make.defs', 'CFLAGS += -Os')
        fragment = self.file('gen/defconfig.fragment')
        with patch.object(fw89, 'ROOT', self.root), \
                patch.object(fw89, 'NUTTX_CONFIGS', config.parents[1]), \
                patch.object(fw89, 'NUTTX_PATCHES', self.root / 'os/nuttx/patches'), \
                patch.object(fw89, 'git', return_value='same'):
            original = fw89.tree_stamp('test', fragment)
            rules.write_text('CFLAGS += -O2')
            self.assertNotEqual(original, fw89.tree_stamp('test', fragment))
            rules.write_text('CFLAGS += -Os')
            self.assertEqual(original, fw89.tree_stamp('test', fragment))

    def test_midp(self):
        a = SimpleNamespace(out=self.root, jdk=self.root, preverify=self.file('preverify'),
                            cldc=self.root / 'cldc.zip')
        for name in ('bin/javac', 'lib/tools.jar', 'jre/lib/rt.jar', 'pixel.bdf'):
            self.file(name)
        source = self.file('src/Main.java')

        def cldc(year, contents):
            with zipfile.ZipFile(a.cldc, 'w') as z:
                z.writestr(zipfile.ZipInfo('Test.class', (year, 1, 1, 0, 0, 0)), contents)

        with patch.multiple(build_midp, SRC=source.parent, FONTS=self.root, FONT_FILES={10: 'pixel.bdf'}), \
                patch.object(build_midp, 'build', side_effect=lambda *_: self.file(build_midp.JAR)) as build:
            cldc(2021, 'same')
            build_midp.incremental_build(a)
            cldc(2022, 'same')
            build_midp.incremental_build(a)
            self.assertEqual(build.call_count, 1)
            cldc(2022, 'new')
            build_midp.incremental_build(a)
            source.write_text('edit')
            build_midp.incremental_build(a)
            self.file(build_midp.JAR, 'corrupt')
            build_midp.incremental_build(a)
            self.assertEqual(build.call_count, 4)
