# SPDX-License-Identifier: MIT
"""Check the kit build plan without a compiler or stock images."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import kit  # noqa: E402


class HardwareKit(unittest.TestCase):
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
        self.assertEqual(len(self.commands), 11)  # two shared builds, five RAM, four emulator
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
