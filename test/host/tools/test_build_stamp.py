# SPDX-License-Identifier: MIT
"""An image is only left alone when nothing it is made of and nothing it left has changed
(tools/build_stamp.py), and every script builds the images of one list (tools/targets.py)."""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import build_stamp  # noqa: E402
import fw89  # noqa: E402
import targets  # noqa: E402


def git(repo, *args):
    subprocess.run(['git', '-C', repo, '-c', 'user.name=t', '-c', 'user.email=t@example.org',
                    '-c', 'protocol.file.allow=always', *args], check=True, capture_output=True)


class Stamp(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root, self.lib = Path(tmp.name) / 'tree', Path(tmp.name) / 'lib'
        for repo in (self.lib, self.root):
            repo.mkdir()
            git(repo, 'init', '-q')
            (repo / 'a.c').write_text('one')
            (repo / '.gitignore').write_text('build/\n')
            git(repo, 'add', '.')
            git(repo, 'commit', '-qm', 'first')
        git(self.root, 'submodule', 'add', '-q', self.lib, 'third_party/lib')
        git(self.root, 'commit', '-qm', 'lib')
        self.dump = Path(tmp.name) / 'dump.bin'
        self.dump.write_bytes(b'stock')
        env = {k: v for k, v in os.environ.items() if not k.startswith('FW89_')}
        patcher = patch.dict(os.environ, env | {'FW89_FULLFLASH_S75': str(self.dump)}, clear=True)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.out = self.root / 'build/image'
        (self.out / 'gen').mkdir(parents=True)
        (self.out / 'fw89-x.img').write_text('image')
        (self.out / 'gen/board.h').write_text('board')
        (self.root / 'build/osmocom-src').mkdir()
        self.key = self.inputs()
        build_stamp.save(self.out, self.key, [self.out])

    def inputs(self, target='x'):
        return build_stamp.inputs(self.root, target)

    def current(self):
        return build_stamp.current(self.out, self.inputs(), [self.out])

    def test_unchanged(self):
        self.assertTrue(self.current())
        os.utime(self.root / 'a.c', (1, 1))
        os.utime(self.out / 'fw89-x.img', (1, 1))
        self.assertTrue(self.current())

    def test_every_input(self):
        def write(path, data):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(data)

        module = self.root / 'third_party/lib'
        changes = {
            'an edited file': lambda: write(self.root / 'a.c', 'two'),
            'a new file': lambda: write(self.root / 'new/b.c', 'b'),
            'a file made executable': lambda: (self.root / 'a.c').chmod(0o755),
            'a deleted file': lambda: (self.root / 'a.c').unlink(),
            'an edited file of a library': lambda: write(module / 'a.c', 'two'),
            'a new file of a library': lambda: write(module / 'c.c', 'c'),
            'a commit of a library': lambda: git(module, 'commit', '-qam', 'x', '--allow-empty'),
            'a commit': lambda: git(self.root, 'commit', '-qm', 'x', '--allow-empty'),
            'the Osmocom sources': lambda: write(self.root / 'build/osmocom-src/o.c', 'o'),
            "a stock dump's bytes": lambda: self.dump.write_bytes(b'other'),
            'a build variable': lambda: os.environ.update(FW89_PHONEME_FLAGS='-O3'),
        }
        seen = {self.key}
        for name, change in changes.items():
            with self.subTest(name):
                change()
                key = self.inputs()
                self.assertNotIn(key, seen)
                seen.add(key)
        self.assertNotEqual(self.inputs('x'), self.inputs('y'))

    def test_routing_dump_search(self):
        first = self.root.parent / 'stocks'
        second = self.root.parent / 'other'
        first.mkdir()
        for folders, dump in [([first], first / 'nested/c65.bin'),
                              ([first, second], second / 'c65.bin')]:
            with self.subTest(dump=dump):
                dump.parent.mkdir()
                with dump.open('wb') as f:
                    f.seek(0x210)
                    f.write(b'C65\0')
                    f.truncate(32 << 20)
                os.environ['FW89_SGOLD_DUMPS'] = os.pathsep.join(map(str, folders))
                key = self.inputs()
                date = dump.stat().st_mtime_ns
                with dump.open('r+b') as f:
                    f.write(b'x')
                os.utime(dump, ns=(date, date))
                self.assertNotEqual(key, self.inputs())
                dump.unlink()

    def test_second_edit(self):
        """An edited file that is edited again: git reports the same state for both."""
        (self.root / 'a.c').write_text('two')
        first = self.inputs()
        (self.root / 'a.c').write_text('six')
        self.assertNotEqual(first, self.inputs())

    def test_not_an_input(self):
        os.environ.update(FW89_BUILD_JOBS='3', FW89_CHECK_START='1', FW89_CCACHE='0')
        moved = self.dump.with_name('moved.bin')
        self.dump.rename(moved)
        os.environ['FW89_FULLFLASH_S75'] = str(moved)
        self.assertTrue(self.current())

    def test_every_output(self):
        for name, change in {
                'another image': lambda: (self.out / 'fw89-x.img').write_text('IMAGE'),
                'generated files': lambda: (self.out / 'gen/board.h').write_text('BOARD'),
                'an image gone': lambda: (self.out / 'fw89-x.img').unlink()}.items():
            with self.subTest(name):
                build_stamp.save(self.out, self.key, [self.out])
                self.assertTrue(self.current())
                change()
                self.assertFalse(self.current())
        (self.out / 'flash.bin').write_text('of a test')
        build_stamp.save(self.out, self.key, [self.out])
        (self.out / 'flash.bin').write_text('of another')
        self.assertTrue(self.current())

    def test_builds(self):
        """fw89.py: a failed build, --fresh and an edit during the build leave nothing to reuse."""
        def build(fresh=False, during=lambda: None):
            with fw89.made('image', fresh) as needed:
                if needed:
                    during()
            return needed

        with patch.object(fw89, 'ROOT', self.root), patch.object(fw89, 'log'):
            self.assertTrue(build())  # the stamp of setUp is another target's
            self.assertFalse(build())
            self.assertTrue(build(fresh=True))
            self.assertFalse(build())
            self.assertTrue(build(fresh=True, during=lambda: (self.root / 'a.c').write_text('during')))
            self.assertTrue(build())
            self.assertFalse(build())

            def fail():
                raise fw89.BuildError('no')
            with self.assertRaises(fw89.BuildError):
                build(fresh=True, during=fail)
            self.assertTrue(build())


class Targets(unittest.TestCase):
    def test_sets(self):
        everything = targets.chosen(['all'])
        self.assertEqual(len({t.output for t in everything}), len(everything))
        self.assertEqual({t.output for t in everything}, {t.output for t in targets.targets()})
        self.assertEqual([t.output[0] for t in targets.chosen(['firmware'])],
                         ['sgold2-240x320', 'sgold2-132x176', 'sgold'])
        self.assertEqual(sum(len(targets.chosen([s])) for s in targets.SETS), len(everything))
        with self.assertRaises(ValueError):
            targets.chosen(['nope'])

    def test_phones(self):
        self.assertEqual(fw89.BOARDS, targets.MAIN)
        for phone in targets.MAIN:
            self.assertEqual(fw89.image_for(phone), targets.SHARED[phone])
        one = targets.targets(['c65', 'cf75'])
        self.assertEqual({t.phone for t in one}, {'c65'})
        self.assertEqual({t.output[0] for t in one}, {targets.SGOLD_IMAGE})
        self.assertEqual({t.phone for t in targets.targets(['c65', 's66'])}, {'s66'})


if __name__ == '__main__':
    unittest.main()
