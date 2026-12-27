# SPDX-License-Identifier: MIT
"""boardgen's tables for the EL71, E71, S75, S68 and C81 against references that don't go
through boardgen:

- GPIOs: the bsp's generated lib/gen/board_siemens_<board>.h, resolved through pmb8876_regs.h;
- keys, matrix lines, END and ADC (the bsp's header has none of them): hwdb's board TOMLs, read
  line by line along the extends chain;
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
HWDB = ROOT / 'third_party' / 'hwdb'
TMP = ROOT / 'build' / 'host-tests' / 'boardgen'
BOARDS = {'el71': 'siemens-el71', 'e71': 'siemens-e71', 's75': 'siemens-s75', 's68': 'siemens-s68',
          'c81': 'siemens-c81'}
# D20 and the bsp boards: the app switcher key, and whether there is a slider. The hardware IDs
# are the ones the stock firmware accepts (doc/hw/boot-handover.md, "Hardware ID").
EXPECTED = {
    'e71': {'app_switcher': None, 'slider': [], 'block': 0x40000,
            'panel': ('jbt6k71', 240, 320, 180), 'hardware_id': 413, 'card': ('1', '1')},
    'el71': {'app_switcher': 'BROWSER', 'slider': ['OPEN_CLOSE_SW1', 'OPEN_CLOSE_SW2'],
             'block': 0x40000, 'panel': ('jbt6k71', 240, 320, 180), 'hardware_id': 408,
             'card': ('1', '1')},
    's75': {'app_switcher': 'BROWSER', 'slider': [], 'block': 0x20000,
            'panel': ('ssd1286', 132, 176, 0), 'bsp_panel': 'pcf8882', 'hardware_id': 400, 'card': ('0', '0')},
    's68': {'app_switcher': 'CAMERA', 'slider': [], 'block': 0x40000,
            'panel': ('l2f50333t', 132, 176, 180), 'hardware_id': 404, 'card': None},
    'c81': {'app_switcher': 'BROWSER', 'slider': [], 'block': 0x40000,
            'panel': ('ssd1286', 132, 176, 0), 'bsp_panel': 'pcf8882', 'hardware_id': 412, 'card': ('0', '0')},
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
    """The bsp board's keys, matrix lines, PMIC END output, END key and ADC channels, read line by
    line from its TOML files (base first, each file's mixins before it; later files override)."""
    def chain(path):
        text = path.read_text()
        m = re.search(r'^extends\s*=\s*"([^"]+)"', text, re.M)
        files = chain(path.parent / m.group(1)) if m else []
        m = re.search(r'^mixins\s*=\s*\[([^\]]*)\]', text, re.M)
        for mixin in re.findall(r'"([^"]+)"', m.group(1)) if m else []:
            files.append(path.parent / mixin)
        return files + [path]
    files = chain(HWDB / 'board' / f'{bsp_name}.toml')
    keys, lines, parts, end = {}, {}, {}, {}
    for f in files:
        section = ''
        text = re.sub(r'#.*', '', f.read_text())
        # A table over several lines on one line.
        text = re.sub(r'\{[^{}]*\}', lambda m: ' '.join(m.group().split()), text)
        for line in text.splitlines():
            line = line.strip()
            if m := re.fullmatch(r'\[([^\]]+)\]', line):
                section = m.group(1)
            elif section == 'peripheral.KEYPAD_MATRIX':
                if m := re.fullmatch(r'keys\.(\w+)\s*=\s*\[(\d+),\s*(\d+)\]', line):
                    keys[m.group(1)] = (int(m.group(2)), int(m.group(3)))
                elif m := re.fullmatch(r'pins\s*=\s*\{(.*)\}', line):
                    for name, pin in re.findall(r'(\w+)\s*=\s*"(\w+)"', m.group(1)):
                        lines[name] = pin
            elif section == 'peripheral.PMIC':
                if m := re.fullmatch(r'pins\.ON_OFF_OUT\s*=\s*"(\w+)"', line):
                    end['pin'] = m.group(1)
            elif section == 'peripheral.END_KEY':
                if m := re.fullmatch(r'key\s*=\s*"(\w+)"', line):
                    end['key'] = m.group(1)
                elif m := re.fullmatch(r'props\s*=\s*\{ level = (true|false) \}', line):
                    end['level'] = m.group(1) == 'true'
            elif section.startswith('peripheral.'):
                part = parts.setdefault(section[11:], {})
                if m := re.fullmatch(r'pins\s*=\s*\{(.*)\}', line):
                    part['pins'] = dict(re.findall(r'([\w-]+)\s*=\s*"([^"]+)"', m.group(1)))
                elif m := re.fullmatch(r'props\s*=\s*\{(.*)\}', line):
                    part.update(re.findall(r'([\w-]+)\s*=\s*"?([\w-]+)"?', m.group(1)))
                elif m := re.fullmatch(r'type\s*=\s*"([\w-]+)"', line):
                    part['type'] = m.group(1)
    # The ADC channels: a voltage-divider from the battery or a resistor to ground on an input.
    analog = {}
    for part in parts.values():
        pins = part.get('pins', {})
        if part.get('type') == 'voltage-divider' and pins.get('OUT', '').startswith('M_'):
            source = parts[pins['IN'].split(':')[0]]
            analog[int(pins['OUT'][2:])] = {'type': 'resistor_divider', 'r1': part['top'],
                                            'r2': part['bottom'], 'value': source['voltage']}
        elif part.get('type') == 'resistor' and list(pins) == ['A'] and pins['A'].startswith('M_'):
            analog[int(pins['A'][2:])] = {'type': 'resistor', 'value': part['value']}
    return keys, lines, analog, end


def architecture_map(board):
    """[(region names, start, end)] from the board's flash map table in architecture section 4."""
    text = (ROOT / 'doc' / 'architecture.md').read_text()
    if board == 'e71':  # Section 4 explicitly shares the EL71 map.
        board = 'el71'
    section = re.search(rf'### {board.upper()} flash map\n(.*?)\n###', text, re.S).group(1)
    rows = []
    for m in re.finditer(r'^\| ([^|]+?) \| ([0-9A-F]{8})–([0-9A-F]{8}) \|', section, re.M):
        rows.append(([n.strip() for n in m.group(1).split(',')], int(m.group(2), 16),
                     int(m.group(3), 16) + 1))
    return rows


DUMPER = r'''
#include <stdio.h>
#include <stdlib.h>
#include "board.h"
int main(int argc, char **argv) {
	const struct fw89_board *b = &fw89_boards[argc > 1 ? atoi(argv[1]) : 0];
	fw89_board_set(b);
	printf("{\"name\": \"%%s\", \"gpio\": {", fw89_board()->name);
	%(gpios)s
	printf("\"\": 0}, \"code\": {");
	%(codes)s
	printf("\"\": 0}, \"roles\": {");
	%(roles)s
	printf("\"\": 0}, \"keys\": [");
	for (int i = 0; i < b->key_count; i++)
		printf("%%s[%%d, %%d, %%d]", i ? ", " : "", b->keys[i].key, b->keys[i].out, b->keys[i].in);
	printf("], \"kp_out\": [");
	for (int i = 0; i < b->kp_outs; i++)
		printf("%%s%%d", i ? ", " : "", b->kp_out[i]);
	printf("], \"kp_in\": [");
	for (int i = 0; i < b->kp_ins; i++)
		printf("%%s%%d", i ? ", " : "", b->kp_in[i]);
	printf("], \"adc\": [");
	for (int i = 0; i < b->adc_count; i++)
		printf("%%s[%%d, %%d, %%lu, %%lu, %%lu]", i ? ", " : "", b->adc[i].channel,
			b->adc[i].type, (unsigned long)b->adc[i].r1, (unsigned long)b->adc[i].r2,
			(unsigned long)b->adc[i].value);
	printf("], \"regions\": [");
	for (int i = 0; i < b->region_count; i++)
		printf("%%s[\"%%s\", %%d, %%d, %%lu, %%lu]", i ? ", " : "", b->regions[i].name,
			b->regions[i].id, b->regions[i].kept, (unsigned long)b->regions[i].start,
			(unsigned long)b->regions[i].size);
	printf("], \"slider\": [");
	for (int i = 0; i < b->slider_gpios; i++)
		printf("%%s%%d", i ? ", " : "", b->slider_gpio[i]);
	printf("], \"dies\": [");
	for (int i = 0; i < b->die_sets; i++)
		for (int cs = 0; cs < FW89_BOARD_FLASH_CS; cs++)
			printf("%%s[%%d, %%d, %%d, %%d]", i || cs ? ", " : "", b->dies[i].cs[cs].vendor,
				b->dies[i].cs[cs].device, b->dies[i].cs[cs].size_log2, b->dies[i].cs[cs].any_id);
	printf("], \"end\": [%%d, %%d, %%d], \"pmic\": %%d, \"panel\": [%%d, %%d, %%d, %%d],",
		b->end_key, b->end_gpio, b->end_level, FW89_BOARD_PMIC_I2C_ADDR, b->panel,
		FW89_BOARD_PANEL_WIDTH, FW89_BOARD_PANEL_HEIGHT, b->panel_rotation);
	printf(" \"block\": %%lu, \"adc_battery\": %%d, \"hardware_id\": %%d, \"card\": %%d,",
		(unsigned long)b->flash_block, b->adc_battery, b->hardware_id, b->has_card);
	printf(" \"card_cd\": [%%d, %%d], \"chip\": %%d, \"bootcore\": [\"%%s\", %%d]}\n",
		b->card_cd_active_high, b->card_cd_needs_power, b->chip, b->bootcore,
		b->bootcore_version);
	return 0;
}
'''


def dump(gen, gpio_names, index=0):
    """Compiles a program against gen/board.h and gen/board.c and returns what it prints for
    fw89_boards[index]."""
    source = DUMPER % {
        'gpios': '\n\t'.join(f'printf("\\"{n}\\": %d, ", FW89_GPIO_{n});' for n in gpio_names),
        'codes': '\n\t'.join(f'printf("\\"{n}\\": %d, ", FW89_KEY_{n});'
                             for n in overlay.KEY_NAMES),
        'roles': '\n\t'.join(f'printf("\\"{r}\\": %d, ", b->role[FW89_ROLE_{r.upper()}]);'
                             for r in overlay.ROLES),
    }
    (gen / 'dump.c').write_text(source)
    exe = gen / 'dump'
    subprocess.run(['cc', '-std=c17', '-Wall', '-Wextra', '-Werror', '-pedantic', '-I', str(gen),
                    '-o', str(exe), str(gen / 'dump.c'), str(gen / 'board.c')], check=True)
    out = json.loads(subprocess.run([str(exe), str(index)], check=True, capture_output=True,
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
            bsp_panel = EXPECTED[board].get('bsp_panel', driver)
            self.assertIn(f'BOARD_LCD0_TYPE_{bsp_panel.upper()}', header)
            self.assertEqual(d['panel'], [overlay.PANELS[driver], *EXPECTED[board]['panel'][1:]])
            self.assertEqual(d['card'], int('BOARD_SD_SLOT_TYPE_SD_SLOT' in header and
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
            kp_out = {int(k[3:]): pin(v) for k, v in lines.items() if k.startswith('OUT')}
            kp_in = {int(k[2:]): pin(v) for k, v in lines.items() if k.startswith('IN')}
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
            switcher = EXPECTED[board]['app_switcher']
            self.assertEqual(d['roles']['app_switcher'], d['code'][switcher] if switcher else 0)
            self.assertEqual(d['roles']['end'], d['code']['END_CALL'])
            self.assertEqual(d['roles']['center'], d['code']['NAV_CENTER'])
            self.assertEqual(d['slider'],
                             [d['gpio'][n] for n in EXPECTED[board]['slider']], board)
            self.assertEqual(d['hardware_id'], EXPECTED[board]['hardware_id'], board)

    def test_card_detect(self):
        # doc/hw/mmci.md fact 13: the EL71's detect is active high and needs card power.
        for board in BOARDS:
            d = self.dumps[board]
            if EXPECTED[board]['card'] is None:  # the S68: no slot, though the bsp has one
                self.assertEqual((d['card'], d['card_cd']), (0, [0, 0]), board)
                continue
            self.assertEqual(d['card'], 1, board)
            self.assertEqual(tuple(str(v) for v in d['card_cd']), EXPECTED[board]['card'], board)

    def test_detection(self):
        # D84: the PMB8876, the bootcore, and CS0 always with a die.
        for board in BOARDS:
            d = self.dumps[board]
            loaded = overlay.load(board, boardgen.DEFAULT_BOARDS, boardgen.DEFAULT_HWDB)
            self.assertEqual(d['chip'], 0x1B00, board)
            self.assertEqual(d['bootcore'], [loaded.bootcore['name'], loaded.bootcore['version']])
            dies = [d['dies'][i:i + 3] for i in range(0, len(d['dies']), 3)]
            self.assertEqual(dies, [[list(die) for die in s] for s in loaded.dies], board)
            self.assertTrue(all(s[0][2] for s in dies), board)

    def test_combined_image(self):
        # D84: one image for the S75, S68 and C81, the same descriptors as their own images.
        _, table = boardgen.images()
        for name, image in table.items():
            if len(image['boards']) < 2:
                continue
            gen = self.tmp / name
            boardgen.generate(None, gen, image_name=name)
            files = {p.name for p in gen.iterdir()}
            self.assertTrue(files >= {'board.c', 'board.h', 'defconfig.fragment'}, name)
            pins = {board: bsp_gpios(BOARDS[board])[0] for board in image['boards']}
            shared = defines(gen / 'board.h')
            for i, board in enumerate(image['boards']):
                self.assertIn(f'flashmap-{board}.json', files, name)
                doc = json.loads((gen / f'flashmap-{board}.json').read_text())
                self.assertEqual((doc['board'], doc['image']), (board, image['id']))
                # A name left out of the shared defines is another pin on one of the other boards.
                gpios = {k: v for k, v in pins[board].items() if f'FW89_GPIO_{k}' in shared}
                for k in pins[board].keys() - gpios.keys():
                    self.assertTrue(any(k in p and p[k] != pins[board][k] for p in pins.values()),
                                    f'{name}: {k}')
                d = dump(gen, gpios, i)
                self.assertEqual(d['name'], board)
                self.assertEqual({k: d['gpio'][k] for k in gpios}, gpios, board)
                del d['gpio']
                alone = dict(self.dumps[board])
                del alone['gpio']
                self.assertEqual(d, alone, f'{name}: {board}')

    def test_flash_maps_follow_the_architecture(self):
        for board in BOARDS:
            d = self.dumps[board]
            self.assertEqual(d['block'], EXPECTED[board]['block'])
            regions = d['regions']
            kinds = {r.name: r.kind for r in overlay.load(board, boardgen.DEFAULT_BOARDS,
                                                          boardgen.DEFAULT_HWDB).regions}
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
