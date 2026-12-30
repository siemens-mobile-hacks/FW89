# SPDX-License-Identifier: MIT
"""tools/image_files.py, and tools/fw89.py's commands with it: no output overwrites an input or a
dump, and the default packages are the build's own."""
import argparse
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
import fw89  # noqa: E402
import image_files  # noqa: E402


class Files(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.dump = self.dir / 'dump.bin'
        self.dump.write_bytes(b'dump')
        env = {k: v for k, v in os.environ.items() if not k.startswith('FW89_')}
        patcher = patch.dict(os.environ, env, clear=True)
        patcher.start()
        self.addCleanup(patcher.stop)

    def refused(self, *args):
        return self.assertRaisesRegex(ValueError, 'refusing to overwrite input', msg=args)

    def test_same_file(self):
        link, hard = self.dir / 'link', self.dir / 'hard'
        link.symlink_to(self.dump)
        os.link(self.dump, hard)
        for out in (self.dump, link, hard, self.dir / 'x/../dump.bin'):
            with self.refused(out):
                image_files.check_outputs([None, out], [None, self.dump])
        with self.refused('in a directory'):
            image_files.check_outputs([self.dir / 'new.bin'], [self.dir])
        image_files.check_outputs([self.dir / 'new.bin'], [self.dump])

    def test_dumps_of_the_environment(self):
        for name in ('FW89_FULLFLASH_S75', 'FW89_EMU_FULLFLASH_S75', 'FW89_AUDIO_S66'):
            with patch.dict(os.environ, {name: str(self.dump)}), self.refused(name):
                image_files.check_outputs([self.dump], [])

    def test_mkdata(self):
        for out, source, env in ((self.dump, None, {'FW89_FULLFLASH_EL71': str(self.dump)}),
                                 (self.dir / 'data.img', self.dir, {})):
            a = argparse.Namespace(empty=False, out=str(out), dir=source, board='el71')
            with patch.dict(os.environ, env), patch.object(fw89, 'make_data_image') as make:
                with self.assertRaisesRegex(fw89.BuildError, 'refusing'):
                    fw89.cmd_mkdata(a)
                make.assert_not_called()

    def flash(self, **kw):
        """make_flash() of a stand-in image, which must not run anything."""
        out = self.dir / 'out'
        (out / 'gen').mkdir(parents=True, exist_ok=True)
        img = out / 'fw89.img'
        img.write_bytes(b'image')
        (out / 'gen/flashmap.json').write_text(json.dumps({'flash': {'base': 0xA0000000}}))
        ran = AssertionError('something was written')
        with patch.multiple(fw89, out_dir=lambda *a: out, image_path=lambda *a: img, run=unittest.mock.Mock(side_effect=ran),
                            make_data_image=unittest.mock.Mock(side_effect=ran)), \
                patch.object(fw89.apps_image, 'apps_spans', return_value=[(0xA0800000, 0x100000)]):
            args = {'flash': self.dir / 'flash.bin', 'blank_data': True, **kw}
            fw89.make_flash('el71', 'fw89', self.dump, **args)

    def test_flash(self):
        package = self.dir / 'app.elf'
        package.write_bytes(b'app')
        other = self.dir / 'other.bin'
        other.write_bytes(b'other')
        files = self.dir / 'files'
        files.mkdir()
        (self.dir / 'dump-data.img').symlink_to(self.dump)
        for kw in ({'flash': self.dump}, {'install_out': self.dump}, {'apps_out': str(self.dump)},
                   {'apps_out': str(package), 'packages': [package]},
                   {'install_out': other, 'also': [f'e71={other}']},
                   {'flash': files / 'flash.bin', 'data_dir': files},
                   {'flash': self.dir / 'dump.x', 'data_dir': files}):
            with self.subTest(kw), self.assertRaisesRegex(fw89.BuildError, 'refusing'):
                self.flash(**kw)
        self.assertEqual(self.dump.read_bytes(), b'dump')
        with self.assertRaisesRegex(AssertionError, 'something was written'):
            self.flash(apps_out=str(self.dir / 'apps{n}.bin'))

    def test_s66_flash(self):
        out = self.dir / 'out'
        out.mkdir()
        (out / 'fw89-sgold.img').touch()
        a = argparse.Namespace(board=['s66'], config='fw89', data_dir=None, blank_data=False,
                               out=self.dir / 'new/flash.bin', also=None, install_out=None, base=self.dump,
                               apps_out=str(self.dump), apps_b_out=None, package=None, no_default_packages=True)
        with patch.multiple(fw89, out_dir=lambda *a: out, run=unittest.mock.DEFAULT) as mocks, \
                self.assertRaisesRegex(fw89.BuildError, 'refusing'):
            fw89.cmd_flash(a)
        mocks['run'].assert_not_called()

        package = self.dir / 'example.pkg89'
        package.write_bytes(b'app')
        a.package = [package]
        apps = self.dir / 'apps.bin'
        a.apps_out = str(apps)
        alias = self.dir / 'alias'
        os.link(self.dump, alias)
        for a.apps_b_out in (alias, out / 'fw89-sgold.img', package, a.out, apps):
            with self.subTest(output=a.apps_b_out), patch.object(fw89, 'out_dir', return_value=out), \
                    patch.object(fw89, 'run') as run, self.assertRaisesRegex(fw89.BuildError, 'refusing'):
                fw89.cmd_flash(a)
            run.assert_not_called()
        self.assertEqual(self.dump.read_bytes(), b'dump')
        self.assertEqual(package.read_bytes(), b'app')
        self.assertFalse(a.out.parent.exists())

    def test_tools(self):
        for cmd in (['upd89.py', 'pack', '--name', 'x', '--version', '1', '-o', self.dump, f'0={self.dump}'],
                    ['romfs.py', '--img', self.dump, '--asm', self.dir / 'a.S', self.dump],
                    ['ramboot/mkram.py', '--elf', self.dump, '--board', 'el71', '--out', self.dump]):
            with self.subTest(cmd[0]):
                r = subprocess.run([sys.executable, ROOT / 'tools' / cmd[0], *cmd[1:]], capture_output=True, text=True)
                self.assertNotEqual(r.returncode, 0)
                self.assertIn('refusing to overwrite input', r.stderr)
                self.assertEqual(self.dump.read_bytes(), b'dump')

    def test_default_packages(self):
        packages = self.dir / 'packages'
        packages.mkdir()
        for name in ('music.elf', 'codecs.so', 'video.pkg89', 'dropped.elf'):
            (packages / name).touch()
        with patch.object(fw89, 'out_dir', return_value=self.dir):
            with self.assertRaisesRegex(fw89.BuildError, r'no packages.txt.*build it again'):
                fw89.default_packages('el71')
            (packages / 'packages.txt').write_text('video.pkg89\nmusic.elf\ncodecs.so\n')
            self.assertEqual([p.name for p in fw89.default_packages('el71')],
                             ['codecs.so', 'music.elf', 'video.pkg89'])
            (packages / 'music.elf').unlink()
            with self.assertRaisesRegex(fw89.BuildError, 'music.elf missing'):
                fw89.default_packages('el71')
            (packages / 'packages.txt').write_text('\n')
            self.assertEqual(fw89.default_packages('el71'), [])


if __name__ == '__main__':
    unittest.main()
