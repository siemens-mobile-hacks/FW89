# SPDX-License-Identifier: MIT
"""tools/mklfs: images of both boards' data regions hold exactly the files they were made from,
and its littlefs parameters are the ones NuttX mounts /data with."""

import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
MKLFS = os.environ.get('MKLFS', str(ROOT / 'build/tools/mklfs'))
# Data block size and count per board (architecture.md section 4; boardgen's flashmap.json).
GEOMETRY = {'el71': (256 << 10, 157), 's75': (128 << 10, 317)}


def fnv1a(data):
    h = 2166136261
    for c in data:
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h


def mklfs(*args, check=True):
    return subprocess.run([MKLFS, *map(str, args)], capture_output=True, text=True, check=check)


def tree_listing(src):
    lines = []

    def walk(d, rel):
        for name in sorted(os.listdir(d)):
            p, r = d / name, f'{rel}/{name}'
            if p.is_dir():
                lines.append(f'{r}/')
                walk(p, r)
            else:
                data = p.read_bytes()
                lines.append(f'{r} {len(data)} {fnv1a(data):08x}')
    walk(src, '')
    return lines


class TestMklfs(unittest.TestCase):
    def setUp(self):
        scratch = ROOT / 'build/host-tests'
        scratch.mkdir(parents=True, exist_ok=True)
        self.tmp = tempfile.TemporaryDirectory(prefix='mklfs-', dir=scratch)
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def make_tree(self):
        src = self.dir / 'src'
        (src / 'settings' / 'empty').mkdir(parents=True)
        (src / 'media').mkdir()
        rnd = bytes((i * 131 + (i >> 8) * 7) & 0xFF for i in range(1 << 20))
        (src / 'hello.txt').write_bytes(b'hello\n')
        (src / 'empty.bin').write_bytes(b'')
        for i in range(40):
            (src / 'settings' / f's{i:03d}').write_bytes(rnd[i:i + 64 + i])
        (src / 'media' / 'big.bin').write_bytes(rnd)
        (src / ('n' * 32)).write_bytes(b'name of 32 bytes')
        return src

    def test_round_trip(self):
        src = self.make_tree()
        want = tree_listing(src)
        for board, (block, count) in GEOMETRY.items():
            with self.subTest(board=board):
                img = self.dir / f'{board}.lfs'
                mklfs('--block-size', block, '--block-count', count, '--out', img, '--dir', src)
                size = img.stat().st_size
                self.assertEqual(size % block, 0)
                self.assertLessEqual(size, block * count)
                got = mklfs('--block-size', block, '--block-count', count, '--ls', img)
                self.assertEqual(sorted(got.stdout.splitlines()), sorted(want))

    def test_repeatable(self):
        src = self.make_tree()
        block, count = GEOMETRY['s75']
        a, b = self.dir / 'a.lfs', self.dir / 'b.lfs'
        for img in (a, b):
            mklfs('--block-size', block, '--block-count', count, '--out', img, '--dir', src)
        self.assertEqual(a.read_bytes(), b.read_bytes())

    def test_empty(self):
        block, count = GEOMETRY['el71']
        img = self.dir / 'empty.lfs'
        mklfs('--block-size', block, '--block-count', count, '--out', img)
        got = mklfs('--block-size', block, '--block-count', count, '--ls', img)
        self.assertEqual(got.stdout, '')

    def test_refused(self):
        block, count = GEOMETRY['el71']
        src = self.dir / 'long'
        src.mkdir()
        (src / ('n' * 33)).write_bytes(b'x')
        r = mklfs('--block-size', block, '--block-count', count, '--out', self.dir / 'x.lfs',
                  '--dir', src, check=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('name longer than 32', r.stderr)

        big = self.dir / 'big'
        big.mkdir()
        (big / 'f').write_bytes(b'\x5a' * (3 * block))
        r = mklfs('--block-size', block, '--block-count', 2, '--out', self.dir / 'y.lfs',
                  '--dir', big, check=False)
        self.assertNotEqual(r.returncode, 0)

        img = self.dir / 'z.lfs'
        mklfs('--block-size', block, '--block-count', count, '--out', img)
        r = mklfs('--block-size', block * 2, '--block-count', count // 2, '--ls', img,
                  check=False)
        self.assertNotEqual(r.returncode, 0)

    def test_matches_nuttx(self):
        cfg = dict(re.findall(r'(\w+) (\d+)', mklfs('--config').stdout))
        defconfig = (ROOT / 'os/nuttx/boards/pmb887x/configs/common/data.defconfig').read_text()
        opt = dict(re.findall(r'^CONFIG_FS_LITTLEFS_(\w+)=(\S+)$', defconfig, re.M))
        driver = (ROOT / 'os/nuttx/boards/pmb887x/src/fw89_data.c').read_text()
        unit = int(re.search(r'#define DATA_PROG (\d+)u', driver).group(1))
        self.assertEqual(int(cfg['read_size']), unit * int(opt['READ_SIZE_FACTOR']))
        self.assertEqual(int(cfg['prog_size']), unit * int(opt['PROGRAM_SIZE_FACTOR']))
        self.assertEqual(int(cfg['cache_size']), unit * int(opt['CACHE_SIZE_FACTOR']))
        self.assertEqual(int(cfg['lookahead_size']), int(opt['LOOKAHEAD_SIZE']))
        # Set through FW89's NuttX patch (os/nuttx/patches/0001-littlefs-metadata-max.patch).
        self.assertEqual(int(cfg['metadata_max']), int(opt['METADATA_MAX']))
        patch = (ROOT / 'os/nuttx/patches/0001-littlefs-metadata-max.patch').read_text()
        self.assertIn('+  fs->cfg.metadata_max   = CONFIG_FS_LITTLEFS_METADATA_MAX;', patch)
        # data.defconfig's value, else NuttX's default: fs/littlefs/Kconfig, where NAME_MAX's
        # default is the libc option of that name. data.defconfig pins NAME_MAX because
        # card.defconfig raises the libc option for the card.
        nuttx = ROOT / 'third_party/nuttx'
        kconfig = (nuttx / 'fs/littlefs/Kconfig').read_text()
        kconfig += (nuttx / 'libs/libc/unistd/Kconfig').read_text()

        def default(option):
            m = re.search(rf'^config {option}\n(?:\t.*\n)*?\tdefault (\w+)', kconfig, re.M)
            self.assertIsNotNone(m, option)
            return int(m.group(1)) if m.group(1).isdigit() else default(m.group(1))

        for name, key in (('BLOCK_CYCLE', 'block_cycles'), ('NAME_MAX', 'name_max'),
                          ('FILE_MAX', 'file_max'), ('ATTR_MAX', 'attr_max')):
            want = int(opt[name]) if name in opt else default(f'FS_LITTLEFS_{name}')
            self.assertEqual(int(cfg[key]), want, name)

if __name__ == '__main__':
    unittest.main()
