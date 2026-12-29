# SPDX-License-Identifier: MIT
"""Exercise the Docker launcher without a daemon or firmware."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]


class DockerKit(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.cwd = Path(temp.name)
        docker = self.cwd / 'docker'
        docker.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
        docker.chmod(0o755)

    def launch(self, *args, **env):
        return subprocess.run(
            [sys.executable, ROOT / 'tools/docker-kit.py', '--kit', 'kit', *args],
            cwd=self.cwd, env=dict(env, PATH=f'{self.cwd}:{os.environ["PATH"]}'),
            text=True, capture_output=True)

    def test_paths(self):
        (self.cwd / 'kit').mkdir()
        (self.cwd / 'kit/kit.env').write_text(
            'FW89_FULLFLASH_E71=missing\nFW89_EMU_FULLFLASH_EL71="emu file"\n')
        for name in ('one file', 'two', 'emu file'):
            (self.cwd / name).touch()
        result = self.launch('--board', 'el71', '--fullflash', 'el71=one file',
                             FW89_FULLFLASH_EL71='missing', FW89_FULLFLASH_E71='two')
        self.assertEqual(result.returncode, 0, result.stderr)
        args = result.stdout.splitlines()
        for key, name in [('FULLFLASH_EL71', 'one file'), ('FULLFLASH_E71', 'two'),
                          ('EMU_FULLFLASH_EL71', 'emu file')]:
            dest = f'/dumps/FW89_{key}.bin'
            self.assertIn(f'{self.cwd.resolve() / name}:{dest}:ro', args)
            self.assertIn(f'FW89_{key}={dest}', args)
        self.assertEqual(args[-4:], ['--kit', '/kit', '--board', 'el71'])

    def test_bad_path_stops_before_docker(self):
        result = self.launch('--fullflash', 'EL71=missing')
        self.assertEqual(result.returncode, 2)
        self.assertIn('FW89_FULLFLASH_EL71: no such file', result.stderr)
        self.assertEqual(result.stdout, '')

    def test_no_dump(self):
        (self.cwd / 'kit').mkdir()
        (self.cwd / 'kit/kit.env').write_text('FW89_FULLFLASH_EL71=missing\n')
        for args in ((), ('--board', 's66'), ('--flasher-only', '--board', 'el71')):
            result = self.launch(*args, FW89_AUDIO_S68='missing')
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertNotIn('/dumps/', result.stdout)
            self.assertEqual(result.stdout.splitlines().count('--flasher-only'), 1)
            self.assertIn('FW89_DOCKER_KIT=1', result.stdout)

    def test_single_dump(self):
        (self.cwd / 'kit').mkdir()
        (self.cwd / 'kit/kit.env').write_text('FW89_FULLFLASH_E71=missing\n')
        for board in ('el71', 'e71', 's75', 's68', 'c81', 's66'):
            with self.subTest(board=board):
                path = self.cwd / 'my phone.bin'
                with path.open('wb') as stream:
                    stream.seek(0x210 if board == 's66' else 0x8fc70)
                    stream.write(board.upper().encode())
                    stream.truncate((32 if board == 's66' else 64) << 20)
                result = self.launch('--fullflash', path.name, FW89_AUDIO_EL71='missing')
                self.assertEqual(result.returncode, 0, result.stderr)
                args = result.stdout.splitlines()
                self.assertEqual(args[-3:], ['--flasher-only', '--board', board])
                self.assertEqual(sum(':/dumps/' in a for a in args), 1)
                self.assertIn(f'{path}:/dumps/FW89_FULLFLASH_{board.upper()}.bin:ro', args)

    def test_explicit_board_and_mode(self):
        (self.cwd / 'file').touch()
        result = self.launch('--board', 'S75', '--emu-only', '--fullflash', 'file')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn('--flasher-only', result.stdout)
        self.assertIn('FW89_FULLFLASH_S75=', result.stdout)

    def test_same_file_mounted_once(self):
        (self.cwd / 'file').touch()
        result = self.launch('--board', 's75', '--quick', FW89_FULLFLASH_S75='file',
                             FW89_EMU_FULLFLASH_S75='./file', FW89_AUDIO_S75='file')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.count(':/dumps/'), 1)
        self.assertEqual(result.stdout.count('=/dumps/'), 3)

    def test_unknown_dump(self):
        (self.cwd / 'file').touch()
        result = self.launch('--fullflash', 'file')
        self.assertEqual(result.returncode, 2)
        self.assertIn('stock fullflash', result.stderr)
        self.assertFalse(result.stdout)
