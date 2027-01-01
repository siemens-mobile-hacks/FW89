# SPDX-License-Identifier: MIT
"""Writes the checked Boards of one image as board.h, board.c, defconfig.fragment and a
flashmap.json per board (D84: the descriptors of every board in the image; one is chosen at
start)."""

import json
import textwrap

from bsp import BoardError
from overlay import (ADC_TYPES, CHIP_IDS, KEY_LABELS, KEY_NAMES, KP_GND, LIGHT_BOOSTS, LIGHT_INTERLOCKS, LIGHT_TORCHES, PANELS, PMIC_START_MAX,
                     ROLES)
from r65_stock import R65_BLUEMOON, R65_CARD_BRIDGE, R65_SIDE_KEYS

FLASHMAP_FORMAT = 1
KP_PIN_NONE = 0xFF
KP_PIN_GND = 0xFE
GPIO_WORDS = 4
ADC_ENUM = {'resistor': 'FW89_ADC_RESISTOR', 'resistor_divider': 'FW89_ADC_DIVIDER',
            'voltage': 'FW89_ADC_VOLTAGE'}
# Regions every board of an image must have at the same place: the image is linked for them.
SHARED_KINDS = ('fw', 'apps')


class Image:
    """The boards of one image. id: the image's name in FW89_IMAGE_ID; header_id: the image
    header's board field (fw89img), set only when the image has several boards; phones: board
    name -> enum fw89_phone value."""

    def __init__(self, boards, phones, name=None, header_id=None, *, diagnostic=False):
        self.boards = boards
        self.name = name or boards[0].name
        self.header_id = header_id if len(boards) > 1 else None
        self.phones = phones
        for b in boards:
            if b.name not in phones:
                raise BoardError(f'board {b.name} has no number in boards/images.toml "phones"')
        first = boards[0]

        def same(what, get):
            for b in boards[1:]:
                if get(b) != get(first):
                    raise BoardError(f'image {self.name}: {b.name} and {first.name} differ in '
                                     f'{what} ({get(b)!r}, {get(first)!r}); one image needs one')
        same('CPU', lambda b: b.cpu)
        if diagnostic:
            if first.ram_size != min(b.ram_size for b in boards):
                raise BoardError('diagnostic must link against smallest SDRAM')
        else:
            same('RAM size', lambda b: b.ram_size)
        same('screen size', lambda b: (b.panel['width'], b.panel['height']))
        same('backlight', lambda b: b.panel['backlight'])
        same('PMIC', lambda b: (b.pmic['type'], b.pmic['addr']))
        same('flash base and size', lambda b: (b.flash['base'], b.flash['size']))
        for kind in (() if diagnostic else SHARED_KINDS):
            same(f'the {kind} region', lambda b: [(r.start, r.size) for r in b.regions
                                                  if r.kind == kind])
        if not diagnostic:
            same('image_into_apps', lambda b: b.flash['image_into_apps'])
            same('apps_min', lambda b: b.flash['apps_min'])
        # A name that is a different pin on another board (schematic net names can be) gets no
        # FW89_GPIO_ define: shared code can't use it, the board's own tables take the pin.
        self.gpios, split = {}, set()
        for b in boards:
            for name, pin in b.gpios.items():
                if self.gpios.setdefault(name, pin) != pin:
                    split.add(name)
        self.gpios = dict(sorted(((n, pin) for n, pin in self.gpios.items() if n not in split),
                                 key=lambda kv: (kv[1], kv[0])))
        for name, pin in self.gpios.items():
            if pin >= 32 * GPIO_WORDS:
                raise BoardError(f'GPIO {name} is pin {pin}; the descriptor has {32 * GPIO_WORDS}')


def _sources(board, root):
    def rel(path):
        try:
            return path.resolve().relative_to(root).as_posix()
        except ValueError:
            return path.as_posix()
    return [rel(board.overlay)] + [rel(p) for p in board.bsp_files]


def _defines(rows):
    width = max(len(name) for name, *_ in rows)
    lines = []
    for name, value, *comment in rows:
        line = f'#define {name.ljust(width)} {value}'
        if comment:
            line += f' /* {comment[0]} */'
        lines.append(line)
    return '\n'.join(lines)


def _enum(name, members):
    width = max(len(m) for m, _ in members)
    body = '\n'.join(f'\t{m.ljust(width)} = {v},' for m, v in members)
    return f'enum {name} {{\n{body}\n}};'


def _array(decl, items, indent=0):
    """A C initialiser, on one line if it fits in 100 columns, else wrapped with tabs (4 wide);
    indent: the tabs before decl."""
    tabs = '\t' * indent
    line = f'{decl} = {{{", ".join(items)}}};'
    if 4 * indent + len(line) <= 100:
        return tabs + line
    rows = ['']
    for item in items:
        if rows[-1] and 4 * (indent + 1) + len(rows[-1]) + len(item) + 2 > 100:
            rows.append('')
        rows[-1] += f'{item}, '
    return '\n'.join([f'{tabs}{decl} = {{'] + [f'{tabs}\t{row.rstrip()}' for row in rows]
                     + [f'{tabs}}};'])


def _kp_lines(lines):
    size = max(lines) + 1 if lines else 0
    values = []
    for i in range(size):
        pin = lines.get(i)
        values.append('FW89_KP_PIN_NONE' if pin is None else
                      'FW89_KP_PIN_GND' if pin == KP_GND else str(pin))
    return values


def _region(board, kind):
    return next(r for r in board.regions if r.kind == kind)


def _apps(board):
    return sorted((r for r in board.regions if r.kind == 'apps'), key=lambda r: r.start)


def board_h(image, root, *, diagnostic=False):
    first = image.boards[0]
    header = [f' *   {s}' for b in image.boards for s in _sources(b, root)]
    parts = [
        '/* SPDX-License-Identifier: MIT */',
        f'/* Generated by tools/boardgen for the image {image.name} (boards/images.toml) from:',
        *header,
        ' * Do not edit. */',
        '#pragma once',
        '',
        '#include <stdbool.h>',
        '#include <stdint.h>',
        '',
        '/* The image (D84): what every board in it shares. The board itself is chosen at start',
        ' * (hal/src/board) and read through fw89_board(). */',
        _defines([
            ('FW89_IMAGE_ID', f'"{image.name}"'),
            ('FW89_IMAGE_BOARDS', str(len(image.boards))),
            (f'FW89_BOARD_CPU_{first.cpu.upper()}', '1'),
            ('FW89_BOARD_CPU_NAME', f'"{first.cpu.upper()}"'),
            ('FW89_BOARD_RAM_SIZE', f'0x{first.ram_size:08X}u'),
            ('FW89_BOARD_PANEL_WIDTH', str(first.panel['width']), 'the screen size class'),
            ('FW89_BOARD_PANEL_HEIGHT', str(first.panel['height'])),
            (f'FW89_BOARD_BACKLIGHT_{first.panel["backlight"].upper()}', '1'),
            (f'FW89_BOARD_PMIC_{first.pmic["type"].upper()}', '1'),
            ('FW89_BOARD_PMIC_I2C_ADDR', f'0x{first.pmic["addr"]:02X}'),
        ]),
        '',
        '/* The phones FW89 knows (boards/images.toml), and which this image carries: code for',
        ' * one phone only is left out of the others\' images */',
        _enum('fw89_phone', [(f'FW89_PHONE_{n.upper()}', v) for n, v in image.phones.items()]),
        _defines([(f'FW89_IMAGE_HAS_{n.upper()}', str(int(n in [b.name for b in image.boards])))
                  for n in image.phones]
                 + [('FW89_IMAGE_HAS_W2182', str(int(any(getattr(b, 'w2182', False) for b in image.boards))),
                     'the display and camera bridge')]),
        '',
        '/* Panel drivers */',
        _enum('fw89_panel', [(f'FW89_PANEL_{n.upper()}', v) for n, v in PANELS.items()]),
        '',
        '/* The backlight\'s VBOOST switch and interlock (doc/hw/backlight.md) */',
        _enum('fw89_light_boost', [(f'FW89_LIGHT_BOOST_{n.upper()}', v)
                                   for n, v in LIGHT_BOOSTS.items()]),
        _enum('fw89_light_torch', [(f'FW89_LIGHT_TORCH_{n.upper()}', v)
                                   for n, v in LIGHT_TORCHES.items()]),
        _enum('fw89_light_interlock', [(f'FW89_LIGHT_INTERLOCK_{n.upper()}', v)
                                       for n, v in LIGHT_INTERLOCKS.items()]),
        *(['/* The stock\'s deep-sleep routine (doc/hw/sgold-sleep.md) */',
           _enum('fw89_sleep_order', [(f'FW89_SLEEP_ORDER_{n}', v) for v, n in enumerate('ABC')])]
          if diagnostic else []),
        '',
        '/* The Bluetooth controller (doc/hw/bluetooth-stock.md) */',
        _enum('fw89_bt', [('FW89_BT_NONE', 0), ('FW89_BT_BRF6150', 1), ('FW89_BT_BLUEMOON', 2)]),
        '',
        '/* GPIOs: CPU pin numbers by the bsp boards\' names (the same pin on every board that',
        ' * names it; fw89_board_has_gpio() says whether the current board does) */',
        _defines([(f'FW89_GPIO_{n}', str(pin)) for n, pin in image.gpios.items()]),
        '',
        '/* Keys: codes are the same on every board */',
        _enum('fw89_key', [('FW89_KEY_NONE', 0)]
              + [(f'FW89_KEY_{n}', i) for i, n in enumerate(KEY_NAMES, 1)]
              + [('FW89_KEY_COUNT', len(KEY_NAMES) + 1)]),
        '',
        '/* Key roles (architecture section 6, D20): indexes of fw89_board()->role */',
        _enum('fw89_role', [(f'FW89_ROLE_{r.upper()}', i) for i, r in enumerate(ROLES)]
              + [('FW89_ROLE_COUNT', len(ROLES))]),
        '',
        '/* Key matrix: a key connects matrix line out to line in (the bsp\'s [out, in]); the',
        ' * line tables give the CPU pin of each line */',
        _defines([
            ('FW89_KP_PIN_NONE', f'0x{KP_PIN_NONE:02X}', 'no such line'),
            ('FW89_KP_PIN_GND', f'0x{KP_PIN_GND:02X}', 'the line is tied to ground'),
        ]),
        '',
        'struct fw89_board_key {',
        '\tuint8_t key; /* enum fw89_key */',
        '\tuint8_t out;',
        '\tuint8_t in;',
        '};',
        '',
        '/* ADC channels (the bsp\'s [analog] M_<channel>). A divider is',
        ' * input -[r1]- ADC -[r2]- GND. value is the bsp\'s (emulated) value: ohm for a resistor,',
        ' * mV at the input for a divider or a voltage. */',
        _enum('fw89_adc_type', [(ADC_ENUM[n], v) for n, v in ADC_TYPES.items()]),
        '',
        'struct fw89_board_adc {',
        '\tuint8_t channel;',
        '\tuint8_t type; /* enum fw89_adc_type */',
        '\tuint32_t r1;',
        '\tuint32_t r2;',
        '\tuint32_t value;',
        '};',
        '',
        '/* Battery gauge (doc/hw/battery.md facts 15-19): the idle curve from mV to used capacity',
        ' * in per mille, rising in mV; the battery is empty at the cut-off. */',
        'struct power_battery_point;',
        '',
        '/* Flash map (FW89\'s own, D8); region ids as in the image header (tools/fw89img/README.md).',
        ' * The image is linked for these, the same on every board in it; the rest of the map is',
        ' * the board\'s. APPS_SPANS: the apps regions {start, size} in address order',
        ' * (D111); with APPS_AFTER_IMAGE the image may run past fw and the apps area starts',
        ' * after its end. */',
        _defines([
            ('FW89_FLASH_BASE', f'0x{first.flash["base"]:08X}u'),
            ('FW89_FLASH_SIZE', f'0x{first.flash["size"]:08X}u'),
        ] + ([] if diagnostic else [
            ('FW89_FLASH_APPS_MIN', f'0x{first.flash["apps_min"]:08X}u',
             'the lowest place /data may start (D154)'),
            ('FW89_FLASH_DATA_MIN_START',
             f'0x{min(_region(b, "data").start for b in image.boards):08X}u',
             'the lowest data region of the boards'),
        ] + [
            row for kind in SHARED_KINDS if kind != 'apps' for r in [_region(first, kind)]
            for row in ((f'FW89_FLASH_{kind.upper()}_START', f'0x{r.start:08X}u'),
                        (f'FW89_FLASH_{kind.upper()}_SIZE', f'0x{r.size:08X}u'))
        ] + [
            ('FW89_FLASH_APPS_COUNT', str(len(_apps(first)))),
            ('FW89_FLASH_APPS_SPANS',
             '{' + ', '.join(f'{{0x{r.start:08X}u, 0x{r.size:08X}u}}' for r in _apps(first)) + '}'),
        ] + ([('FW89_FLASH_APPS_AFTER_IMAGE', '1')]
             if first.flash['image_into_apps'] else []))),
        '',
        'struct fw89_board_region {',
        '\tconst char *name;',
        '\tuint8_t id;',
        '\tuint8_t kept;',
        '\tuint32_t start;',
        '\tuint32_t size;',
        '};',
        '',
        '/* How the stock wakes the display bridge for the memory card, by register',
        ' * (doc/hw/sgold-s66-card.md facts 6-8 and 49). Waits in the stock\'s ticks: with the PLL',
        ' * starting, and once it runs. */',
        'struct fw89_card_bridge {',
        '\tuint16_t clock_khz;    /* the system clock the card\'s clock is divided from */',
        '\tuint16_t pll;          /* 000E */',
        '\tuint16_t first_config; /* 0014 at the first wake, 0: only bit 0 is cleared */',
        '\tuint16_t reg_0100, reg_0110;',
        '\tbool bit_0180;         /* 0180 bit 11 */',
        '\tuint8_t dif_br;',
        '\tuint8_t first_ticks[2], wake_ticks[2];',
        '};',
        '',
        '/* The stock firmware\'s FFS volumes: what a RAM boot mounts, and the only flash it writes */',
        'struct fw89_board_stock_ffs {',
        '\tconst char *name;  /* in the blocks\' headers */',
        '\tconst char *mount;',
        '\tuint8_t sgold2;    /* the block layout: 0 ELKA, 1 SGOLD2 */',
        '\tuint32_t start;    /* CPU address */',
        '\tuint32_t size;',
        '\tuint32_t ids;      /* the ids the phone\'s index holds */',
        '\tuint16_t records;  /* index room for each block, 0: by size */',
        '\tuint16_t first;    /* the block the phone\'s table lists first */',
        '\tuint16_t chunk;    /* piece size */',
        '};',
        '',
        '/* What the stock firmware writes to the PMIC that depends on its type, the identification\'s',
        ' * model and vendor bits (doc/hw/pmic.md facts 16, 24-36; boards/<board>.toml [pmic]) */',
        'struct fw89_board_pmic_stock {',
        '\tuint8_t types;             /* bit n: stock type n; 0: an identification it doesn\'t know */',
        '\tuint8_t supplies_card_off; /* SUPPLY_ENABLE_1 with the SIM\'s supply off: start, switch-off */',
        '\tuint8_t supplies_card_on;  /* ... and on */',
        '\tuint8_t light_idle;        /* LIGHT_CONTROL, backlight boost off */',
        '\tuint8_t light_boost;       /* LIGHT_CONTROL, boost on */',
        '\tuint8_t rf_voltage[2];     /* RF_VOLTAGE with VRF1, then with VRF2, at the radio\'s start */',
        '\tuint8_t switch_mux_5_mask; /* what SWITCH_MUX_5 keeps of a value */',
        '\tuint8_t start_count;       /* registers written at start, in this order */',
        f'\tuint8_t start[{PMIC_START_MAX}][2];',
        '};',
        '',
        '/* Detection (D84, boards/<board>.toml [detect]): a flash die as the stock\'s ID probe',
        ' * finds it on CS0, CS2 and CS3 (doc/hw/nor-flash.md fact 22) */',
        _defines([('FW89_BOARD_FLASH_CS', '3', 'CS0, CS2, CS3'),
                  ('FW89_BOARD_GPIO_WORDS', str(GPIO_WORDS))]),
        '',
        'struct fw89_board_die {',
        '\tuint16_t vendor;',
        '\tuint16_t device;',
        '\tuint8_t size_log2; /* CFI device size, log2 bytes; 0: no die answers */',
        '\tuint8_t any_id;    /* 1: any vendor and device of that size */',
        '};',
        '',
        'struct fw89_board_dies {',
        '\tstruct fw89_board_die cs[FW89_BOARD_FLASH_CS];',
        '};',
        '',
        '/* One phone */',
        'struct fw89_board {',
        '\tconst char *name; /* boards/<name>.toml */',
        '\tconst char *bsp;',
        '\tconst char *model; /* the bsp board\'s, "S75" */',
        '\tuint8_t phone;    /* enum fw89_phone */',
        '',
        '\t/* Detection: SCU_CHIPID\'s CHIPD field, 400 + HW_DET_MOB_TYPE4..1 (the SGOLD2\'s',
        '\t * numbering), the bootcore, and the accepted flash packages */',
        '\tuint16_t chip;',
        '\tuint16_t hardware_id;',
        *(['\tuint32_t ram_size;'] if diagnostic else []),
        '\tconst char *bootcore;',
        '\tuint16_t bootcore_version;',
        '\tuint8_t die_sets;',
        '\tconst struct fw89_board_dies *dies;',
        '',
        '\t/* Panel (the bsp\'s LCD0) */',
        '\tuint8_t panel; /* enum fw89_panel */',
        '\tconst char *panel_name;',
        '\tuint16_t panel_rotation; /* degrees */',
        '',
        '\tuint8_t pmic_revision;',
        '',
        '\t/* Backlight (doc/hw/backlight.md): how VBOOST is switched, what must hold first, the',
        '\t * pins on VBOOST put in output low before it starts */',
        '\tuint8_t light_boost;     /* enum fw89_light_boost */',
        '\tuint8_t light_torch; /* enum fw89_light_torch */',
        '\tuint8_t light_interlock; /* enum fw89_light_interlock */',
        '\tuint8_t light_rest_lows;',
        '\tconst uint8_t *light_rest_low;',
        *(['\tuint8_t light_level;     /* the stock\'s start-up PWM level */',
           '\tuint8_t sleep_order;     /* enum fw89_sleep_order */'] if diagnostic else []),
        *(['',
           '\t/* SGOLD display path (tools/boardgen/r65_display.py): the bridge (enum fw89_bridge),',
           '\t * and whether the stock starts it in 16-bit mode; the panel found at start and its size',
           '\t * are hal_sgold_panel() */',
           '\tuint8_t bridge;',
           '\tbool bridge_wide;',
           '',
           '\t/* The PMIC\'s way to the loudspeaker (enum fw89_speaker_route) and register 50 at each of the',
           '\t * stock\'s volume steps, the loudest last */',
           '\tuint8_t speaker_route, speaker_steps;',
           '\tconst uint8_t *speaker_gain;',
           '\t/* The DSP\'s part: command 28\'s level, the limiters in the chain, and FW89\'s filter for this',
           '\t * phone at 16 and 32 kHz (NULL: the S66\'s) */',
           '\tuint8_t speaker_limiters;',
           '\tuint16_t speaker_level;',
           '\tconst uint16_t (*speaker_filter)[10];',
           '\t/* The recorder\'s way from the microphone (doc/hw/sgold-board-facts.md fact 38): register 4A,',
           '\t * words of commands 2C and 25, the chain\'s gains (types 13, 15, 16; 0: none), its gate, and',
           '\t * FW89\'s filter for this phone (NULL: the S66\'s) */',
           '\tuint8_t mic_gain;',
           '\tuint16_t mic_front[2], mic_clock, mic_levels[3], mic_gate[3];',
           '\tconst uint16_t *mic_filter;',
           '\t/* What the stock takes of EELITE block 0x42 for command 29: each word\'s minimum and maximum */',
           '\tuint16_t audio_scale[4];'] if diagnostic else []),
        '',
        '\t/* SGOLD, whose boards have no regions: the stock\'s EEPROM partitions, read only, 0x20000 and',
        '\t * 0x40000 bytes; 0: not known */',
        '\tuint32_t eelite, eefull;',
        '\t/* SGOLD: the Hitachi transceiver this phone may have is the HD155165BP, not the HD155155',
        '\t * (doc/hw/gsm-l1-sgold.md, "The phones\' stocks") */',
        '\tbool rf_hd155165;',
        '\t/* SGOLD: its stock takes the dummy bits in front of a burst from the transceiver\'s driver',
        '\t * (the same document, "The dummy bits") */',
        '\tbool rf_dummy_by_driver;',
        '\tbool pmic_vrf3_pin;      /* VRF3 at 2.7 V, switched by its pin, as in the stock */',
        '\tbool pmic_simb_on;       /* SUPPLY_ENABLE_1 bit 5 stays on, as in the stock */',
        '',
        '\t/* The panel and the camera are behind a W2182 (doc/hw/w2182.md) */',
        '\tbool w2182;',
        '\t/* The sleep also ends at the external wake-up line (doc/hw/clocks.md fact 34) */',
        '\tbool wake_external;',
        '\t/* USB leaves phase 4 at 96 MHz and halves only CLK48M (doc/hw/usb.md) */',
        '\tbool usb_clk48m_div2;',
        '\t/* The S75\'s transmitter and receiver supply (doc/hw/gsm-l1.md, hal/src/rf/rf.c) */',
        '\tbool radio_s75;',
        '',
        '\t/* DSP: mask ROM, personality, the stock stream\'s address (read in place by RAM boot;',
        '\t * 0: none) and its accepted SHA-256 values */',
        '\tuint16_t dsp_rom;',
        '\tconst char *dsp_personality;',
        '\tuint32_t dsp_stream_addr;',
        '\tuint8_t dsp_stream_hashes;',
        '\tconst uint8_t (*dsp_stream_sha256)[32];',
        '',
        '\t/* The stock audio-routing script (doc/hw/audio-scripts.md, D85): its address in the',
        '\t * stock firmware (where RAM boot looks first; 0: none), the accepted SHA-256 values and',
        '\t * each one\'s length in 16-bit words */',
        '\tuint32_t audio_script_addr;',
        '\tuint8_t audio_script_hashes;',
        '\tconst uint8_t (*audio_script_sha256)[32];',
        '\tconst uint16_t *audio_script_words;',
        '',
        '\t/* The CPU pins the bsp board names: bit n % 32 of gpio[n / 32] */',
        '\tuint32_t gpio[FW89_BOARD_GPIO_WORDS];',
        '',
        '\t/* Keys: the role\'s key (enum fw89_key; FW89_KEY_NONE where there is none), the',
        '\t * matrix, END (the bsp\'s END_KEY, its CPU pin and key-switch level), the slider */',
        '\tuint8_t role[FW89_ROLE_COUNT];',
        '\t/* What Settings calls a role\'s key: the string keys.key.<name> (NULL: no such key), and',
        '\t * the roles whose key does nothing until the user gives it an action (1 << role) */',
        '\tconst char *key_name[FW89_ROLE_COUNT];',
        '\tuint32_t key_unset;',
        '\tuint8_t kp_outs, kp_ins, key_count;',
        '\tconst uint8_t *kp_out;',
        '\tconst uint8_t *kp_in;',
        '\tconst struct fw89_board_key *keys;',
        '\tuint8_t end_key, end_gpio, end_level;',
        '\tuint8_t slider_gpios;',
        '\tconst uint8_t *slider_gpio;',
        '\tconst uint16_t *level_mv; /* SGOLD: services/powerd/src/sgold_gauge.h, NULL for the S66\'s */',
        '\tuint16_t slider_debounce_ms;',
        '\tuint16_t panel_refresh_ms; /* SGOLD: how often the panel gets its registers again */',
        '\tuint16_t panel_rest_ms; /* SGOLD: light off to the panel\'s reduced mode, platform/display.h */',
        '\tbool slider; /* over the number keys; the SK65\'s switches are its keyboard\'s */',
        '',
        '\t/* Memory card detect (doc/hw/mmci.md fact 13): MMC_CD level with a card, and whether',
        '\t * the level is valid only while MMC_VCC_EN powers the card. Logging and power policy',
        '\t * only: presence is decided by probing the card (D25). */',
        '\tbool has_card;',
        '\tbool card_cd_active_high;',
        '\tbool card_cd_needs_power;',
        '\t/* A slot that takes MMC only, identified with the stock\'s MMC sequence',
        '\t * (doc/hw/sgold-s66-card.md fact 32): the S66 */',
        '\tbool card_mmc_only;',
        '\t/* The display bridge that carries the card; NULL: the MMCI does */',
        '\tconst struct fw89_card_bridge *card_bridge;',
        '',
        '\tuint8_t bluetooth; /* enum fw89_bt */',
        '\t/* The BlueMoon has this long to wake, and FF 0D 00 doesn\'t say that it has',
        '\t * (doc/hw/bluetooth-stock.md, "BlueMoon sleep", 7 and 8) */',
        '\tuint32_t bluetooth_wake_us;',
        '\tbool bluetooth_wake_flag;',
        '\t/* The stock sends the BlueMoon FC22 and FC24 ("BlueMoon start", 16) */',
        '\tbool bluetooth_fc22;',
        '',
        '\tuint8_t adc_count;',
        '\tuint8_t adc_battery; /* the battery\'s channel */',
        '\tconst struct fw89_board_adc *adc;',
        '',
        '\tuint8_t battery_points;',
        '\tuint16_t battery_cutoff_mv;',
        '\tuint16_t battery_cutoff_floor_mv; /* empty at any load */',
        '\tuint16_t battery_start_min_mv;     /* a normal start needs more */',
        '\t/* The cut-offs\' adapting to transmit bursts, by band 900/850, 1800, 1900;',
        '\t * loaded_mv 0: none. */',
        '\tstruct {',
        '\t\tuint16_t loaded_mv, loaded_max_mv, idle_min_mv, idle_max_mv;',
        '\t\tuint16_t drop[3][6], drop_low[3], drop_max[3];',
        '\t} battery_adapt;',
        '\tconst struct power_battery_point *battery_curve;',
        '',
        '\t/* Charging as the stock does it (doc/hw/charging.md, D98): enabled once that stock is',
        '\t * decoded; how it writes CHARGE_CONTROL for a current code: the clear, then the set, or',
        '\t * the whole value once (facts 48, 66). */',
        '\tbool charge_enabled;',
        '\tbool charge_single_write;',
        '\tuint8_t charge_pulse_ms; /* SGOLD: the battery row\'s pulse (doc/hw/sgold-s66-charging.md) */',
        '\tbool charge_s65_regulator; /* SGOLD: the S65\'s regulator, else the S66\'s */',
        '',
        '\t/* The flash map: erase block, map version, the data region, every region */',
        '\tuint32_t flash_block;',
        '\tuint16_t flash_map_version;',
        '\tuint32_t data_start; /* the usual place; platform/flashmap finds the phone\'s (D154) */',
        '\tuint32_t data_size;',
        '\tuint32_t apps_min; /* where the apps area may end and the data region start */',
        '\tuint32_t apps_max;',
        '\tuint8_t region_count;',
        '\tconst struct fw89_board_region *regions;',
        '\tuint8_t stock_ffs_count;',
        '\tconst struct fw89_board_stock_ffs *stock_ffs;',
        '\t/* The stock\'s EXIT region, the crash log (siesexit; size 0: none), its stream in the',
        '\t * A halves (EL71 family) or contiguous. The SGOLD\'s place: fw89_sgold_maps */',
        '\tuint32_t exit_start;',
        '\tuint32_t exit_size;',
        '\tbool exit_ahalf;',
        '\tuint8_t exit_version; /* of the stock\'s exit records */',
        '\t/* The stock\'s PMIC values per type, the unknown identification\'s last */',
        '\tuint8_t pmic_stock_count;',
        '\tconst struct fw89_board_pmic_stock *pmic_stock;',
        '};',
        '',
        'extern const struct fw89_board fw89_boards[FW89_IMAGE_BOARDS];',
        '',
        '/* The board this phone is: set once by the detection at start, before .data and .bss',
        ' * exist; host builds read the first board until something sets another. */',
        'const struct fw89_board *fw89_board(void);',
        'void fw89_board_set(const struct fw89_board *board);',
        '',
        'static inline bool fw89_board_is(enum fw89_phone phone) {',
        '\treturn fw89_board()->phone == phone;',
        '}',
        '',
        'static inline bool fw89_board_has_gpio(unsigned int pin) {',
        '\treturn pin < 32 * FW89_BOARD_GPIO_WORDS && ((fw89_board()->gpio[pin / 32] >> (pin % 32)) & 1);',
        '}',
        '',
    ]
    return '\n'.join(parts)


def r65_descriptor(board, card=False):
    """The R65 diagnostic has no persistent storage regions. card: the S66's slot behind the
    S1D13716 (doc/hw/sgold-s66-card.md), detect low with a card."""
    n = board.name
    panel = board.panel['type']
    sk65 = n == 'sk65'
    dies = 'sk65_dies' if sk65 else 'r65_dies'
    roles = {'SOFT_LEFT': 'SOFT_LEFT', 'SOFT_RIGHT': 'SOFT_RIGHT', 'END': 'END_CALL',
             'SEND': 'SEND', 'APP_SWITCHER': 'BROWSER', 'VOLUME_UP': 'VOLUME_UP',
             'VOLUME_DOWN': 'VOLUME_DOWN', 'CAMERA': 'CAMERA', 'PLAY_PAUSE': 'PLAY_PAUSE'}
    roles.update({d: 'NAV_' + d for d in ('CENTER', 'UP', 'DOWN', 'LEFT', 'RIGHT')})
    present = {k for k, _, _ in board.keys} | {'END_CALL'}
    # The CX75, M75 and CF75 have the volume keys where their stock's codes say play and camera
    # (R65_SIDE_KEYS); the SL65's Voice memo key, by its side, has no other phone's role.
    if n in R65_SIDE_KEYS:
        roles.update(VOLUME_UP=R65_SIDE_KEYS[n][4, 10], VOLUME_DOWN=R65_SIDE_KEYS[n][3, 10])
        del roles['CAMERA'], roles['PLAY_PAUSE']
    labels = {r.upper(): name for r, name in KEY_LABELS.items()}
    if n == 'sl65':
        roles['MUSIC'], labels['MUSIC'] = 'PTT', 'voice_memo'
    unset = '1u << FW89_ROLE_MUSIC' if n == 'sl65' else '0'
    return [
        f'    {{.name = "{n}", .model = "{board.model}", .phone = FW89_PHONE_{n.upper()},',
        f'     .ram_size = {board.ram_size}u, .chip = 0x1a00, .hardware_id = {board.hwid}, .bootcore = "BC65",',
        f'     .bootcore_version = {board.version:#06x}, .dies = {dies}, .die_sets = 1,',
        f'     .bridge = FW89_BRIDGE_{(board.bridge or "none").upper()}, '
        f'.bridge_wide = {str(board.bridge_wide).lower()},',
        f'     .speaker_route = FW89_SPEAKER_{board.speaker_route.upper()}, '
        f'.speaker_steps = {len(board.speaker_steps)}, .speaker_gain = {n}_speaker_gain,',
        f'     .speaker_level = {board.speaker_level:#06x}, .speaker_limiters = {board.speaker_limiters},',
        *([f'     .speaker_filter = {n}_speaker_filter,'] if board.speaker_filter[0] else []),
        f'     .mic_gain = {board.mic["gain"]}, .mic_front = {_words(board.mic["front"])}, '
        f'.mic_clock = {board.mic["clock"]:#06x},',
        f'     .mic_levels = {_words(board.mic["levels"])}, .mic_gate = {_words(board.mic["gate"])},',
        *([f'     .mic_filter = {n}_mic_filter,'] if board.mic_filter else []),
        *([f'     .level_mv = {n}_level_mv,'] if board.level_mv else []),
        *([f'     .panel_refresh_ms = {board.panel_refresh_ms},'] if board.panel_refresh_ms else []),
        *([f'     .panel_rest_ms = {board.panel_rest_ms},'] if board.panel_rest_ms else []),
        f'     .audio_scale = {_words(board.audio_scale)},',
        f'     .dsp_stream_hashes = {len(board.dsp["sha256"])}, .dsp_stream_sha256 = {n}_dsp_sha256,',
        f'     .gpio = {_gpio_words(board)},',
        f'     .eelite = {board.eelite:#010x}u, .eefull = {board.eefull:#010x}u, .exit_version = 3,',
        f'     .rf_hd155165 = {str(board.rf_hd155165).lower()},',
        f'     .rf_dummy_by_driver = {str(board.rf_dummy_by_driver).lower()},',
        f'     .pmic_vrf3_pin = {str(board.pmic_vrf3_pin).lower()},',
        f'     .pmic_simb_on = {str(board.pmic_simb_on).lower()},',
        f'     .light_boost = FW89_LIGHT_BOOST_{board.light_boost.upper()}, '
        f'.light_level = {board.light_level:#04x},',
        f'     .sleep_order = FW89_SLEEP_ORDER_{board.sleep_order.upper()},',
        f'     .panel = FW89_PANEL_{panel.upper()}, .panel_name = "{panel}",',
        f'     .keys = {n}_keys, .key_count = sizeof({n}_keys) / sizeof({n}_keys[0]),',
        *(['     .slider_gpio = sk65_slider, .slider_gpios = 2, .slider_debounce_ms = 97,'] if sk65 else [
            f'     .kp_out = {n}_kp_out, .kp_outs = sizeof({n}_kp_out),',
            f'     .kp_in = {n}_kp_in, .kp_ins = sizeof({n}_kp_in),']),
        *([f'     .slider_gpio = {n}_slider, .slider_gpios = {len(board.slider)}, .slider = true,']
          if board.slider else []),
        *([f'     .has_card = true, .card_cd_active_high = false, .card_mmc_only = true,',
           f'     .card_bridge = &{n}_card_bridge,'] if card else []),
        *([f'     .bluetooth = FW89_BT_BLUEMOON, .bluetooth_wake_us = {R65_BLUEMOON[n][0]}, '
           f'.bluetooth_wake_flag = {"true" if R65_BLUEMOON[n][1] else "false"}, '
           f'.bluetooth_fc22 = {"true" if n != "s66" else "false"},'] if n in R65_BLUEMOON else []),
        *([f'     .adc_battery = 1, .charge_enabled = true, .charge_single_write = true, '
           f'.charge_pulse_ms = {board.charge_pulse_ms}, '
           f'.charge_s65_regulator = {"true" if board.charge_s65 else "false"},'] if board.charge_pulse_ms else []),
        '     .end_gpio = 1, .end_key = FW89_KEY_END_CALL, .role = {',
        *(f'        [FW89_ROLE_{role}] = FW89_KEY_{key},'
          for role, key in roles.items() if key in present),
        '    }, .key_name = {',
        *(f'        [FW89_ROLE_{role}] = "{labels[role]}",'
          for role, key in roles.items() if key in present and role in labels),
        f'    }}, .key_unset = {unset}}},',
    ]


def r65_card_bridge(n):
    """Board n's struct fw89_card_bridge."""
    khz, pll, config, r100, r110, bit, br, first, wake = R65_CARD_BRIDGE[n]
    return [f'static const struct fw89_card_bridge {n}_card_bridge = {{',
            f'\t.clock_khz = {khz}, .pll = {pll:#06x}, .first_config = {config:#06x},',
            f'\t.reg_0100 = {r100:#06x}, .reg_0110 = {r110:#06x}, .bit_0180 = {str(bit).lower()},',
            f'\t.dif_br = {br}, .first_ticks = {{{first[0]}, {first[1]}}}, '
            f'.wake_ticks = {{{wake[0]}, {wake[1]}}},', '};']


def sgold_header(maps, versions):
    """The SGOLD image's declarations beside the descriptors (tools/boardgen/boardgen.py)."""
    return '\n'.join([
        '',
        '/* SGOLD display bridges (doc/hw/sgold-r65-peripherals.md, sgold-sirius.md) */',
        _enum('fw89_speaker_route', [('FW89_SPEAKER_NONE', 0), ('FW89_SPEAKER_MONO', 1),
                                     ('FW89_SPEAKER_MIXED', 2), ('FW89_SPEAKER_SIRIUS', 3)]),
        _enum('fw89_bridge', [('FW89_BRIDGE_NONE', 0), ('FW89_BRIDGE_S1D13716', 1),
                              ('FW89_BRIDGE_S1D13732', 2)]),
        '',
        '/* The stocks\' FFS volume maps (doc/hw/sgold-ffs.md, tools/re/stock_volumes.py): CPU',
        ' * addresses, end excluded, in the stock\'s block order. A phone\'s volumes are the map',
        ' * whose every block carries its volume\'s name. */',
        _defines([('FW89_SGOLD_MAPS', str(maps)), ('FW89_SGOLD_MAP_VOLUMES', '3'),
                  ('FW89_SGOLD_MAP_RUNS', '3'), ('FW89_SGOLD_MAP_APPS', '3'),
                  ('FW89_SGOLD_MAP_DISK', '5'),
                  ('FW89_SGOLD_BOOTCORE_VERSIONS', str(versions))]),
        'struct fw89_sgold_volume {',
        '\tconst char *name;',
        '\tuint8_t runs;',
        '\tuint16_t chunk; /* piece size, the configuration record\'s */',
        '\tuint16_t ids;   /* the ids the stock\'s index holds */',
        '\tstruct {',
        '\t\tuint32_t start, end;',
        '\t} run[FW89_SGOLD_MAP_RUNS];',
        '};',
        '/* apps: the apps area (D111), in address order; a start of 0 is the erase block after',
        ' * the image\'s end. disk: FW89\'s own disk (D116), in address order. exit: the stock\'s EXIT',
        ' * region, the crash log (D101). */',
        'struct fw89_sgold_run {',
        '\tuint32_t start, end;',
        '};',
        'struct fw89_sgold_map {',
        '\tconst char *name;',
        '\tstruct fw89_sgold_volume volume[FW89_SGOLD_MAP_VOLUMES];',
        '\tuint8_t apps_runs;',
        '\tstruct {',
        '\t\tuint32_t start, end;',
        '\t} apps[FW89_SGOLD_MAP_APPS];',
        '\tuint8_t disk_runs;',
        '\tstruct fw89_sgold_run disk[FW89_SGOLD_MAP_DISK];',
        '\tstruct fw89_sgold_run exit;',
        '};',
        'extern const struct fw89_sgold_map fw89_sgold_maps[FW89_SGOLD_MAPS];',
        '/* The board a phone that matches none starts from, when no board has its model or type */',
        'extern const uint8_t fw89_sgold_generic_template;',
        'extern const uint16_t fw89_sgold_bootcore_versions[FW89_SGOLD_BOOTCORE_VERSIONS];',
        '',
    ])


def sgold_maps(maps, base, chunks, ids, apps, disk, exits):
    """The volume maps' table: FFS, FFS_B, FFS_C of each, with their piece sizes (default 1024) and
    ids, the map's apps area, FW89's own disk and the stock's EXIT."""
    lines = ['const struct fw89_sgold_map fw89_sgold_maps[FW89_SGOLD_MAPS] = {']
    for name, m in maps.items():
        lines.append(f'    {{"{name}", {{')
        for vol in ('FFS', 'FFS_B', 'FFS_C'):
            runs = m[vol]
            if len(runs) > 3:
                raise ValueError(f'map {name}: {vol} has more than 3 runs')
            text = ', '.join(f'{{{base + a:#010x}u, {base + e:#010x}u}}' for a, e in runs)
            chunk = chunks.get(name, {}).get(vol, 1024)
            lines.append(f'        {{"{vol}", {len(runs)}, {chunk}, {ids[vol]:#06x}, {{{text}}}}},')
        spans = apps[name]
        if len(spans) > 3:
            raise ValueError(f'map {name}: more than 3 apps runs')
        text = ', '.join(f'{{{0 if a is None else base + a:#010x}u, {base + e:#010x}u}}' for a, e in spans)
        runs = disk[name]
        if len(runs) > 5:
            raise ValueError(f'map {name}: more than 5 disk runs')
        own = ', '.join(f'{{{base + a:#010x}u, {base + e:#010x}u}}' for a, e in runs)
        start, end = exits[name]
        lines.append(f'    }}, {len(spans)}, {{{text}}}, {len(runs)}, {{{own}}}, '
                     f'{{{base + start:#010x}u, {base + end:#010x}u}}}},')
    lines += ['};', '']
    return lines


def keypad_tables(board, p):
    """The static tables of one board's descriptor, named p_*."""
    lines = [
        _array(f'static const uint8_t {p}_kp_out[]', _kp_lines(board.kp_out)),
        _array(f'static const uint8_t {p}_kp_in[]', _kp_lines(board.kp_in)),
        '',
        f'static const struct fw89_board_key {p}_keys[] = {{',
    ]
    width = max(len(name) for name, _, _ in board.keys)
    lines += [f'\t{{FW89_KEY_{name},{" " * (width - len(name))} {out}, {in_}}},'
              for name, out, in_ in board.keys]
    lines += ['};', '']
    return lines


def _gpio_words(board):
    gpio = [0] * GPIO_WORDS
    for pin in board.gpios.values():
        gpio[pin // 32] |= 1 << (pin % 32)
    return '{' + ', '.join(f'0x{w:08X}u' for w in gpio) + '}'


def _words(values):
    return '{' + ', '.join(f'{v:#06x}' for v in values) + '}'


def _dsp_hashes(board, p):
    if not board.dsp['sha256']:
        return []
    lines = [f'static const uint8_t {p}_dsp_sha256[][32] = {{']
    for digest in board.dsp['sha256']:
        hexes = [f'0x{b:02x}' for b in bytes.fromhex(digest)]
        lines += ['\t{', *[f'\t\t{", ".join(hexes[i:i + 8])},' for i in range(0, 32, 8)],
                  '\t},']
    return lines + ['};', '']


def speaker_tables(board, p):
    """An SGOLD board's register 50 by volume step, FW89's filters for its sound, if it has any, and
    its stock's DSP stream."""
    lines = _dsp_hashes(board, p) + [_array(f'static const uint8_t {p}_speaker_gain[]', [f'{v:#04x}' for v in board.speaker_steps])]
    if board.level_mv:
        lines.append(_array(f'static const uint16_t {p}_level_mv[29]', [str(v) for v in board.level_mv]))
    if board.speaker_filter[0]:
        lines += [f'static const uint16_t {p}_speaker_filter[2][10] = {{',
                  *(f'\t{{{", ".join(f"{w:#06x}" for w in words)}}},' for words in board.speaker_filter), '};']
    if board.mic_filter:
        lines.append(_array(f'static const uint16_t {p}_mic_filter[10]', [f'{w:#06x}' for w in board.mic_filter]))
    return lines + ['']


def _board_tables(image, board, p):
    lines = keypad_tables(board, p)
    if board.slider:
        names = [f'FW89_GPIO_{n}' if n in image.gpios else str(pin) for n, pin in board.slider]
        lines += [_array(f'static const uint8_t {p}_slider[]', names), '']
    if board.light['rest_low']:
        names = [f'FW89_GPIO_{n}' if n in image.gpios else str(pin)
                 for n, pin in board.light['rest_low']]
        lines += [_array(f'static const uint8_t {p}_light_rest_low[]', names), '']
    lines.append(f'static const struct fw89_board_adc {p}_adc[] = {{')
    lines += [f'\t{{{ch}, {ADC_ENUM[kind]}, {r1}, {r2}, {value}}},'
              for ch, kind, r1, r2, value in board.adc]
    lines += ['};', '', _array(f'static const struct power_battery_point {p}_battery[]',
                               [f'{{{mv}, {used}}}' for mv, used in board.battery['curve']])]
    lines += ['', f'static const struct fw89_board_region {p}_regions[] = {{']
    lines += [f'\t{{"{r.name}", 0x{r.id:02X}, {int(r.kind == "kept")}, 0x{r.start:08X}u, '
              f'0x{r.size:08X}u}},' for r in board.regions]
    lines += ['};', '', f'static const struct fw89_board_stock_ffs {p}_stock_ffs[] = {{']
    lines += [f'\t{{"{v["name"]}", "{v["mount"]}", {int(v["layout"] == "sgold2")}, '
              f'0x{v["start"]:08X}u, 0x{v["size"]:08X}u, 0x{v["ids"]:04X}u, {v["records"]}, '
              f'{v["first"]}, {v["chunk"]}}},' for v in board.stock_ffs]
    lines += ['};', '', f'static const struct fw89_board_pmic_stock {p}_pmic_stock[] = {{']
    for mask, v in board.pmic_stock:
        start = ', '.join(f'{{0x{r:02X}, 0x{x:02X}}}' for r, x in v['start']) or '{0}'
        lines.append(f'\t{{0x{mask:02X}, 0x{v["supplies_card"][0]:02X}, '
                     f'0x{v["supplies_card"][1]:02X}, 0x{v["light"][0]:02X}, '
                     f'0x{v["light"][1]:02X}, {{0x{v["rf_voltage"][0]:02X}, '
                     f'0x{v["rf_voltage"][1]:02X}}}, 0x{v["switch_mux_5_mask"]:02X}, '
                     f'{len(v["start"])},')
        lines += textwrap.wrap(f'{{{start}}}}},', 90, initial_indent='\t\t',
                               subsequent_indent='\t\t')
    lines += ['};', '']
    lines += _dsp_hashes(board, p)
    if board.audio['sha256']:
        lines.append(f'static const uint8_t {p}_audio_sha256[][32] = {{')
        for digest in board.audio['sha256']:
            hexes = [f'0x{b:02x}' for b in bytes.fromhex(digest)]
            lines += ['\t{', *[f'\t\t{", ".join(hexes[i:i + 8])},' for i in range(0, 32, 8)],
                      '\t},']
        lines += ['};', '', f'static const uint16_t {p}_audio_words[] = {{'
                  + ', '.join(f'0x{w:04X}u' for w in board.audio['words']) + '};', '']
    lines.append(f'static const struct fw89_board_dies {p}_dies[] = {{')
    for dies in board.dies:
        cs = ', '.join(f'{{0x{v:04X}, 0x{d:04X}, {log2}, {any_id}}}' for v, d, log2, any_id in dies)
        lines.append(f'\t{{{{{cs}}}}},')
    lines += ['};', '']
    return lines


def _battery_adapt(a):
    if not a:
        return '{0}'
    row = lambda v: '{' + ', '.join(map(str, v)) + '}'
    limits = (f'{a[k]}' for k in ('loaded_mv', 'loaded_max_mv', 'idle_min_mv', 'idle_max_mv'))
    rows = ',\n\t\t\t'.join(row(r) for r in a['drop'])
    return (f'{{{", ".join(limits)},\n\t\t{{{rows}}},\n'
            f'\t\t{row(a["drop_low"])}, {row(a["drop_max"])}}}')


def _descriptor(image, board, p):
    data = _region(board, 'data')
    roles = [f'FW89_KEY_{board.roles[r]}' if board.roles[r] else 'FW89_KEY_NONE' for r in ROLES]
    dsp = board.dsp
    fields = [
        ('name', f'"{board.name}"'),
        ('bsp', f'"{board.bsp_name}"'),
        ('model', f'"{board.bsp_name.removeprefix("siemens-").upper()}"'),
        ('phone', f'FW89_PHONE_{board.name.upper()}'),
        ('chip', f'0x{CHIP_IDS[board.cpu]:04X}'),
        ('hardware_id', str(board.hardware_id)),
        ('bootcore', f'"{board.bootcore["name"]}"'),
        ('bootcore_version', f'0x{board.bootcore["version"]:04X}'),
        ('die_sets', str(len(board.dies))),
        ('dies', f'{p}_dies'),
        ('panel', f'FW89_PANEL_{board.panel["driver"].upper()}'),
        ('panel_name', f'"{board.panel["driver"]}"'),
        ('panel_rotation', str(board.panel['rotation'])),
        ('pmic_revision', f'0x{board.pmic["revision"]:02X}'),
        ('light_boost', f'FW89_LIGHT_BOOST_{board.light["boost"].upper()}'),
        ('light_torch', f'FW89_LIGHT_TORCH_{board.light["torch"].upper()}'),
        ('light_interlock', f'FW89_LIGHT_INTERLOCK_{board.light["interlock"].upper()}'),
        ('light_rest_lows', str(len(board.light['rest_low']))),
        ('light_rest_low', f'{p}_light_rest_low' if board.light['rest_low'] else 'NULL'),
        ('w2182', 'true' if board.w2182 else 'false'),
        ('wake_external', 'true' if board.wake_external else 'false'),
        ('usb_clk48m_div2', 'true' if board.usb_div2 else 'false'),
        ('radio_s75', 'true' if board.radio_s75 else 'false'),
        ('dsp_rom', f'0x{dsp["mask"]:04X}'),
        ('dsp_personality', f'"{dsp["personality"]}"'),
        ('dsp_stream_addr', f'0x{dsp["stream"] or 0:08X}u'),
        ('dsp_stream_hashes', str(len(dsp['sha256']))),
        ('dsp_stream_sha256', f'{p}_dsp_sha256' if dsp['sha256'] else 'NULL'),
        ('audio_script_addr', f'0x{board.audio["script"] or 0:08X}u'),
        ('audio_script_hashes', str(len(board.audio['sha256']))),
        ('audio_script_sha256', f'{p}_audio_sha256' if board.audio['sha256'] else 'NULL'),
        ('audio_script_words', f'{p}_audio_words' if board.audio['sha256'] else 'NULL'),
        ('gpio', _gpio_words(board)),
        ('role', roles),
        ('key_name', [f'"{board.key_names[r]}"' if board.key_names.get(r) else 'NULL' for r in ROLES]),
        ('kp_outs', f'sizeof({p}_kp_out)'),
        ('kp_ins', f'sizeof({p}_kp_in)'),
        ('key_count', f'sizeof({p}_keys) / sizeof({p}_keys[0])'),
        ('kp_out', f'{p}_kp_out'),
        ('kp_in', f'{p}_kp_in'),
        ('keys', f'{p}_keys'),
        ('end_key', f'FW89_KEY_{board.end["key"]}'),
        ('end_gpio', str(board.end['gpio'])),
        ('end_level', str(board.end['level'])),
        ('slider_gpios', str(len(board.slider))),
        ('slider_gpio', f'{p}_slider' if board.slider else 'NULL'),
        ('slider_debounce_ms', str(board.slider_debounce_ms)),
        ('slider', 'true' if board.slider else 'false'),
        ('has_card', 'true' if board.has_card else 'false'),
        ('card_cd_active_high', 'true' if board.card.get('detect') == 'high' else 'false'),
        ('card_cd_needs_power', 'true' if board.card.get('detect_needs_power') else 'false'),
        ('bluetooth', 'FW89_BT_BRF6150'),
        ('adc_count', str(len(board.adc))),
        ('adc_battery', str(board.adc_battery)),
        ('adc', f'{p}_adc'),
        ('battery_points', str(len(board.battery['curve']))),
        ('battery_cutoff_mv', str(board.battery['cutoff_mv'])),
        ('battery_cutoff_floor_mv', str(board.battery['cutoff_floor_mv'])),
        ('battery_start_min_mv', str(board.battery['start_min_mv'])),
        ('battery_adapt', _battery_adapt(board.battery['adapt'])),
        ('battery_curve', f'{p}_battery'),
        ('charge_enabled', 'true' if board.charging['enabled'] else 'false'),
        ('charge_single_write', 'true' if board.charging['write'] == 'value' else 'false'),
        ('flash_block', f'0x{board.flash["block"]:08X}u'),
        ('flash_map_version', str(board.flash['map_version'])),
        ('data_start', f'0x{data.start:08X}u'),
        ('data_size', f'0x{data.size:08X}u'),
        ('apps_min', f'0x{board.flash["apps_min"]:08X}u'),
        ('apps_max', f'0x{board.flash["apps_max"]:08X}u'),
        ('region_count', str(len(board.regions))),
        ('regions', f'{p}_regions'),
        ('stock_ffs_count', str(len(board.stock_ffs))),
        ('stock_ffs', f'{p}_stock_ffs'),
        ('exit_start', f'0x{board.exit.get("start", 0):08X}u'),
        ('exit_size', f'0x{board.exit.get("size", 0):08X}u'),
        ('exit_ahalf', 'true' if board.exit.get('layout') == 'a-half' else 'false'),
        ('exit_version', '4'),
        ('pmic_stock_count', str(len(board.pmic_stock))),
        ('pmic_stock', f'{p}_pmic_stock'),
    ]
    out = ['\t{']
    for name, value in fields:
        if isinstance(value, list):
            out.append(_array(f'.{name}', value, 2)[:-1] + ',')
            continue
        line = f'\t\t.{name} = {value},'
        if len(line.expandtabs(4)) > 100:
            line = f'\t\t.{name} =\n\t\t        {value},'
        out.append(line)
    out.append('\t},')
    return out


def board_c(image, root):
    lines = [
        '/* SPDX-License-Identifier: MIT */',
        f'/* Generated by tools/boardgen for the image {image.name} from',
        f' * {", ".join(_sources(b, root)[0] for b in image.boards)}. Do not edit. */',
        '#include <stddef.h>',
        '',
        '#include "board.h"',
        '',
        '/* Compatible with platform/power.h. Board data also builds without the platform. */',
        'struct power_battery_point {',
        '\tuint16_t mv;',
        '\tuint16_t used;',
        '};',
        '',
    ]
    for board in image.boards:
        lines += [f'/* {board.name} */', ''] + _board_tables(image, board, board.name)
    lines.append('const struct fw89_board fw89_boards[FW89_IMAGE_BOARDS] = {')
    for board in image.boards:
        lines += _descriptor(image, board, board.name)
    return '\n'.join(lines + ['};', '', accessors()])


def accessors():
    lines = [
        '#if defined(__arm__)',
        '/* SRAM that nothing initialises: the detection sets it in hal_boot_early(), before',
        ' * .data and .bss exist. */',
        'static const struct fw89_board *current __attribute__((section(".sram_noinit")));',
        '#else',
        'static const struct fw89_board *current;',
        '#endif',
        '',
        'const struct fw89_board *fw89_board(void) {',
        '#if !defined(__arm__)',
        '\tif (!current)',
        '\t\treturn &fw89_boards[0];',
        '#endif',
        '\treturn current;',
        '}',
        '',
        'void fw89_board_set(const struct fw89_board *board) {',
        '\tcurrent = board;',
        '}',
        '',
    ]
    return '\n'.join(lines)


def defconfig(image, root):
    first = image.boards[0]
    lines = [
        f'# Generated by tools/boardgen for the image {image.name} from '
        f'{", ".join(_sources(b, root)[0] for b in image.boards)}. Do not edit.',
        '# The CONFIG_FW89_* options are declared by FW89\'s NuttX board Kconfig.',
        f'CONFIG_RAM_SIZE={first.ram_size}',
        f'CONFIG_FW89_BOARD="{image.name}"',
        f'CONFIG_FW89_PANEL_WIDTH={first.panel["width"]}',
        f'CONFIG_FW89_PANEL_HEIGHT={first.panel["height"]}',
        'CONFIG_FW89_HAVE_CARD=y' if any(b.has_card for b in image.boards)
        else '# CONFIG_FW89_HAVE_CARD is not set',
        '',
    ]
    return '\n'.join(lines)


def flashmap(board, root, image_id=None):
    """fw89img's board data (tools/fw89img/README.md, "Board files"), as JSON. image_id: the
    image header's board field when the board shares its image with others."""
    doc = {
        'format': FLASHMAP_FORMAT,
        'generator': 'tools/boardgen',
        'sources': _sources(board, root),
        'board': board.name,
        'bsp': board.bsp_name,
    }
    if image_id:
        doc['image'] = image_id
    if board.hardware_id:
        doc['hardware_id'] = board.hardware_id
    doc['flash'] = {
        'base': board.flash['base'],
        'size': board.flash['size'],
        'block': board.flash['block'],
        'map_version': board.flash['map_version'],
        'apps_min': board.flash['apps_min'],
        'apps_max': board.flash['apps_max'],
        **({'image_into_apps': True} if board.flash.get('image_into_apps') else {}),
        'region': [{'name': r.name, 'kind': r.kind, 'start': r.start, 'size': r.size}
                   for r in board.regions],
    }
    doc['bootcore'] = dict(board.bootcore)
    dsp = {'mask': board.dsp['mask'], 'personality': board.dsp['personality']}
    if board.dsp['stream'] is not None:
        dsp['stream'] = board.dsp['stream']
    dsp['stream_sha256'] = list(board.dsp['sha256'])
    doc['dsp'] = dsp
    if board.audio['sha256']:
        doc['audio'] = {'script': board.audio['script'],
                        'script_sha256': list(board.audio['sha256']),
                        'script_words': list(board.audio['words'])}
    doc['stock_ffs'] = [{k: v[k] for k in ('name', 'mount', 'layout', 'start', 'size', 'ids',
                                           'records', 'first', 'chunk')} for v in board.stock_ffs]
    return json.dumps(doc, indent='\t') + '\n'


def outputs(image, root):
    """File name -> contents of everything boardgen writes for IMAGE: flashmap.json for an image
    of one board, flashmap-<board>.json for each board of a larger one."""
    files = {
        'board.h': board_h(image, root),
        'board.c': board_c(image, root),
        'defconfig.fragment': defconfig(image, root),
    }
    if len(image.boards) == 1:
        files['flashmap.json'] = flashmap(image.boards[0], root)
    else:
        for board in image.boards:
            files[f'flashmap-{board.name}.json'] = flashmap(board, root, image.header_id)
    return files
