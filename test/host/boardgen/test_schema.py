# SPDX-License-Identifier: MIT
"""boardgen refuses broken overlays and bsp data with a clear message, and its bsp reader handles
the bsp's TOML 1.1 inline tables and extends chains."""

import io
import re
import shutil
import sys
import tempfile
import tomllib
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools' / 'boardgen'))

import boardgen  # noqa: E402
import bsp  # noqa: E402
import overlay  # noqa: E402
from bsp import BoardError  # noqa: E402

TMP = ROOT / 'build' / 'host-tests' / 'boardgen'


class Base(unittest.TestCase):
    def setUp(self):
        TMP.mkdir(parents=True, exist_ok=True)
        self.dir = Path(tempfile.mkdtemp(prefix='schema-', dir=TMP))

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def overlay(self, board='el71', *edits):
        """boards/BOARD.toml with each (old, new) replaced once, as board "test"."""
        text = (ROOT / 'boards' / f'{board}.toml').read_text()
        for old, new in edits:
            self.assertEqual(len(re.findall(old, text, re.M)), 1, f'edit {old!r} matches once')
            text = re.sub(old, new, text, flags=re.M)
        (self.dir / 'test.toml').write_text(text)
        return self.dir

    def refused(self, message, board='el71', *edits):
        boards = self.overlay(board, *edits)
        with self.assertRaises(BoardError) as caught:
            overlay.load('test', boards, boardgen.DEFAULT_HWDB)
        self.assertIn(message, str(caught.exception))
        self.assertIn('test.toml', str(caught.exception))


class S66Shell(Base):
    def test_diagnostic(self):
        boardgen.r65_files(self.dir, shell=False)
        header = (self.dir / 'board.h').read_text()
        self.assertIn('FW89_BOARD_CPU_PMB8875', header)
        self.assertRegex(header, r'FW89_BOARD_RAM_SIZE +0x00800000u')
        self.assertRegex(header, r'FW89_FLASH_SIZE +0x02000000u')
        self.assertNotIn('FW89_FLASH_DATA_MIN_START', header)
        self.assertFalse((self.dir / 'flashmap.json').exists())
        self.assertIn('CONFIG_RAM_SIZE=8388608', (self.dir / 'defconfig.fragment').read_text())

    def test_r65_shell(self):
        boardgen.r65_files(self.dir, shell=True)
        header = (self.dir / 'board.h').read_text()
        table = (self.dir / 'board.c').read_text()
        self.assertRegex(header, r'FW89_IMAGE_BOARDS +16')
        self.assertIn('FW89_PANEL_LR38826', header)
        self.assertEqual(table.count('.panel = FW89_PANEL_LR38826'), 7)
        self.assertEqual(table.count('.panel = FW89_PANEL_SSD1286'), 3)
        self.assertEqual(table.count('.panel = FW89_PANEL_PCF8882'), 1)
        self.assertEqual(table.count('.panel = FW89_PANEL_LH15KAH2'), 3)
        self.assertEqual(table.count('.panel = FW89_PANEL_L2F50250'), 1)
        self.assertEqual(table.count('.panel = FW89_PANEL_S6B33B2'), 1)
        self.assertEqual(table.count('.eefull = 0xa0220000'), 10)
        self.assertEqual(table.count('.eefull = 0xa1fc0000'), 6)
        self.assertEqual(table.count('[FW89_ROLE_VOLUME_UP] = FW89_KEY_'), 8)
        # The CX75, M75 and CF75: the volume keys with their stock's codes (R65_SIDE_KEYS).
        self.assertEqual(table.count('[FW89_ROLE_VOLUME_UP] = FW89_KEY_CAMERA'), 3)
        self.assertEqual(table.count('[FW89_ROLE_VOLUME_DOWN] = FW89_KEY_PLAY_PAUSE'), 3)
        self.assertEqual(table.count('[FW89_ROLE_CENTER]'), 16)
        for name in ('s66', 's65', 'cx65', 'cx70', 'm65', 'c75', 'me75', 'cx75', 'm75', 'sk65', 'c65',
                     'c72', 'cf75', 'sl65', 'sp65', 'c6v'):
            self.assertIn(f'.name = "{name}"', table)
        self.assertNotIn('FW89_FLASH_DATA_MIN_START', header)
        self.assertFalse((self.dir / 'flashmap.json').exists())

    def test_full_card_boards(self):
        boardgen.r65_files(self.dir, shell=True, full=True)
        header = (self.dir / 'board.h').read_text()
        table = (self.dir / 'board.c').read_text()
        self.assertRegex(header, r'FW89_IMAGE_BOARDS +16')
        for name in ('s66', 's65', 'sp65', 'cx75', 'm75'):
            self.assertIn(f'.card_bridge = &{name}_card_bridge', table)
        self.assertEqual(table.count('.phone = FW89_PHONE_'), 16)
        self.assertRegex(header, r'FW89_SGOLD_MAPS +5')
        self.assertIn('{"FFS", 2, 2048, {{0xa1600000u, 0xa1d00000u}, {0xa2020000u, 0xa4000000u}}}', table)
        self.assertEqual(table.count('.has_card = true'), 5)
        self.assertEqual(table.count('.card_mmc_only = true'), 5)
        self.assertIn('CONFIG_FW89_HAVE_CARD=y', (self.dir / 'defconfig.fragment').read_text())
        boardgen.r65_files(self.dir, shell=True)
        self.assertNotIn('.has_card = true', (self.dir / 'board.c').read_text())

    def test_sliders(self):
        # doc/hw/sl65-slider.md facts 2-8. The SK65's switches are its turning keyboard's.
        boardgen.r65_files(self.dir, shell=True)
        table = (self.dir / 'board.c').read_text()
        self.assertIn('sl65_slider[] = {18, 6};', table)
        self.assertEqual(table.count('.slider = true'), 1)
        self.assertRegex(table, r'sl65_slider, \.slider_gpios = 2, \.slider = true,')
        self.assertEqual(table.count('.slider_debounce_ms'), table.count('sk65_slider, .slider_gpios'))

    def test_sk65_layouts(self):
        board = boardgen.r65_board('sk65')
        for layout in (board, board.ru):
            self.assertEqual(len(layout.keys), 59)
            self.assertEqual(len({(row, col) for _, row, col in layout.keys}), 59)
        self.assertIn(('QWERTY_SHIFT_RIGHT', 0, 4), board.keys)
        self.assertIn(('QWERTY_DOT', 0, 4), board.ru.keys)
        self.assertIn(('QWERTY_MINUS', 5, 4), board.ru.keys)
        ru, _ = bsp.load_board(boardgen.DEFAULT_HWDB, 'siemens-sk65ru')
        matrix = ru['peripheral']['KEYPAD_MATRIX']['keys']
        matrix['NAV_CENTER'] = matrix['NAV_LEFT']
        with self.assertRaisesRegex(bsp.BoardError, 'matrix'):
            boardgen.sk65_keys(ru['peripheral'], True)

    def test_sgold_memory(self):
        boardgen.r65_files(self.dir, shell=True)
        header = (self.dir / 'board.h').read_text()
        table = (self.dir / 'board.c').read_text()
        self.assertRegex(header, r'FW89_BOARD_RAM_SIZE +0x00800000u')
        self.assertEqual(table.count('.ram_size = 8388608u'), 13)
        self.assertEqual(table.count('.ram_size = 16777216u'), 3)
        self.assertIn('{.cs = {{.size_log2 = 25, .any_id = 1}, {.size_log2 = 25, .any_id = 1}}}', table)
        self.assertNotIn('.device = 0x', table)

    def test_r65_mobile_type(self):
        with patch.dict(boardgen.R65, {'s65': (323, 0x46)}):
            with self.assertRaisesRegex(bsp.BoardError, 'mobile type'):
                boardgen.r65_files(self.dir, shell=True)
        boardgen.r65_files(self.dir, shell=True)
        table = (self.dir / 'board.c').read_text()
        self.assertIn('fw89_sgold_types[] = {0x6, 0x6, 0x0, 0xff, 0x4, 0x9, 0xd, 0x1, 0x2, 0xf, 0x7, '
                      '0xe, 0xa, 0xb, 0x3, 0x7}', table)

    def test_wrong_profile(self):
        board, files = bsp.load_board(boardgen.DEFAULT_HWDB, 'siemens-s66')
        with patch.object(boardgen, 'load_board', return_value=(board, files)):
            board['peripheral']['SDRAM']['props']['size'] = 16 << 20
            with self.assertRaisesRegex(BoardError, 'geometry'):
                boardgen.r65_files(self.dir, shell=False)
            board['peripheral']['SDRAM']['props']['size'] = 8 << 20
            board['gpio']['aliases'].clear()
            with self.assertRaisesRegex(BoardError, 'pins'):
                boardgen.r65_files(self.dir, shell=False)
        self.assertFalse((self.dir / 'board.h').exists())


class Overlay(Base):
    def test_unchanged_copies_load(self):
        for board in ('el71', 's75', 's68'):
            self.overlay(board)
            self.assertEqual(overlay.load('test', self.dir, boardgen.DEFAULT_HWDB).bsp_name,
                             f'siemens-{board}')

    def test_stock_ffs(self):
        """The volumes a RAM boot writes (D38 amended 2026-12-11): only whole erase blocks of the
        data region, no two the same or overlapping."""
        v = overlay.load('test', self.overlay('el71'), boardgen.DEFAULT_HWDB).stock_ffs
        self.assertEqual([(x['name'], x['start'], x['size']) for x in v],
                         [('FFS_2', 0xA2040000, 32 << 18), ('FFS_0', 0xA2840000, 71 << 18),
                          ('FFS_1', 0xA3A00000, 20 << 18)])
        cases = [
            ("isn't on an erase block", (r'^start = 0xA3A00000$', 'start = 0xA3A10000')),
            ("isn't inside the data region", (r'^start = 0xA3A00000$', 'start = 0xA1000000')),
            ("isn't inside the data region", (r'^blocks = 20$', 'blocks = 40')),
            ('overlap', (r'^start = 0xA3A00000$', 'start = 0xA2840000')),
            ('the same mount', (r'^mount = "/cache"$', 'mount = "/data"')),
            ('not a power of two', (r'^chunk = 4096$', 'chunk = 3000')),
            ('must be one of', (r'^layout = "elka"\nstart = 0xA3A00000$',
                                'layout = "nor"\nstart = 0xA3A00000')),
        ]
        for message, edit in cases:
            with self.subTest(message=message, edit=edit[1]):
                self.refused(message, 'el71', edit)

    def test_flash_map(self):
        cases = [
            ('gap in the flash map at A1800000-A183FFFF', 'el71',
             (r'^start = 0xA1800000\nsize = 0x2740000', 'start = 0xA1840000\nsize = 0x2700000')),
            ('overlaps the one before it', 'el71',
             (r'^start = 0xA1000000\nsize = 0x800000', 'start = 0xA0FC0000\nsize = 0x840000')),
            ('region "apps" isn\'t aligned to the 0x40000 erase block', 'el71',
             (r'^start = 0xA1000000\nsize = 0x800000', 'start = 0xA1020000\nsize = 0x7E0000')),
            ('region "apps_low" isn\'t aligned to the 0x20000 erase block', 's75',
             (r'^start = 0xA0800000\nsize = 0x800000', 'start = 0xA0800000\nsize = 0x7F0000'),
             (r'^start = 0xA1000000\nsize = 0x800000', 'start = 0xA0FF0000\nsize = 0x810000')),
            ('the flash map ends at A3FC0000', 'el71',
             (r'^\[\[flash.region\]\]\nname = "EXIT"\nkind = "spare"\nstart = 0xA3FC0000\n'
              r'size = 0x40000\n', '')),
            ('kept region EEFULL is missing', 'el71', (r'^name = "EEFULL"\nkind = "kept"',
                                                       'name = "EEFULL"\nkind = "spare"')),
            ('"TEGIC" can\'t be kept', 'el71', (r'^name = "EXIT"\nkind = "spare"',
                                                 'name = "TEGIC"\nkind = "kept"')),
            ('region "data" is listed twice', 'el71', (r'^name = "EXIT"', 'name = "data"')),
            ('"exit.layout" = "ahalf" must be one of contiguous, a-half', 'el71',
             (r'^layout = "a-half"', 'layout = "ahalf"')),
            ('[exit] needs a "spare" region named "EXIT"', 's75',
             (r'^name = "EXIT"', 'name = "spare"')),
            ('exactly one "data" region, not 0', 'el71', (r'^kind = "data"', 'kind = "spare"')),
            # Flash map 5 has no stock or crashlog region: the kinds are gone.
            ('unknown kind "stock"', 'el71', (r'^kind = "data"', 'kind = "stock"')),
            ('unknown kind "crashlog"', 's75', (r'^kind = "data"', 'kind = "crashlog"')),
            ('at least one "apps" region', 'el71',
             (r'^name = "apps_low"\nkind = "apps"', 'name = "apps_low"\nkind = "spare"'),
             (r'^name = "apps"\nkind = "apps"', 'name = "apps"\nkind = "spare"')),
            ('image_into_apps needs an apps region right after the fw region', 'el71',
             (r'^name = "apps_low"\nkind = "apps"', 'name = "apps_low"\nkind = "spare"')),
            ('"flash.image_into_apps" must be true or false', 'el71',
             (r'^image_into_apps = true', 'image_into_apps = 1')),
            ('the apps region at A1000000 is out of BL reach of the fw region', 'el71',
             (r'^start = 0xA1000000\nsize = 0x800000', 'start = 0xA1000000\nsize = 0x1800000'),
             (r'^start = 0xA1800000\nsize = 0x2740000', 'start = 0xA2800000\nsize = 0x1740000')),
            ('unknown kind "ffs"', 'el71', (r'^kind = "data"', 'kind = "ffs"')),
            ('apps_min and apps_max must be erase block addresses', 'el71',
             (r'^apps_max = 0xA2000000', 'apps_max = 0xA2020000')),
            ('must lie around the start of the data region', 'el71',
             (r'^apps_max = 0xA2000000', 'apps_max = 0xA1000000')),
            ('must lie around the start of the data region', 's75',
             (r'^apps_min = 0xA1000000', 'apps_min = 0xA0800000')),
            ('"flash.apps_min" must be an integer', 's75', (r'^apps_min = 0xA1000000\n', '')),
            ('the fw region must start at A0080000', 'el71',
             (r'^start = 0xA0040000\nsize = 0x40000', 'start = 0xA0040000\nsize = 0x80000'),
             (r'^start = 0xA0080000\nsize = 0x780000', 'start = 0xA00C0000\nsize = 0x740000')),
            ('[flash] block 0x20000 isn\'t a multiple of the flash chips\' erase block (0x40000)', 'el71',
             (r'^block = 0x40000', 'block = 0x20000')),
            ('[flash] size 0x2000000 isn\'t the size of the bsp\'s flash chips (0x4000000)', 'el71',
             (r'^size = 0x4000000', 'size = 0x2000000')),
            ('"flash.region #3 start" must be an integer', 'el71',
             (r'^start = 0xA0080000', 'start = "A0080000"')),
        ]
        for message, board, *edits in cases:
            with self.subTest(message):
                self.refused(message, board, *edits)

    def test_roles(self):
        self.refused('key role "keys.volume_up" is missing', 'el71', (r'^volume_up = .*\n', ''))
        self.refused("key_names.music = 'gramophone' is unknown", 'el71',
                     (r'^music = "voice_memo"', 'music = "gramophone"'))
        self.refused('key_names.music: the board has no such key role', 's68',
                     (r'^\[key_names\]\n', '[key_names]\nmusic = "music"\n'))
        self.refused('keys.app_switcher = "OPERATOR": the board has no such key', 'el71',
                     (r'^app_switcher = "BROWSER"', 'app_switcher = "OPERATOR"'))
        self.refused('keys.app_switcher = "PTT": the board has no such key', 's75',
                     (r'^app_switcher = "BROWSER"', 'app_switcher = "PTT"'))
        self.refused('keys.music and keys.app_switcher are both "BROWSER"', 'el71',
                     (r'^music = "PLAY_PAUSE"', 'music = "BROWSER"'))
        self.refused('unknown key "keys.power"', 'el71', (r'^\[keys\]', '[keys]\npower = "END_CALL"'))
        self.refused('"keys.camera" must be a string', 'el71', (r'^camera = .*', 'camera = 1'))
        # Optional roles may be left out.
        self.overlay('el71', (r'^camera = .*\n', ''), (r'^send = .*\n', ''))
        board = overlay.load('test', self.dir, boardgen.DEFAULT_HWDB)
        self.assertIsNone(board.roles['camera'])

    def test_bsp_cross_checks(self):
        self.refused('panel.driver "ssd1286" isn\'t the bsp board\'s LCD0 type "jbt6k71"', 'el71',
                     (r'^driver = "jbt6k71"', 'driver = "ssd1286"'))
        self.refused('panel.driver "st7735" is unknown', 'el71',
                     (r'^driver = "jbt6k71"', 'driver = "st7735"'))
        self.refused('panel.driver "ssd1286" isn\'t the bsp board\'s LCD0 type "pcf8882"', 's75',
                     (r'^other_drivers = .*\n', ''))
        self.refused('"panel.other_drivers" must be a list of drivers', 's75',
                     (r'^other_drivers = .*', 'other_drivers = ["st7735"]'))
        self.refused('panel.rotation = 90 but the bsp\'s LCD0 has 180', 'el71',
                     (r'^backlight = "pmic"', 'backlight = "pmic"\nrotation = 90'))
        self.refused('"panel.width" must be an integer', 's75', (r'^width = 132.*\n', ''))
        self.refused('panel.backlight "pwm" is unknown', 'el71',
                     (r'^backlight = "pmic"', 'backlight = "pwm"'))
        self.refused('dsp.mask 0x0800 isn\'t the bsp board\'s DSP ROM version 0x0801', 'el71',
                     (r'^mask = 0x0801', 'mask = 0x0800'))
        self.refused('adc.battery: M_2 is a resistor, not a resistor_divider', 'el71',
                     (r'^battery = "M_1"', 'battery = "M_2"'))
        self.refused('adc.battery: the bsp board has no analog channel M_5', 'el71',
                     (r'^battery = "M_1"', 'battery = "M_5"'))
        self.refused('"SLIDE" is neither a pmb8876 pin nor one of the bsp board\'s GPIO names',
                     'el71', (r'^gpio = \[.*\]', 'gpio = ["SLIDE"]'))
        self.refused('bsp = "siemens-el72": no bsp board "siemens-el72"', 'el71',
                     (r'^bsp = "siemens-el71"', 'bsp = "siemens-el72"'))

    def test_other_overlay_errors(self):
        self.refused('"bsp" must be a string', 'el71', (r'^bsp = .*\n', ''))
        self.refused('unknown key "panle"', 'el71', (r'^\[panel\]', '[panle]'))
        self.refused('[adc] is missing', 'el71', (r'^\[adc\]\nbattery = .*\n', ''))
        self.refused('"dsp.personality" must be a string', 'el71', (r'^personality = .*\n', ''))
        self.refused('"dsp.personality" = "EL71 0801" is not a valid name', 'el71',
                     (r'^personality = "el71-0801"', 'personality = "EL71 0801"'))
        self.refused('accepted hashes are listed but "dsp.stream" (its address) is missing', 'el71',
                     (r'^stream = 0xA0C83C18.*\n', ''))
        self.refused('lower-case SHA-256', 'el71', (r'"e8c1e3dd', '"E8C1E3DD'))
        self.refused('"hardware_id" = 0x10000 is out of range', 'el71',
                     (r'^hardware_id = \d+', 'hardware_id = 0x10000'))
        self.refused('test.toml: ', 'el71', (r'^\[panel\]', '[panel'))
        self.refused('[card] is missing', 'el71', (r'^\[card\]\n(.*\n)*', ''))
        self.refused('"card.detect" = "up" must be one of high, low', 'el71',
                     (r'^detect = "high"', 'detect = "up"'))
        self.refused('"card.detect_needs_power" must be true or false', 'el71',
                     (r'^detect_needs_power = true', 'detect_needs_power = 1'))
        self.refused('unknown key "card.polarity"', 's75', (r'^detect = "low"', 'polarity = 1'))
        self.refused('[card] is set but bsp board siemens-s68 has no SD_SLOT', 's68',
                     (r'^\[detect\]', '[card]\ndetect = "low"\ndetect_needs_power = false\n\n[detect]'))
        self.overlay('s68')
        self.assertFalse(overlay.load('test', self.dir, boardgen.DEFAULT_HWDB).has_card)
        # [[pmic.stock]] (D84): each type once, one entry for an unknown identification.
        self.refused('"pmic.stock[1].types": a type is listed twice', 'el71',
                     (r'^types = \[2, 3\]', 'types = [1, 2]'))
        self.refused('needs an entry with unknown = true', 's75', (r'^unknown = true', 'types = [5]'))
        self.refused('"pmic.stock[0].types" must list stock PMIC types 0-5', 's68',
                     (r'^types = \[0, 1, 2, 3, 4\]', 'types = [0, 6]'))
        self.refused('"pmic.stock[0].light" must be two values 0-0xFF', 'el71',
                     (r'^light = \[0x01, 0x05\]', 'light = [0x01]'))
        self.refused('[battery] is missing', 'el71', (r'^\[battery\]\n(.*\n)*', ''))
        self.refused('[charging] is missing', 'el71', (r'^\[charging\]\nenabled = true\n.*\n', ''))
        self.refused('"charging.charge_control_write" = "bits" must be one of clear_set, value', 's75',
                     ('charge_control_write = "value"', 'charge_control_write = "bits"'))
        self.refused('"charging.enabled" must be true or false', 's68', ('enabled = true', 'enabled = 1'))
        # What the W2182 phones and the S75's radio differ in (doc/hw/board-c81.md).
        self.refused('"sleep.wake_external" must be true or false', 's75',
                     ('wake_external = true', 'wake_external = 1'))
        self.refused('unknown key "usb.clk48m"', 'c81', ('clk48m_div2 = true', 'clk48m = true'))
        self.refused('"radio.tx" must be one of s75', 'c81', (r'^tx = "s75"', 'tx = "s68"'))
        self.refused('"radio.afc_save" must be true or false', 'c81',
                     ('afc_save = false', 'afc_save = 0'))
        self.refused('"light.interlock" = "none", but bsp board siemens-c81 has a W2182', 'c81',
                     (r'^interlock = .*\n', ''))
        self.refused('must rise in mV and fall in used capacity', 'el71',
                     (r'\[3590, 970\]', '[3390, 970]'))
        self.refused('battery.curve[1] = [3590, 1001] is out of range', 's75',
                     (r'\[3548, 986\]', '[3590, 1001]'))
        self.refused('must end at used capacity 0', 'el71', (r'\[4141, 0\]', '[4141, 5]'))
        self.refused('"battery.cutoff_mv" = 0x1194 is out of range', 'el71',
                     (r'^cutoff_mv = \d+', 'cutoff_mv = 4500'))
        self.refused('pairs of integers', 'el71', (r'\[3398, 1000\], ', '[3398], '))
        self.refused('unknown key "battery.full_mv"', 's75', (r'^start_min_mv', 'full_mv'))

    def test_bad_board_names(self):
        for name in ('../el71', 'EL71', 'toolongname'):
            with self.assertRaisesRegex(BoardError, 'bad board name'):
                overlay.load(name, boardgen.DEFAULT_BOARDS, boardgen.DEFAULT_HWDB)
        with self.assertRaisesRegex(BoardError, 'no board "sl75"'):
            overlay.load('sl75', boardgen.DEFAULT_BOARDS, boardgen.DEFAULT_HWDB)


class Cli(Base):
    def run_main(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            status = boardgen.main(list(args))
        return status, out.getvalue(), err.getvalue()

    def test_error_exit(self):
        boards = self.overlay('el71', (r'^volume_up = .*\n', ''))
        status, _, err = self.run_main('--board', 'test', '--boards', str(boards), '--check')
        self.assertEqual(status, 1)
        self.assertRegex(err, r'^boardgen: error: .*test\.toml: key role "keys\.volume_up" '
                              r'is missing\n$')

    def test_check_writes_nothing(self):
        status, out, _ = self.run_main('--board', 's75', '--check')
        self.assertEqual(status, 0)
        self.assertIn('s75 (bsp siemens-s75): checked', out)

    def test_out(self):
        status, _, _ = self.run_main('--board', 'el71', '--out', str(self.dir / 'gen'))
        self.assertEqual(status, 0)
        self.assertEqual(sorted(p.name for p in (self.dir / 'gen').iterdir()),
                         ['board.c', 'board.h', 'defconfig.fragment', 'flashmap.json'])


class BspReader(Base):
    def test_multi_line_inline_tables(self):
        text = ('a = {\n\tx = { y = 1, }, # comment\n\tz = "}#{",\n}\n'
                'b = [1, 2] # kept\nc = """\n{\n"""\n')
        self.assertEqual(tomllib.loads(bsp.join_inline_tables(text)),
                         {'a': {'x': {'y': 1}, 'z': '}#{'}, 'b': [1, 2], 'c': '{\n'})

    def test_merge(self):
        base = {'t': {'a': 1, 'b': {'c': 2}}, 'l': [{'x': 1}], 'v': [1]}
        bsp.merge(base, {'t': {'b': {'d': 3}, 'a': 4}, 'l': [{'x': 2}], 'v': [2]})
        self.assertEqual(base, {'t': {'a': 4, 'b': {'c': 2, 'd': 3}}, 'l': [{'x': 1}, {'x': 2}],
                                'v': [2]})

    def write_bsp(self, files):
        data = self.dir / 'data'
        for name, text in files.items():
            (data / 'board' / name).parent.mkdir(parents=True, exist_ok=True)
            (data / 'board' / name).write_text(text)
        return data

    def test_extends_chain(self):
        data = self.write_bsp({
            'include/base.toml': '[board]\nplatform = "siemens"\n[x]\na = 1\nb = 1\n',
            'mid.toml': '[board]\nextends = "include/base.toml"\n[x]\nb = 2\n',
            'top.toml': '[board]\nextends = "mid.toml"\nmodel = "T"\n[x]\nc = 3\n',
        })
        cfg, files = bsp.load_board(data, 'top')
        self.assertEqual(cfg['x'], {'a': 1, 'b': 2, 'c': 3})
        self.assertEqual([f.name for f in files], ['base.toml', 'mid.toml', 'top.toml'])

    def test_mixins(self):
        # Each file's mixins merge after its base and before the file itself (BoardMetadata.pm).
        data = self.write_bsp({
            'include/base.toml': '[board]\nplatform = "siemens"\n[x]\na = 1\nb = 1\n',
            'include/mixins/m.toml': '[x]\nb = 2\nc = 2\n',
            'top.toml': '[board]\nextends = "include/base.toml"\nmixins = ["include/mixins/m.toml"]\n'
                        '[x]\nc = 3\n',
            'bad.toml': '[board]\nmixins = ["include/mixins/b.toml"]\n',
            'include/mixins/b.toml': '[board]\nmodel = "M"\n',
        })
        cfg, files = bsp.load_board(data, 'top')
        self.assertEqual(cfg['x'], {'a': 1, 'b': 2, 'c': 3})
        self.assertEqual([f.name for f in files], ['base.toml', 'm.toml', 'top.toml'])
        with self.assertRaisesRegex(BoardError, r'b\.toml'):
            bsp.load_board(data, 'bad')

    def test_extends_loop(self):
        data = self.write_bsp({'a.toml': '[board]\nextends = "b.toml"\n',
                               'b.toml': '[board]\nextends = "a.toml"\n'})
        with self.assertRaisesRegex(BoardError, 'too many nested extends'):
            bsp.load_board(data, 'a')

    def test_broken_bsp_file(self):
        data = self.write_bsp({'a.toml': '[board\n'})
        with self.assertRaisesRegex(BoardError, r'a\.toml: '):
            bsp.load_board(data, 'a')

    def test_cfi(self):
        data = boardgen.DEFAULT_HWDB
        self.assertEqual(bsp.cfi_geometry(data, 0x0020, 0x8819), (64 << 20, [(256, 0x40000)]))
        self.assertEqual(bsp.cfi_geometry(data, 0x0089, 0x880D),
                         (32 << 20, [(255, 0x20000), (4, 0x8000)]))
        with self.assertRaisesRegex(BoardError, 'no CFI dump for flash 1234:5678'):
            bsp.cfi_geometry(data, 0x1234, 0x5678)


if __name__ == '__main__':
    unittest.main()
