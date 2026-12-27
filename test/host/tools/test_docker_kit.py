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
