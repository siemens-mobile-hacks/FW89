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
    def test_run_inputs_survive_rejected_start(self):
        with patch.object(emu, 'RUN', Path(self.tmp.name)), patch.object(emu, 'stop') as stop:
            for name in ('.', '..', 'abc\n'):
                with self.assertRaises(emu.EmuError):
                    emu.rundir(name)
            flash = self.boards / 'flash.bin'
            flash.write_bytes(b'keep')
            alias = Path(self.tmp.name) / 'alias'
            alias.symlink_to(flash)
            for src in (alias, flash, self.boards / 'missing'):
                with self.assertRaises(emu.EmuError):
                    emu.start('board', 'siemens-el71', src)
            other = Path(self.tmp.name) / 'flash.bin'
            other.write_bytes(b'flash')
            for kind, arg in (('sdcard', str(flash)), ('mic', str(flash)), ('camera', f'video:{flash}')):
                with self.subTest(kind=kind), self.assertRaisesRegex(emu.EmuError, 'outside the run dir'):
                    emu.start('board', 'siemens-el71', other, **{kind: arg})
            stop.assert_not_called()
            self.assertEqual(flash.read_bytes(), b'keep')

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.boards = Path(self.tmp.name) / 'board'
        self.boards.mkdir()
        (self.boards / 'siemens-el71.toml').write_text('[peripheral.FLASH0]\nprops = { vid = 0x0020, pid = 0x8819 }\n')
        # As hwdb's S75: its dies in a file of an included file of a list.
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
        self.assertIn('[peripheral.FLASH0]\nprops = { vid = 0x0089, pid = 0x880D, pid2 = 0, pid3 = 0 }', text)
        self.assertIn('[peripheral.FLASH1]\ntype = "cfi-flash"\n' + emu.FLASH1_PINS + '\n'
                      'props = { vid = 0x0001, pid = 0x227E, pid2 = 0x2230, pid3 = 0x2200 }', text)

    def test_first_die_address_lines(self):
        src = self.boards / 'siemens-el71.toml'
        wide = '"A[0..24]" = "EBU_A[0..24]"'
        src.write_text(f'[peripheral.FLASH0]\npins = {{ {wide} }}\n')
        for chip in ('0001.227e', '0089.880d', '0089.8819', '0089.881c'):
            with self.subTest(chip=chip):
                text = self.board(f'siemens-el71+flash-{chip}-0001.227e')
                self.assertIn('extends = "boards/siemens-el71.toml"', text)
                board = Path(self.tmp.name) / 'run/boards' / src.name
                self.assertIn('"A[0..23]" = "EBU_A[0..23]"', board.read_text())
        for chip in ('0020.8819', '0089.887e'):
            with self.subTest(chip=chip):
                text = self.board(f'siemens-el71+flash-{chip}')
                self.assertIn('extends = "../board/siemens-el71.toml"', text)
        self.assertIn(wide, src.read_text())

    def test_named_variant(self):
        self.assertEqual(emu.flash_peripherals(self.boards / 'siemens-s75.toml'), ['FLASH0', 'FLASH1'])
        text = self.board('siemens-s75+spansion')
        self.assertIn('[peripheral.FLASH0]', text)
        self.assertIn('[peripheral.FLASH1]', text)

    def test_single(self):
        text = self.board('siemens-el71+flash-0089.887e')
        self.assertIn('props = { vid = 0x0089, pid = 0x887E, pid2 = 0, pid3 = 0 }', text)
        self.assertNotIn('FLASH1', text)
        with self.assertRaisesRegex(emu.EmuError, 'second flash'):
            self.board('siemens-s75+flash-0089.887e')
        with self.assertRaisesRegex(emu.EmuError, 'unknown variant'):
            self.board('siemens-el71+flash-89.887e')


class Battery(unittest.TestCase):
    """The battery voltage every start gives (BATTERY_MV): a board file extending the device's,
    found also through a mixin, the device a name, a path or a variant; nothing for a board without
    a battery or with battery 0."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.boards = Path(self.tmp.name) / 'board'
        (self.boards / 'include/mixins').mkdir(parents=True)
        (self.boards / 'siemens-s75.toml').write_text(
            '[board]\nextends = "include/x75.toml"\n\n[peripheral.FLASH0]\nx = 1\n')
        (self.boards / 'include/x75.toml').write_text(
            '[board]\nmixins = [\n\t"mixins/analog.toml",\n]\n')
        (self.boards / 'include/mixins/analog.toml').write_text(
            '[peripheral.BATTERY]\ntype = "battery"\nprops = { voltage = 3700 }\n')
        (self.boards / 'generic.toml').write_text('[peripheral.FLASH0]\nx = 1\n')
        patcher = patch.object(emu, 'emulator_boards', return_value=self.boards)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.out = Path(self.tmp.name) / 'run'

    def board(self, device, battery=emu.BATTERY_MV):
        got = emu.board_file(device, self.out, battery)
        return got, (self.out / 'board.toml').read_text() if got.endswith('board.toml') else None

    def test_name(self):
        got, text = self.board('siemens-s75')
        self.assertEqual(got, str(self.out / 'board.toml'))
        self.assertEqual(text, '[board]\nextends = "../board/siemens-s75.toml"\n\n'
                         f'[peripheral.BATTERY]\nprops = {{ voltage = {emu.BATTERY_MV} }}\n')

    def test_path_and_variant(self):
        _, text = self.board(str(self.boards / 'siemens-s75.toml'), 3900)
        self.assertIn('extends = "../board/siemens-s75.toml"', text)
        self.assertIn('[peripheral.BATTERY]\nprops = { voltage = 3900 }', text)
        _, text = self.board('siemens-s75+flash-0089.887e')
        self.assertIn(f'[peripheral.BATTERY]\nprops = {{ voltage = {emu.BATTERY_MV} }}', text)
        self.assertIn('props = { vid = 0x0089, pid = 0x887E, pid2 = 0, pid3 = 0 }', text)

    def test_none(self):
        self.assertEqual(self.board('siemens-s75', 0), ('siemens-s75', None))
        _, text = self.board('generic')
        self.assertNotIn('BATTERY', text)
        with self.assertRaisesRegex(emu.EmuError, 'no emulator board'):
            self.board('siemens-x1')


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
