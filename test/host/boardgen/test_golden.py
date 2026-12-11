# SPDX-License-Identifier: MIT
"""boardgen's tables for the EL71 and S75 against references that don't go through boardgen:

- GPIOs: the bsp's generated lib/gen/board_siemens_<board>.h, resolved through pmb8876_regs.h;
- keys, matrix lines, END and ADC (the bsp's header has none of them): the bsp TOMLs, read line
  by line along the extends chain;
- flash maps: the tables in doc/architecture.md section 4.

The values are read back from a host program compiled against the generated board.h and board.c,
so they are what C code sees."""

import json
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools' / 'boardgen'))

import boardgen  # noqa: E402
import overlay  # noqa: E402

BSP = ROOT / 'third_party' / 'bsp' / 'lib'
TMP = ROOT / 'build' / 'host-tests' / 'boardgen'
BOARDS = {'el71': 'siemens-el71', 's75': 'siemens-s75', 's68': 'siemens-s68'}
# D20 and the bsp boards: the app switcher key, and whether there is a slider. The hardware IDs
# are the ones the stock firmware accepts (doc/hw/boot-handover.md, "Hardware ID").
EXPECTED = {
    'el71': {'app_switcher': 'MUSIC', 'slider': ['OPEN_CLOSE_SW1', 'OPEN_CLOSE_SW2'],
             'block': 0x40000, 'panel': ('jbt6k71', 240, 320, 180), 'hardware_id': 408,
             'card': ('1', '1')},
    's75': {'app_switcher': 'BROWSER', 'slider': [], 'block': 0x20000,
            'panel': ('ssd1286', 132, 176, 0), 'hardware_id': 400, 'card': ('0', '0')},
    's68': {'app_switcher': 'CAMERA', 'slider': [], 'block': 0x40000,
            'panel': ('l2f50333t', 132, 176, 180), 'hardware_id': 404, 'card': None},
}


def defines(path):
    return dict(re.findall(r'^#define\s+(\w+)\s+(\S+)', path.read_text(), re.M))


def bsp_gpios(bsp_name):
    """GPIO numbers by board name, from the bsp's generated headers only."""
    regs = {k: int(v, 0) for k, v in defines(BSP / 'gen' / 'pmb8876_regs.h').items()
            if k.startswith('GPIO_') and re.fullmatch(r'\d+', v)}
    header = defines(BSP / 'gen' / f'board_{bsp_name.replace("-", "_")}.h')
    return {k[5:]: regs[v] for k, v in header.items() if k.startswith('GPIO_')}, regs, header


def bsp_lines(bsp_name):
    """The bsp board's keys, matrix lines, PMIC END output, END key and analog channels, read
    line by line from its TOML files (base first; later files override)."""
    files = []
    path = BSP / 'data' / 'board' / f'{bsp_name}.toml'
    while path:
        files.insert(0, path)
        m = re.search(r'^extends\s*=\s*"([^"]+)"', path.read_text(), re.M)
        path = (path.parent / m.group(1)) if m else None
    keys, lines, analog, end = {}, {}, {}, {}
    for f in files:
        section = ''
        for line in f.read_text().splitlines():
            line = line.split('#')[0].strip()
            if m := re.fullmatch(r'\[([^\]]+)\]', line):
                section = m.group(1)
            elif section == 'peripheral.KEYPAD_MATRIX':
                if m := re.fullmatch(r'keys\.(\w+)\s*=\s*\[(\d+),\s*(\d+)\]', line):
                    keys[m.group(1)] = (int(m.group(2)), int(m.group(3)))
                elif m := re.fullmatch(r'(in|out)\s*=\s*\{(.*)\}', line):
                    for name, pin in re.findall(r'(\w+)\s*=\s*"(\w+)"', m.group(2)):
                        lines[name] = pin
            elif section == 'peripheral.PMIC':
                if m := re.fullmatch(r'out\.ON_OFF_OUT\s*=\s*"(\w+)"', line):
                    end['pin'] = m.group(1)
            elif section == 'peripheral.END_KEY':
                if m := re.fullmatch(r'(key|level)\s*=\s*"?(\w+)"?', line):
                    end[m.group(1)] = m.group(2)
            elif section == 'analog':
                if m := re.fullmatch(r'M_(\d+)\s*=\s*\{(.*)\}', line):
                    analog[int(m.group(1))] = dict(re.findall(r'(\w+)\s*=\s*"?(\w+)"?', m.group(2)))
    return keys, lines, analog, end


def architecture_map(board):
    """[(region names, start, end)] from the board's flash map table in architecture section 4."""
    text = (ROOT / 'doc' / 'architecture.md').read_text()
    section = re.search(rf'### {board.upper()} flash map\n(.*?)\n###', text, re.S).group(1)
    rows = []
    for m in re.finditer(r'^\| ([^|]+?) \| ([0-9A-F]{8})–([0-9A-F]{8}) \|', section, re.M):
        rows.append(([n.strip() for n in m.group(1).split(',')], int(m.group(2), 16),
                     int(m.group(3), 16) + 1))
    return rows


DUMPER = r'''
#include <stdio.h>
#include "board.h"
#define S(x) #x
int main(void) {
	printf("{\"gpio\": {");
	%(gpios)s
	printf("\"\": 0}, \"code\": {");
	%(codes)s
	printf("\"\": 0}, \"roles\": {");
	%(roles)s
	printf("\"\": 0}, \"keys\": [");
	for (int i = 0; i < FW89_BOARD_KEY_COUNT; i++)
		printf("%%s[%%d, %%d, %%d]", i ? ", " : "", fw89_board_keys[i].key, fw89_board_keys[i].out,
			fw89_board_keys[i].in);
	printf("], \"kp_out\": [");
	for (int i = 0; i < FW89_BOARD_KP_OUTS; i++)
		printf("%%s%%d", i ? ", " : "", fw89_board_kp_out[i]);
	printf("], \"kp_in\": [");
	for (int i = 0; i < FW89_BOARD_KP_INS; i++)
		printf("%%s%%d", i ? ", " : "", fw89_board_kp_in[i]);
	printf("], \"adc\": [");
	for (int i = 0; i < FW89_BOARD_ADC_COUNT; i++)
		printf("%%s[%%d, %%d, %%lu, %%lu, %%lu]", i ? ", " : "", fw89_board_adc[i].channel,
			fw89_board_adc[i].type, (unsigned long)fw89_board_adc[i].r1,
			(unsigned long)fw89_board_adc[i].r2, (unsigned long)fw89_board_adc[i].value);
	printf("], \"regions\": [");
	for (int i = 0; i < FW89_FLASH_REGION_COUNT; i++)
		printf("%%s[\"%%s\", %%d, %%d, %%lu, %%lu]", i ? ", " : "", fw89_board_regions[i].name,
			fw89_board_regions[i].id, fw89_board_regions[i].kept,
			(unsigned long)fw89_board_regions[i].start, (unsigned long)fw89_board_regions[i].size);
	printf("], \"slider\": [");
#if FW89_BOARD_HAS_SLIDER
	for (int i = 0; i < FW89_BOARD_SLIDER_GPIOS; i++)
		printf("%%s%%d", i ? ", " : "", fw89_board_slider_gpio[i]);
#endif
	printf("], \"end\": [%%d, %%d, %%d], \"pmic\": %%d, \"panel\": [%%d, %%d, %%d, %%d],",
		FW89_BOARD_END_KEY, FW89_BOARD_END_GPIO, FW89_BOARD_END_LEVEL, FW89_BOARD_PMIC_I2C_ADDR,
		FW89_BOARD_PANEL, FW89_BOARD_PANEL_WIDTH, FW89_BOARD_PANEL_HEIGHT, FW89_BOARD_PANEL_ROTATION);
	printf(" \"block\": %%lu, \"adc_battery\": %%d, \"hardware_id\": %%d, \"card\": %%d}\n",
		(unsigned long)FW89_FLASH_BLOCK, FW89_BOARD_ADC_BATTERY, FW89_BOARD_HARDWARE_ID,
		FW89_BOARD_HAS_CARD);
	return 0;
}
'''


def dump(gen, gpio_names):
    """Compiles a program against gen/board.h and gen/board.c and returns what it prints."""
    source = DUMPER % {
        'gpios': '\n\t'.join(f'printf("\\"{n}\\": %d, ", FW89_GPIO_{n});' for n in gpio_names),
        'codes': '\n\t'.join(f'printf("\\"{n}\\": %d, ", FW89_KEY_{n});'
                             for n in overlay.KEY_NAMES),
        'roles': '\n\t'.join(f'printf("\\"{r}\\": %d, ", FW89_KEY_ROLE_{r.upper()});'
                             for r in overlay.ROLES),
    }
    (gen / 'dump.c').write_text(source)
    exe = gen / 'dump'
    subprocess.run(['cc', '-std=c17', '-Wall', '-Wextra', '-Werror', '-pedantic', '-I', str(gen),
                    '-o', str(exe), str(gen / 'dump.c'), str(gen / 'board.c')], check=True)
    out = json.loads(subprocess.run([str(exe)], check=True, capture_output=True,
                                    text=True).stdout)
    for table in ('gpio', 'code', 'roles'):
        del out[table]['']
    return out


@unittest.skipUnless(shutil.which('cc'), 'no host C compiler (cc)')
class Golden(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        TMP.mkdir(parents=True, exist_ok=True)
        cls.tmp = Path(tempfile.mkdtemp(prefix='golden-', dir=TMP))
        cls.gen, cls.dumps = {}, {}
        for board, bsp_name in BOARDS.items():
            gen = cls.tmp / board
            boardgen.generate(board, gen)
            cls.gen[board] = gen
            cls.dumps[board] = dump(gen, bsp_gpios(bsp_name)[0])

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def test_files(self):
        for board, gen in self.gen.items():
            for name in ('board.c', 'board.h', 'defconfig.fragment', 'flashmap.json'):
                self.assertTrue((gen / name).is_file(), f'{board}: {name}')
            for name in ('board.c', 'board.h'):
                for line in (gen / name).read_text().splitlines():
                    self.assertLessEqual(len(line.expandtabs(4)), 100, f'{board} {name}: {line}')

    def test_gpios_equal_the_bsp_header(self):
        for board, bsp_name in BOARDS.items():
            expected, _, _ = bsp_gpios(bsp_name)
            self.assertEqual(self.dumps[board]['gpio'], expected, board)
            generated = {k[10:] for k in defines(self.gen[board] / 'board.h')
                         if k.startswith('FW89_GPIO_')}
            self.assertEqual(generated, set(expected), f'{board}: no extra FW89_GPIO_ defines')

    def test_peripherals_equal_the_bsp_header(self):
        for board, bsp_name in BOARDS.items():
            _, _, header = bsp_gpios(bsp_name)
            d = self.dumps[board]
            driver = EXPECTED[board]['panel'][0]
            self.assertIn(f'BOARD_HAS_LCD0_{driver.upper()}', header)
            self.assertEqual(d['panel'], [overlay.PANELS[driver], *EXPECTED[board]['panel'][1:]])
            self.assertEqual(d['card'], int('BOARD_HAS_SD_SLOT_SD_SLOT' in header and
                                            EXPECTED[board]['card'] is not None))
            self.assertIn('PMB8876', header)

    def test_keys_and_lines_equal_the_bsp(self):
        for board, bsp_name in BOARDS.items():
            d = self.dumps[board]
            keys, lines, _, end = bsp_lines(bsp_name)
            _, regs, header = bsp_gpios(bsp_name)

            def pin(name):
                if name == 'GND':
                    return 0xFE
                return regs[header.get(f'GPIO_{name}', f'GPIO_{name}')]

            names = {code: name for name, code in d['code'].items()}
            self.assertEqual({names[k]: (o, i) for k, o, i in d['keys']}, keys, board)
            self.assertEqual(len(d['keys']), len(keys), f'{board}: one entry per key')
            kp_out = {int(k[3:]): pin(v) for k, v in lines.items() if k.startswith('out')}
            kp_in = {int(k[2:]): pin(v) for k, v in lines.items() if k.startswith('in')}
            self.assertEqual({i: p for i, p in enumerate(d['kp_out']) if p != 0xFF}, kp_out, board)
            self.assertEqual({i: p for i, p in enumerate(d['kp_in']) if p != 0xFF}, kp_in, board)
            self.assertEqual(d['end'], [d['code'][end['key']], pin(end['pin']), int(end['level'])])

    def test_adc_equals_the_bsp(self):
        types = {'resistor': 1, 'resistor_divider': 2, 'voltage': 3}
        for board, bsp_name in BOARDS.items():
            analog = bsp_lines(bsp_name)[2]
            expected = [[ch, types[a['type']], int(a.get('r1', 0)), int(a.get('r2', 0)),
                         int(a['value'])] for ch, a in sorted(analog.items())]
            self.assertEqual(self.dumps[board]['adc'], expected, board)
            self.assertEqual(self.dumps[board]['adc_battery'], 1, board)

    def test_roles(self):
        for board in BOARDS:
            d = self.dumps[board]
            for role, required in overlay.ROLES.items():
                if required:
                    self.assertNotEqual(d['roles'][role], 0, f'{board}: {role}')
            self.assertEqual(d['roles']['app_switcher'], d['code'][EXPECTED[board]['app_switcher']])
            self.assertEqual(d['roles']['end'], d['code']['END_CALL'])
            self.assertEqual(d['roles']['center'], d['code']['NAV_CENTER'])
            self.assertEqual(d['slider'],
                             [d['gpio'][n] for n in EXPECTED[board]['slider']], board)
            self.assertEqual(d['hardware_id'], EXPECTED[board]['hardware_id'], board)

    def test_card_detect(self):
        # doc/hw/mmci.md fact 13: the EL71's detect is active high and needs card power.
        for board in BOARDS:
            d = defines(self.gen[board] / 'board.h')
            if EXPECTED[board]['card'] is None:  # the S68: no slot, though the bsp has one
                self.assertEqual(d['FW89_BOARD_HAS_CARD'], '0', board)
                self.assertNotIn('FW89_BOARD_CARD_CD_ACTIVE_HIGH', d, board)
                continue
            self.assertEqual(d['FW89_BOARD_HAS_CARD'], '1', board)
            self.assertEqual((d['FW89_BOARD_CARD_CD_ACTIVE_HIGH'],
                              d['FW89_BOARD_CARD_CD_NEEDS_POWER']), EXPECTED[board]['card'], board)

    def test_flash_maps_follow_the_architecture(self):
        for board in BOARDS:
            d = self.dumps[board]
            self.assertEqual(d['block'], EXPECTED[board]['block'])
            regions = d['regions']
            kinds = {r.name: r.kind for r in overlay.load(board, boardgen.DEFAULT_BOARDS,
                                                          boardgen.DEFAULT_BSP_DATA).regions}
            covered = 0
            for names, start, end in architecture_map(board):
                inside = [r for r in regions if start <= r[3] and r[3] + r[4] <= end]
                self.assertTrue(inside, f'{board}: nothing in {start:08X}-{end - 1:08X}')
                self.assertEqual(sum(r[4] for r in inside), end - start,
                                 f'{board}: {names} {start:08X}-{end - 1:08X}')
                for r in inside:
                    self.assertTrue(r[0] in names or kinds[r[0]] in names, f'{board}: {r[0]}')
                covered += end - start
            self.assertEqual(covered, 0x4000000, f'{board}: the tables cover 64 MiB')
            self.assertEqual([r[1] for r in regions],
                             [overlay.REGION_IDS[r[0] if r[2] else kinds[r[0]]] for r in regions])

    def test_arm_compile(self):
        if not shutil.which('arm-none-eabi-gcc'):
            self.skipTest('no arm-none-eabi-gcc')
        for board, gen in self.gen.items():
            subprocess.run(['arm-none-eabi-gcc', '-std=c17', '-Wall', '-Wextra', '-Werror',
                            '-pedantic', '-mcpu=arm926ej-s', '-c', str(gen / 'board.c'),
                            '-o', str(gen / 'board.o')], check=True)

    def test_flashmap_json(self):
        for board in BOARDS:
            doc = json.loads((self.gen[board] / 'flashmap.json').read_text())
            self.assertEqual((doc['format'], doc['board']), (1, board))
            self.assertEqual(doc['hardware_id'], EXPECTED[board]['hardware_id'])
            self.assertEqual([[r['name'], r['start'], r['size']] for r in doc['flash']['region']],
                             [[r[0], r[3], r[4]] for r in self.dumps[board]['regions']])
            self.assertEqual(doc['dsp']['mask'], 0x0801)

    def test_unchanged_files_are_not_rewritten(self):
        gen = self.tmp / 'again'
        boardgen.generate('el71', gen)
        before = {p.name: p.stat().st_mtime_ns for p in gen.iterdir()}
        boardgen.generate('el71', gen)
        self.assertEqual({p.name: p.stat().st_mtime_ns for p in gen.iterdir()}, before)


if __name__ == '__main__':
    unittest.main()
