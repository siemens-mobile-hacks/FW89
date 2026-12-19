# SPDX-License-Identifier: MIT
"""Check the kit build plan without a compiler or stock images."""
from pathlib import Path
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import kit  # noqa: E402


class HardwareKit(unittest.TestCase):
    def test_early_flash(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / 'vkp').mkdir()
            (root / 'vkp/build.py').touch()
            image = 'sgold2-240x320'
            folder = root / 'flasher' / image
            folder.mkdir(parents=True)
            old = folder / 'FW89_E71_EL71_From_0008.bin'
            old.touch()
            new = folder / 'FW89-1234567-dirty_E71_EL71_From_0008.bin'
            gen = root / 'build' / (image + '-debug') / 'gen'
            gen.mkdir(parents=True)
            (gen.parent / f'fw89-{image}.img').write_bytes(b'debug')
            (gen / 'fw89_embedded.h').write_text('resources_e71[] resources_el71[]')
            board = root / 'build/e71-debug/gen'
            board.mkdir(parents=True)
            (board / 'flashmap.json').write_text(
                '{"flash":{"base":0,"block":262144,"region":[{"kind":"fw","start":524288,"size":7864320},'
                '{"kind":"apps","start":8388608,"size":7864320},{"kind":"stock","start":16252928,"size":262144},'
                '{"kind":"crashlog","start":16515072,"size":262144},{"kind":"apps","start":16777216,"size":8388608}]}}')
            ready = threading.Event()

            def ram(*args):
                self.assertTrue(ready.wait(5), 'publication blocked on RAM')
                self.assertEqual(new.read_bytes(), b'debug')
                self.assertFalse(old.exists())
                self.assertIn(new.name, (folder / 'SHA256SUMS').read_text())
                return {}

            def run(cmd, *args):
                if '--apps-out' in cmd:
                    pattern = cmd[cmd.index('--apps-out') + 1]
                    for n, at in ((1, '0080'), (2, '0100')):
                        Path(pattern.format(n=n, **{'from': at})).write_bytes(b'apps%d' % n)
                return 0

            argv = ['kit.py', '--kit', temp, '--board', 'el71', '--quick', '--allow-dirty', '-j', '1']
            with patch.object(sys, 'argv', argv), patch.multiple(
                    kit, ROOT=root, commit=lambda: '1234567-dirty', base=lambda *a, **kw: root,
                    build_loader=lambda *a: None, build_ram=ram, build_emu=lambda *a: {},
                    run=run, say=lambda msg: ready.set() if str(new) in msg else None):
                self.assertEqual(kit.main(), 0)
            self.assertIn(new.name, (root / 'BUILD.txt').read_text())
            # The apps area (D111), one file per run: 0x800000 (where fw ends) and 0x1000000; the
            # stock region and the crash log between them are in neither.
            self.assertEqual((folder / 'FW89-1234567-dirty_E71_EL71_Apps1_From_0080.bin').read_bytes(), b'apps1')
            self.assertEqual((folder / 'FW89-1234567-dirty_E71_EL71_Apps2_From_0100.bin').read_bytes(), b'apps2')

    def plan(self, *args):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        (root / 'vkp').mkdir()
        (root / 'vkp/build.py').touch()
        with patch.object(sys, 'argv', ['kit.py', '--kit', str(root), '--quick', *args]), \
                patch.multiple(kit, ROOT=root, commit=lambda: 'test', say=lambda msg: None,
                               base=lambda *args, **kwargs: root, build_loader=lambda *args: None,
                               install_flash=lambda *args: None), \
                patch.object(kit, 'run', return_value=0) as run, \
                patch.object(kit, 'build_flash', return_value={}) as flash, \
                patch.object(kit, 'install') as install:
            self.assertEqual(kit.main(), 0)
        self.commands = [call.args[0][2:] for call in run.call_args_list]
        self.debug_flash = {c.args[0]: c.args[-1] is not None for c in flash.call_args_list}
        self.files = {p for call in install.call_args_list for p in call.args[1]}

    def test_default(self):
        self.plan()
        self.assertEqual(self.debug_flash, {'sgold2-240x320': True, 'sgold2-132x176': True,
                                            'sgold-132x176': False})
        self.assertEqual(len(self.commands), 10)  # two shared builds, four RAM (no E71), four emulator
        self.assertIn(['build', '--board', 'sgold-132x176', '--ram'], self.commands)
        self.assertFalse(any(p.startswith('sdcard/') for p in self.files))

    def test_ram_card(self):
        self.plan('--board', 's68', '--ram-only', '--sdcard')
        self.assertEqual(self.commands, [['build', '--board', 's68', '--ram', '--debug']])
        self.assertFalse(self.debug_flash)
        self.assertIn('sdcard/s68/fw89.img', self.files)

    def test_emu(self):
        self.plan('--board', 'e71', '--emu-only')
        self.assertEqual([cmd[0] for cmd in self.commands], ['build', 'flash'])
        self.assertFalse(self.debug_flash)
        self.assertEqual(self.files, {'emu/fw89-e71-emu.bin'})

    def test_release_flasher(self):
        self.plan('--board', 's75', '--flasher-only', '--release')
        self.assertEqual(self.debug_flash, {'sgold2-132x176': False})
        self.assertFalse(self.commands)
