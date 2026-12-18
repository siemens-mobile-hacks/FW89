# SPDX-License-Identifier: MIT
"""tools/emu/emu.py's +flash-VVVV.DDDD[-VVVV.DDDD] variant (doc/hw/flash-chips.md): the board file
it writes over fake emulator boards, the S29WS256N's three-word ID, and a phone with a second die
refused one ID; the named variants over a board whose dies come from a list of includes. Also an
instance name whose socket paths would not fit AF_UNIX is refused by name."""
import importlib.util
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('emu', ROOT / 'tools/emu/emu.py')
emu = importlib.util.module_from_spec(spec)
spec.loader.exec_module(emu)


class FlashVariant(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.boards = Path(self.tmp.name) / 'board'
        self.boards.mkdir()
        (self.boards / 'siemens-el71.toml').write_text('[peripheral.FLASH0]\nflash = { vid = 0x0020, pid = 0x8819 }\n')
        # As the bsp's S75: its dies in a file of an included file of a list.
        (self.boards / 'include').mkdir()
        (self.boards / 'siemens-s75.toml').write_text(
            '[board]\nextends = ["include/gpio.toml", "include/pins.toml"]\n')
        (self.boards / 'include/gpio.toml').write_text('[board]\nextends = "x75.toml"\n')
        (self.boards / 'include/pins.toml').write_text('')
        (self.boards / 'include/x75.toml').write_text(
            '[peripheral.FLASH0]\nx = 1\n\n[peripheral.FLASH1]\nx = 2\n')
        patcher = patch.object(emu, 'emulator_boards', return_value=self.boards)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.addCleanup(self.tmp.cleanup)

    def board(self, device):
        out = Path(self.tmp.name) / 'run'
        emu.board_file(device, out)
        return (out / 'board.toml').read_text()

    def test_pair(self):
        text = self.board('siemens-el71+flash-0089.880d-0001.227e')
        self.assertIn('[peripheral.FLASH0]\nflash = { vid = 0x0089, pid = 0x880D }', text)
        self.assertIn('[peripheral.FLASH1]\ntype = "cfi-flash"\nbus = "EBU"\nebu.cs = 2\n'
                      'flash = { vid = 0x0001, pid = [0x227E, 0x2230, 0x2200] }', text)

    def test_named_variant(self):
        self.assertEqual(emu.flash_peripherals(self.boards / 'siemens-s75.toml'), ['FLASH0', 'FLASH1'])
        text = self.board('siemens-s75+spansion')
        self.assertIn('[peripheral.FLASH0]', text)
        self.assertIn('[peripheral.FLASH1]', text)

    def test_single(self):
        text = self.board('siemens-el71+flash-0089.887e')
        self.assertIn('flash = { vid = 0x0089, pid = 0x887E }', text)
        self.assertNotIn('FLASH1', text)
        with self.assertRaisesRegex(emu.EmuError, 'second flash'):
            self.board('siemens-s75+flash-0089.887e')
        with self.assertRaisesRegex(emu.EmuError, 'unknown variant'):
            self.board('siemens-el71+flash-89.887e')


class RunDirectory(unittest.TestCase):
    def test_socket_path_length(self):
        with patch.object(emu, 'RUN', Path('/r')):
            self.assertEqual(emu.rundir('n' * 89), Path('/r') / ('n' * 89))
            with self.assertRaisesRegex(emu.EmuError, 'too long: .*serial-in.sock'):
                emu.rundir('n' * 90)
            with self.assertRaisesRegex(emu.EmuError, 'bad instance name'):
                emu.rundir('a/b')


if __name__ == '__main__':
    unittest.main()
