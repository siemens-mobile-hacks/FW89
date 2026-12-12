# SPDX-License-Identifier: MIT
"""A phone's view of its shared image (tools/fw89.py publish, D84) stays intact when the builds
that stay per phone run after it: they write their board data elsewhere. The bare-metal build
(os/bare/build.sh) runs for real in a scratch root whose sources are links to FW89's."""

import importlib.util
import json
import shutil
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
TMP = ROOT / 'build/host-tests/phone-view'
LINKED = ('boards', 'hal', 'os', 'platform', 'test', 'third_party', 'tools')


def load_fw89():
    spec = importlib.util.spec_from_file_location('fw89', ROOT / 'tools/fw89.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class PhoneView(unittest.TestCase):
    def setUp(self):
        if TMP.exists():
            shutil.rmtree(TMP)
        (TMP / 'build').mkdir(parents=True)
        for name in LINKED:
            (TMP / name).symlink_to(ROOT / name)
        self.fw89 = load_fw89()
        self.fw89.ROOT = TMP
        self.fw89.CONFIG, self.fw89.RAM = 'fw89', False
        self.image = self.fw89.image_for('s75')
        self.assertIn(self.image, self.fw89.SHARED_IMAGES)

    def tearDown(self):
        shutil.rmtree(TMP, ignore_errors=True)

    def publish(self):
        """A fake build of the shared image, then each phone's view of it."""
        src = self.fw89.out_dir(self.image, False)
        src.mkdir(parents=True)
        self.fw89.boardgen(self.image, src)
        for suffix in ('img', 'elf'):
            (src / f'fw89-{self.image}.{suffix}').write_bytes(b'fw89 ' + suffix.encode())
        for board in self.fw89.SHARED_IMAGES[self.image]:
            self.fw89.publish(self.image, board, False)

    def view(self, board):
        gen = self.fw89.out_dir(board, False) / 'gen'
        return {p.name: p.read_bytes() for p in sorted(gen.iterdir())}

    def test_view_names_the_image(self):
        self.publish()
        for board in self.fw89.SHARED_IMAGES[self.image]:
            gen = self.fw89.out_dir(board, False) / 'gen'
            self.assertEqual(sorted(p.name for p in gen.iterdir()), sorted(self.fw89.VIEW_GEN))
            src = self.fw89.out_dir(self.image, False) / 'gen' / f'flashmap-{board}.json'
            self.assertEqual((gen / 'flashmap.json').read_bytes(), src.read_bytes())
            self.assertIn('image', json.loads(src.read_text()))

    def test_per_phone_builds_have_their_own_out_dir(self):
        view = self.fw89.out_dir('s75', False)
        for config, ram in (('nsh', False), ('fw89', True)):
            self.fw89.CONFIG, self.fw89.RAM = config, ram
            for debug in (False, True) if config == 'fw89' else (False,):
                self.assertNotEqual(self.fw89.out_dir('s75', debug), view, (config, ram, debug))

    @unittest.skipUnless(shutil.which('arm-none-eabi-gcc'), 'no arm-none-eabi-gcc')
    def test_bare_build_after_publish(self):
        self.publish()
        before = self.view('s75')
        subprocess.run([TMP / 'os/bare/build.sh', 's75'], check=True, capture_output=True)
        self.assertTrue((TMP / 'build/s75/fw89-bare.img').exists())
        self.assertEqual(self.view('s75'), before)
        self.assertTrue((TMP / 'build/s75/gen-bare/flashmap.json').exists())

    def test_republish_drops_stale_files(self):
        self.publish()
        stale = self.fw89.out_dir('s75', False) / 'gen/ui_tokens.h'
        stale.write_text('left by an older layout\n')
        self.fw89.publish(self.image, 's75', False)
        self.assertFalse(stale.exists())

    def test_data_geometry_before_a_build_writes_the_view_form(self):
        block, count = self.fw89.data_geometry('s75', False)
        self.assertGreater(block * count, 0)
        flashmap = json.loads((TMP / 'build/s75/gen/flashmap.json').read_text())
        self.assertIn('image', flashmap)


if __name__ == '__main__':
    unittest.main()
