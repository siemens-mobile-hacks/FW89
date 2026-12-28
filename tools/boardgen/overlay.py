# SPDX-License-Identifier: MIT
"""Checks a FW89 board overlay (boards/<board>.toml) against the schema in tools/boardgen/README.md
and merges it with its bsp board into one Board."""

import re
from dataclasses import dataclass, field
from pathlib import Path

import bsp
from bsp import BoardError

# Flash map rules, the same as fw89img's loader (tools/fw89img/src/board.ts).
KINDS = ('kept', 'fw', 'apps', 'data', 'spare')
KEPT_NAMES = ('BCORE', 'EELITE', 'EEFULL')
SINGLE_KINDS = ('fw', 'data')
# The apps area may be several regions (D111; the EL71/E71's two touch, one run since map 5).
MULTI_KINDS = ('apps',)
FW_SLOT_OFFSET = 0x80000
# Installed packages call the firmware and are called by it with ARM BL (D43, D111).
BL_REACH = 32 << 20
# The image header lists at most 10 regions: all of a one-board image's, only the shared kinds
# of an image of several boards (fw89img checks when it writes one).
MAX_BOARD_REGIONS = 16
# Region ids of the image header's flash map (tools/fw89img/README.md): kept regions by name,
# FW89's regions by kind. 0x11 and 0x12 were the stock and crashlog regions until map 5: not reused.
REGION_IDS = {
    'BCORE': 0x01, 'EELITE': 0x02, 'EEFULL': 0x03,
    'fw': 0x10, 'data': 0x13, 'spare': 0x14, 'apps': 0x15,
}

# Key codes: the bsp's key names, numbered from 1 in this order on every board. Codes are part of
# the SDK, so new names are only ever appended.
KEY_NAMES = (
    'NAV_UP', 'NAV_DOWN', 'NAV_LEFT', 'NAV_RIGHT', 'NAV_CENTER',
    'SOFT_LEFT', 'SOFT_RIGHT', 'SEND', 'END_CALL', 'CLEAR',
    'MUSIC', 'PLAY_PAUSE', 'PTT', 'CAMERA', 'BROWSER', 'VOLUME_UP', 'VOLUME_DOWN',
    'NUM0', 'NUM1', 'NUM2', 'NUM3', 'NUM4', 'NUM5', 'NUM6', 'NUM7', 'NUM8', 'NUM9',
    'STAR', 'HASH',
)
DIGIT_KEYS = ('NUM0', 'NUM1', 'NUM2', 'NUM3', 'NUM4', 'NUM5', 'NUM6', 'NUM7', 'NUM8', 'NUM9',
              'STAR', 'HASH')
# Key roles (architecture section 6, "Input"; D20): role -> required.
ROLES = {
    'soft_left': True, 'soft_right': True, 'center': True,
    'up': True, 'down': True, 'left': True, 'right': True,
    'end': True,
    'app_switcher': False,  # without one END opens the switcher (doc/ui/README.md, "Keys")
    'play_pause': False, 'volume_up': True, 'volume_down': True,
    'send': False, 'camera': False,
    'music': False,  # the S68 has no music key (doc/hw/board-s68.md, "Keypad")
}
# What Settings, Keys calls the keys with a role that does something everywhere: the strings
# keys.key.*. A phone with other words on its keys names them in [key_names].
KEY_LABELS = {
    'end': 'end', 'app_switcher': 'browser', 'music': 'music', 'play_pause': 'play_pause',
    'camera': 'camera', 'volume_up': 'volume_up', 'volume_down': 'volume_down',
}
KEY_LABELS_KNOWN = set(KEY_LABELS.values()) | {'push_to_talk', 'voice_memo'}
# Panel drivers FW89 has (or will have), with their ids in the generated tables.
PANELS = {'jbt6k71': 1, 'ssd1286': 2, 'l2f50333t': 3, 'lr38826': 4, 'pcf8882': 5, 'lh15kah2': 6,
          'l2f50250': 7, 's6b33b2': 8}
BACKLIGHTS = ('pmic',)
# How the backlight LEDs' anode supply (VBOOST) is switched (doc/hw/backlight.md facts 1-4): the
# PMIC's LED2 output enabling an external step-up (LIGHT_CONTROL bit 2), or the PMIC's own step-up
# (SUPPLY_ENABLE_2 VBOOST_EN). Ids as in the generated enum fw89_light_boost.
LIGHT_BOOSTS = {'led2': 1, 'vboost': 2}
# What else must hold before VBOOST may start (doc/hw/backlight.md fact 6).
LIGHT_TORCHES = {'none': 0, 'gpio': 1, 'w2182': 2}
LIGHT_INTERLOCKS = {'none': 0, 'w2182_flash': 1}
ADC_TYPES = {'resistor': 1, 'resistor_divider': 2, 'voltage': 3}
# The END key reaches the CPU through this PMIC output (architecture section 6, "Input").
PMIC_END_PORT = 'PMIC:ON_OFF'
PMIC_END_OUT = 'ON_OFF_OUT'
KP_GND = 'GND'

TOP_KEYS = {'bsp', 'hardware_id', 'flash', 'bootcore', 'detect', 'dsp', 'audio', 'panel', 'adc',
            'keys', 'key_names', 'slider', 'card', 'battery', 'charging', 'stock_ffs', 'pmic', 'exit', 'light',
            'sleep', 'usb', 'radio'}
# The stock firmware's PMIC types (doc/hw/pmic.md fact 16): 0-5; the overlay says which this
# board's stock knows and the values it writes for each.
PMIC_TYPES = range(6)
PMIC_START_MAX = 10
PMIC_START_NEVER = {0x0E, 0x10}  # POWER, CHARGE_CONTROL
PMIC_STOCK_KEYS = {'types', 'unknown', 'start', 'light', 'rf_voltage', 'supplies_card',
                   'switch_mux_5_mask'}
# SCU_CHIPID's CHIPD field by the bsp's CPU type (the bsp's pmb887x_regs.h; boot-handover.md fact 44).
CHIP_IDS = {'pmb8875': 0x1A00, 'pmb8876': 0x1B00, 'pmb8877': 0x1C00}
# The chip selects the detection probes for flash, in order (doc/hw/nor-flash.md fact 22).
DETECT_CHIP_SELECTS = (0, 2, 3)
STOCK_FFS_KEYS = {'name', 'mount', 'layout', 'start', 'blocks', 'ids', 'records', 'first', 'chunk'}
STOCK_FFS_LAYOUTS = ('elka', 'sgold2')
# The battery gauge's curve: mV to used capacity in per mille (doc/hw/battery.md facts 15-19).
BATTERY_USED_MAX = 1000
BATTERY_POINTS_MAX = 32
# How the stock writes CHARGE_CONTROL for a current code (doc/hw/charging.md facts 48, 66).
CHARGE_WRITES = ('clear_set', 'value')
# The stock's EXIT region (doc/hw/exit-crashlog.md): a spare region of this name, its layout.
EXIT_NAME = 'EXIT'
EXIT_LAYOUTS = ('contiguous', 'a-half')
# Whose transmitter and receiver supply the radio has (doc/hw/gsm-l1.md); without [radio] the
# phone's own case in hal/src/rf/rf.c.
RADIO_TX = ('s75',)
# The display and camera bridge behind which the panel is (doc/hw/w2182.md), the bsp's GPU type.
W2182_GPU = 'w218x'
# The level of MMC_CD with a card in the slot (doc/hw/mmci.md fact 13).
CARD_DETECT = ('high', 'low')


@dataclass
class Region:
    name: str
    kind: str
    start: int
    size: int

    @property
    def id(self):
        return REGION_IDS[self.name if self.kind == 'kept' else self.kind]


@dataclass
class Board:
    name: str
    overlay: Path
    bsp_name: str
    bsp_files: list
    cpu: str
    hardware_id: int
    ram_size: int
    flash: dict
    regions: list
    bootcore: dict
    dsp: dict
    audio: dict
    panel: dict
    pmic: dict
    has_card: bool
    gpios: dict                     # board name -> CPU pin, sorted by pin
    kp_out: dict                    # matrix out line -> CPU pin
    kp_in: dict                     # matrix in line -> CPU pin, or KP_GND
    keys: list                      # (key name, out line, in line), sorted by key code
    end: dict
    roles: dict                     # role -> key name or None
    key_names: dict                 # role -> what Settings calls its key, or None
    adc: list                       # (channel, type, r1, r2, nominal), sorted by channel
    adc_battery: int
    slider: list = field(default_factory=list)  # (board name, CPU pin)
    slider_debounce_ms: int = 0
    card: dict = field(default_factory=dict)    # detect ('high'/'low'), detect_needs_power
    battery: dict = field(default_factory=dict)  # curve [(mV, used)], cutoff_mv, cutoff_floor_mv, start_min_mv
    charging: dict = field(default_factory=dict)  # enabled, write
    stock_ffs: list = field(default_factory=list)  # the stock FFS volumes, sorted by start
    # The stock's PMIC values per type: [(types mask, values)], the unknown identification's
    # last with mask 0.
    pmic_stock: list = field(default_factory=list)
    # Accepted flash packages: per set, one (vendor, device, size_log2, any_id) per chip select
    # of DETECT_CHIP_SELECTS; size_log2 0 is no die.
    dies: list = field(default_factory=list)
    # The EXIT region (siesexit): {'start', 'size', 'layout'}, or empty: none.
    exit: dict = field(default_factory=dict)
    # The backlight path: {'boost', 'interlock', 'rest_low': [(board name, CPU pin)]}.
    light: dict = field(default_factory=dict)
    w2182: bool = False             # the bsp board's GPU is the W2182
    wake_external: bool = False
    usb_div2: bool = False
    radio_s75: bool = False
    afc_save: bool = True


def _hex(value):
    return f'{value:08X}'


class _Checker:
    def __init__(self, where):
        self.where = where

    def fail(self, message):
        raise BoardError(f'{self.where}: {message}')

    def table(self, doc, key, ctx, required=True):
        value = doc.get(key)
        if value is None and not required:
            return None
        if not isinstance(value, dict):
            self.fail(f'[{ctx}{key}] is missing' if value is None else f'"{ctx}{key}" must be a table')
        return value

    def only(self, table, allowed, ctx):
        for key in table:
            if key not in allowed:
                self.fail(f'unknown key "{ctx}{key}" (allowed: {", ".join(sorted(allowed))})')

    def int(self, table, key, ctx, lo=0, hi=0xFFFFFFFF, required=True):
        value = table.get(key)
        if value is None and not required:
            return None
        if not isinstance(value, int) or isinstance(value, bool):
            self.fail(f'"{ctx}{key}" must be an integer')
        if not lo <= value <= hi:
            self.fail(f'"{ctx}{key}" = {value:#x} is out of range')
        return value

    def str(self, table, key, ctx, pattern=None, required=True):
        value = table.get(key)
        if value is None and not required:
            return None
        if not isinstance(value, str):
            self.fail(f'"{ctx}{key}" must be a string')
        if pattern and not re.fullmatch(pattern, value):
            self.fail(f'"{ctx}{key}" = "{value}" is not a valid name')
        return value


def _check_flash(c, doc, chips):
    flash_table = c.table(doc, 'flash', '')
    c.only(flash_table, {'base', 'size', 'block', 'map_version', 'apps_min', 'apps_max',
                         'image_into_apps', 'region'},
           'flash.')
    flash = {
        'base': c.int(flash_table, 'base', 'flash.'),
        'size': c.int(flash_table, 'size', 'flash.', 1),
        'block': c.int(flash_table, 'block', 'flash.', 0x1000),
        'map_version': c.int(flash_table, 'map_version', 'flash.', 1, 0xFFFF),
        'apps_min': c.int(flash_table, 'apps_min', 'flash.'),
        'apps_max': c.int(flash_table, 'apps_max', 'flash.'),
        'image_into_apps': flash_table.get('image_into_apps', False),
    }
    if not isinstance(flash['image_into_apps'], bool):
        c.fail('"flash.image_into_apps" must be true or false')
    if flash['block'] & (flash['block'] - 1):
        c.fail(f'the erase block {flash["block"]:#x} isn\'t a power of two')

    chip_size = sum(size for size, _ in chips)
    if flash['size'] != chip_size:
        c.fail(f'[flash] size {flash["size"]:#x} isn\'t the size of the bsp\'s flash chips '
               f'({chip_size:#x})')
    erase_block = max(block for _, regions in chips for _, block in regions)
    # A stock may use larger blocks than its chips have (the C81's, doc/hw/board-c81.md fact 1).
    if flash['block'] % erase_block:
        c.fail(f'[flash] block {flash["block"]:#x} isn\'t a multiple of the flash chips\' erase '
               f'block ({erase_block:#x})')

    entries = flash_table.get('region')
    if not isinstance(entries, list) or not entries:
        c.fail('the flash map has no [[flash.region]]')
    regions = []
    for i, entry in enumerate(entries, 1):
        ctx = f'flash.region #{i} '
        if not isinstance(entry, dict):
            c.fail(f'{ctx}must be a table')
        c.only(entry, {'name', 'kind', 'start', 'size'}, ctx)
        kind = c.str(entry, 'kind', ctx)
        if kind not in KINDS:
            c.fail(f'{ctx.strip()}: unknown kind "{kind}" (kinds: {", ".join(KINDS)})')
        regions.append(Region(c.str(entry, 'name', ctx), kind, c.int(entry, 'start', ctx),
                              c.int(entry, 'size', ctx, 1)))

    names = set()
    for r in regions:
        if not re.fullmatch(r'[A-Za-z0-9_]{1,16}', r.name):
            c.fail(f'bad region name "{r.name}"')
        if r.name in names:
            c.fail(f'region "{r.name}" is listed twice')
        names.add(r.name)
        if r.kind == 'kept' and r.name not in KEPT_NAMES:
            c.fail(f'"{r.name}" can\'t be kept: only {", ".join(KEPT_NAMES)} are')
        if (r.start - flash['base']) % flash['block'] or r.size % flash['block']:
            c.fail(f'region "{r.name}" isn\'t aligned to the {flash["block"]:#x} erase block')
    for name in KEPT_NAMES:
        if not any(r.name == name and r.kind == 'kept' for r in regions):
            c.fail(f'kept region {name} is missing')
    for kind in SINGLE_KINDS:
        count = sum(r.kind == kind for r in regions)
        if count != 1:
            c.fail(f'the map needs exactly one "{kind}" region, not {count}')
    for kind in MULTI_KINDS:
        if not any(r.kind == kind for r in regions):
            c.fail(f'the map needs at least one "{kind}" region')
    if len(regions) > MAX_BOARD_REGIONS:
        c.fail(f'{len(regions)} regions; a board has at most {MAX_BOARD_REGIONS}')

    regions.sort(key=lambda r: r.start)
    at = flash['base']
    for r in regions:
        if r.start > at:
            c.fail(f'gap in the flash map at {_hex(at)}-{_hex(r.start - 1)}')
        if r.start < at:
            c.fail(f'region "{r.name}" at {_hex(r.start)} overlaps the one before it')
        at = r.start + r.size
    if at != flash['base'] + flash['size']:
        c.fail(f'the flash map ends at {_hex(at)}, the flash at {_hex(flash["base"] + flash["size"])}')
    fw = next(r for r in regions if r.kind == 'fw')
    if fw.start != flash['base'] + FW_SLOT_OFFSET:
        c.fail(f'the fw region must start at {_hex(flash["base"] + FW_SLOT_OFFSET)}, '
               'where the bootcore starts the firmware')
    for apps in (r for r in regions if r.kind == 'apps'):
        if max(apps.start + apps.size, fw.start + fw.size) - min(apps.start, fw.start) > BL_REACH:
            c.fail(f'the apps region at {_hex(apps.start)} is out of BL reach of the fw region '
                   '(32 MiB)')
    if flash['image_into_apps'] and not any(r.kind == 'apps' and r.start == fw.start + fw.size
                                            for r in regions):
        c.fail('image_into_apps needs an apps region right after the fw region')
    data = next(r for r in regions if r.kind == 'data')
    low, high = flash['apps_min'], flash['apps_max']
    if (low - flash['base']) % flash['block'] or (high - flash['base']) % flash['block']:
        c.fail('apps_min and apps_max must be erase block addresses')
    if not fw.start + fw.size < low <= data.start <= high < data.start + data.size:
        c.fail(f'apps_min {_hex(low)} and apps_max {_hex(high)} must lie around the start of the '
               f'data region, {_hex(data.start)}')
    if any(r.kind != 'apps' and fw.start + fw.size <= r.start < data.start for r in regions):
        c.fail('only apps regions may lie between the fw and the data region')
    if high - fw.start > BL_REACH:
        c.fail(f'apps_max {_hex(high)} is out of BL reach of the fw region (32 MiB)')
    return flash, regions


def _flash_chips(c, peripherals, data_dir):
    chips = sorted((p for p in peripherals.values() if p.get('type') == 'cfi-flash'),
                   key=bsp.chip_select)
    if not chips:
        c.fail('the bsp board has no cfi-flash chip')
    return [bsp.cfi_geometry(data_dir, *bsp.flash_ids(chip)) for chip in chips]


def _gpio_names(c, cfg, cpu_pins):
    """Board names of CPU pins (the bsp's [gpio.aliases]), as the bsp's generator resolves them."""
    by_name = {}
    for pin_name, board_name in cfg.get('gpio', {}).get('aliases', {}).items():
        if pin_name not in cpu_pins or board_name == pin_name:
            continue
        if board_name in by_name:
            c.fail(f'the bsp names two pins {board_name}: {by_name[board_name][0]} and {pin_name}')
        by_name[board_name] = (pin_name, cpu_pins[pin_name])
    return {name: pin for name, (_, pin) in sorted(by_name.items(), key=lambda kv: (kv[1][1], kv[0]))}


def _keypad(c, peripherals, resolve):
    matrix = peripherals.get('KEYPAD_MATRIX')
    if not matrix or matrix.get('type') != 'key-matrix':
        c.fail('the bsp board has no key-matrix KEYPAD_MATRIX')

    kp_out, kp_in = {}, {}
    for line, pin_name in matrix.get('pins', {}).items():
        m = re.fullmatch(r'(IN|OUT)(\d+)', line)
        if not m:
            c.fail(f'bsp KEYPAD_MATRIX: bad line "{line}"')
        if m[1] == 'OUT':
            kp_out[int(m[2])] = resolve(pin_name)
        else:
            kp_in[int(m[2])] = KP_GND if pin_name == KP_GND else resolve(pin_name)
    kp_out, kp_in = dict(sorted(kp_out.items())), dict(sorted(kp_in.items()))
    keys = []
    for name, contacts in matrix.get('keys', {}).items():
        if name not in KEY_NAMES:
            c.fail(f'bsp key "{name}" has no FW89 key code (add it to KEY_NAMES in '
                   'tools/boardgen/overlay.py)')
        if contacts and not isinstance(contacts[0], list):
            contacts = [contacts]
        for contact in contacts:
            if not (isinstance(contact, list) and len(contact) == 2
                    and all(isinstance(x, int) for x in contact)):
                c.fail(f'bsp key {name} must be [out, in]')
            out, in_ = contact
            if out not in kp_out or in_ not in kp_in:
                c.fail(f'bsp key {name} = [{out}, {in_}] uses a matrix line the board doesn\'t have')
            keys.append((name, out, in_))
    keys.sort(key=lambda k: (KEY_NAMES.index(k[0]), k[1], k[2]))
    for name in DIGIT_KEYS:
        if not any(k[0] == name for k in keys):
            c.fail(f'the key matrix has no {name} key')
    return kp_out, kp_in, keys


def _end_key(c, peripherals, resolve):
    end = peripherals.get('END_KEY')
    if not end or end.get('type') != 'key-switch':
        c.fail('the bsp board has no key-switch END_KEY')
    target = end.get('pins', {}).get('OUT')
    if target == PMIC_END_PORT:
        pin_name = peripherals.get('PMIC', {}).get('pins', {}).get(PMIC_END_OUT)
        if pin_name is None:
            c.fail(f'the bsp PMIC has no pins.{PMIC_END_OUT} for the END key')
    else:
        pin_name = target
    return {'key': end['key'], 'pin_name': pin_name, 'gpio': resolve(pin_name),
            'level': int(end.get('props', {}).get('level', 0))}


def _adc_input(pin):
    m = re.fullmatch(r'M_(\d+)', pin) if isinstance(pin, str) else None
    return int(m.group(1)) if m else None


def _adc(c, cfg, overlay):
    """The bsp's parts on the ADC inputs that the table describes: a voltage divider (its input's
    battery voltage the emulated value) and a resistor to ground. Others are left out."""
    peripherals = cfg.get('peripheral', {})
    found = {}
    for name, entry in peripherals.items():
        pins = entry.get('pins') or {}
        props = entry.get('props', {})
        kind = entry.get('type')
        if kind == 'voltage-divider' and _adc_input(pins.get('OUT')) is not None:
            source = peripherals.get(str(pins.get('IN', '')).split(':')[0], {})
            value = source['props'].get('voltage', 0) if source.get('type') == 'battery' else 0
            channel = (_adc_input(pins['OUT']), 'resistor_divider', props.get('top', 0),
                       props.get('bottom', 0), value)
        elif kind == 'resistor' and set(pins) == {'A'} and _adc_input(pins['A']) is not None:
            channel = (_adc_input(pins['A']), 'resistor', 0, 0, props.get('value', 0))
        else:
            continue
        if channel[0] in found:
            c.fail(f'bsp peripheral {name}: ADC input M{channel[0]} has two parts')
        found[channel[0]] = channel
    channels = sorted(found.values())

    table = c.table(overlay, 'adc', '')
    c.only(table, {'battery'}, 'adc.')
    battery = c.str(table, 'battery', 'adc.', r'M_\d+')
    channel = int(battery[2:])
    match = [ch for ch in channels if ch[0] == channel]
    if not match:
        c.fail(f'adc.battery: the bsp board has no analog channel {battery}')
    if match[0][1] != 'resistor_divider':
        c.fail(f'adc.battery: {battery} is a {match[0][1]}, not a resistor_divider')
    return channels, channel


def _charging(c, overlay):
    table = c.table(overlay, 'charging', '')
    c.only(table, {'enabled', 'charge_control_write'}, 'charging.')
    enabled = table.get('enabled')
    if not isinstance(enabled, bool):
        c.fail('"charging.enabled" must be true or false')
    write = c.str(table, 'charge_control_write', 'charging.')
    if write not in CHARGE_WRITES:
        c.fail(f'"charging.charge_control_write" = "{write}" must be one of {", ".join(CHARGE_WRITES)}')
    return {'enabled': enabled, 'write': write}


def _battery(c, overlay):
    table = c.table(overlay, 'battery', '')
    adapt = {'cutoff_loaded_mv', 'cutoff_loaded_max_mv', 'cutoff_min_mv', 'cutoff_max_mv',
             'burst_drop', 'burst_drop_low', 'burst_drop_max'}
    c.only(table, {'curve', 'cutoff_mv', 'cutoff_floor_mv', 'start_min_mv'} | adapt, 'battery.')
    curve = table.get('curve')
    if not isinstance(curve, list) or not 2 <= len(curve) <= BATTERY_POINTS_MAX or not all(
            isinstance(p, list) and len(p) == 2 and all(
                isinstance(v, int) and not isinstance(v, bool) for v in p) for p in curve):
        c.fail(f'"battery.curve" must be 2-{BATTERY_POINTS_MAX} [mV, used] pairs of integers')
    points = [tuple(p) for p in curve]
    for i, (mv, used) in enumerate(points):
        if not 2000 <= mv <= 5000 or not 0 <= used <= BATTERY_USED_MAX:
            c.fail(f'battery.curve[{i}] = {list(points[i])} is out of range')
        if i and (mv <= points[i - 1][0] or used > points[i - 1][1]):
            c.fail('"battery.curve" must rise in mV and fall in used capacity')
    if points[-1][1] != 0:
        c.fail('"battery.curve" must end at used capacity 0 (full)')
    cutoff = c.int(table, 'cutoff_mv', 'battery.', 2000, points[-1][0])
    floor = c.int(table, 'cutoff_floor_mv', 'battery.', 2000, cutoff)
    start = c.int(table, 'start_min_mv', 'battery.', 2000, 5000)
    out = {'curve': points, 'cutoff_mv': cutoff, 'cutoff_floor_mv': floor, 'start_min_mv': start,
           'adapt': None}
    if adapt & set(table):
        out['adapt'] = _battery_adapt(c, table, cutoff, floor)
    return out


def _battery_adapt(c, table, cutoff, floor):
    def row(value, name, n):
        if not isinstance(value, list) or len(value) != n or not all(
                isinstance(v, int) and not isinstance(v, bool) and 1 <= v <= 1000 for v in value):
            c.fail(f'"battery.{name}" must be {n} integers of 1-1000 mV')
        return value

    drop = table.get('burst_drop')
    if not isinstance(drop, list) or len(drop) != 3:
        c.fail('"battery.burst_drop" must have a row for each of the 3 bands')
    top = c.int(table, 'cutoff_loaded_max_mv', 'battery.', floor, 5000)
    return {
        'loaded_mv': c.int(table, 'cutoff_loaded_mv', 'battery.', floor, top),
        'loaded_max_mv': top,
        'idle_min_mv': c.int(table, 'cutoff_min_mv', 'battery.', 2000, cutoff),
        'idle_max_mv': c.int(table, 'cutoff_max_mv', 'battery.', cutoff, 4095),
        'drop': [row(r, f'burst_drop[{i}]', 6) for i, r in enumerate(drop)],
        'drop_low': row(table.get('burst_drop_low'), 'burst_drop_low', 3),
        'drop_max': row(table.get('burst_drop_max'), 'burst_drop_max', 3),
    }


def _pmic_stock(c, overlay):
    """[[pmic.stock]]: per PMIC type the stock knows, the values it writes that depend on the type,
    and one entry (unknown = true) for an identification it doesn't know (doc/hw/pmic.md facts
    16, 24-36). Returns [(types mask, values)], the unknown entry last."""
    table = c.table(overlay, 'pmic', '')
    c.only(table, {'stock'}, 'pmic.')
    entries = table.get('stock')
    if not isinstance(entries, list) or not entries or not all(isinstance(e, dict) for e in entries):
        c.fail('"pmic.stock" must be a list of tables ([[pmic.stock]])')
    known, unknown, out = 0, None, []
    for i, e in enumerate(entries):
        ctx = f'pmic.stock[{i}].'
        c.only(e, PMIC_STOCK_KEYS, ctx)
        values = {}
        for key in ('light', 'rf_voltage', 'supplies_card'):
            pair = e.get(key)
            if not isinstance(pair, list) or len(pair) != 2 or not all(
                    isinstance(v, int) and not isinstance(v, bool) and 0 <= v <= 0xFF for v in pair):
                c.fail(f'"{ctx}{key}" must be two values 0-0xFF')
            values[key] = tuple(pair)
        values['switch_mux_5_mask'] = c.int(e, 'switch_mux_5_mask', ctx, 0, 0xFF)
        start = e.get('start', [])
        if not isinstance(start, list) or len(start) > PMIC_START_MAX or not all(
                isinstance(w, list) and len(w) == 2 and all(
                    isinstance(v, int) and not isinstance(v, bool) and 0 <= v <= 0xFF for v in w)
                and w[0] not in PMIC_START_NEVER for w in start):
            c.fail(f'"{ctx}start" must be at most {PMIC_START_MAX} [register, value] pairs 0-0xFF, '
                   'none of charging or power')
        values['start'] = [tuple(w) for w in start]
        if e.get('unknown') is True:
            if 'types' in e or unknown is not None:
                c.fail(f'{ctx[:-1]}: one entry has unknown = true, and no "types"')
            unknown = values
            continue
        types = e.get('types')
        if not isinstance(types, list) or not types or not all(
                isinstance(t, int) and not isinstance(t, bool) and t in PMIC_TYPES for t in types):
            c.fail(f'"{ctx}types" must list stock PMIC types 0-5')
        mask = sum(1 << t for t in set(types))
        if mask & known:
            c.fail(f'"{ctx}types": a type is listed twice')
        known |= mask
        out.append((mask, values))
    if unknown is None:
        c.fail('"pmic.stock" needs an entry with unknown = true (an identification the stock '
               'doesn\'t know)')
    return out + [(0, unknown)]


def _light(c, overlay, resolve):
    table = c.table(overlay, 'light', '')
    c.only(table, {'boost', 'interlock', 'rest_low', 'torch'}, 'light.')
    boost = c.str(table, 'boost', 'light.')
    if boost not in LIGHT_BOOSTS:
        c.fail(f'"light.boost" = "{boost}" must be one of {", ".join(LIGHT_BOOSTS)}')
    interlock = table.get('interlock', 'none')
    if interlock not in LIGHT_INTERLOCKS:
        c.fail(f'"light.interlock" = "{interlock}" must be one of {", ".join(LIGHT_INTERLOCKS)}')
    names = table.get('rest_low', [])
    if not isinstance(names, list) or not all(isinstance(n, str) for n in names):
        c.fail('"light.rest_low" must be a list of GPIO names')
    torch = table.get('torch', 'none')
    if not isinstance(torch, str) or torch not in LIGHT_TORCHES:
        c.fail('light.torch must be none, gpio or w2182')
    if torch != 'none' and boost != 'led2':
        c.fail('light.torch requires the external boost')
    if torch == 'gpio' and (interlock != 'none' or not {'LED_FL_EN', 'LED_FL_TRIG'} <= set(names)):
        c.fail('GPIO torch needs both LED_FL_EN and LED_FL_TRIG in light.rest_low')
    if torch == 'w2182' and interlock != 'w2182_flash':
        c.fail('W2182 torch requires the flash interlock')
    return {'boost': boost, 'interlock': interlock, 'torch': torch,
            'rest_low': [(n, resolve(n)) for n in names]}


def _flag(c, overlay, section, key):
    """The optional true or false of [section] key; false without it."""
    table = c.table(overlay, section, '', required=False)
    if table is None:
        return False
    c.only(table, {key}, f'{section}.')
    if not isinstance(table.get(key), bool):
        c.fail(f'"{section}.{key}" must be true or false')
    return table[key]


def _radio(c, overlay):
    table = c.table(overlay, 'radio', '', required=False)
    if table is None:
        return {}
    c.only(table, {'tx', 'afc_save'}, 'radio.')
    if c.str(table, 'tx', 'radio.') not in RADIO_TX:
        c.fail(f'"radio.tx" must be one of {", ".join(RADIO_TX)}')
    save = table.get('afc_save', True)
    if not isinstance(save, bool):
        c.fail('"radio.afc_save" must be true or false')
    return {'radio_s75': True, 'afc_save': save}


def _exit(c, overlay, regions):
    """[exit]: the stock's crash and turn-off log, which FW89 writes as the stock (siesexit). It is
    the spare region named EXIT."""
    table = overlay.get('exit')
    if table is None:
        return {}
    if not isinstance(table, dict):
        c.fail('[exit] must be a table')
    c.only(table, {'layout'}, 'exit.')
    layout = c.str(table, 'layout', 'exit.')
    if layout not in EXIT_LAYOUTS:
        c.fail(f'"exit.layout" = "{layout}" must be one of {", ".join(EXIT_LAYOUTS)}')
    region = next((r for r in regions if r.name == EXIT_NAME), None)
    if region is None or region.kind != 'spare':
        c.fail(f'[exit] needs a "spare" region named "{EXIT_NAME}"')
    return {'start': region.start, 'size': region.size, 'layout': layout}


def _stock_ffs(c, overlay, flash, regions):
    """[[stock_ffs]]: the stock firmware's FFS volumes, which a RAM boot mounts and is the only
    flash it may program or erase (D38 amended 2026-12-11). Each lies in the data region, in whole
    erase blocks, with none overlapping another."""
    entries = overlay.get('stock_ffs')
    if not isinstance(entries, list) or not entries:
        c.fail('[[stock_ffs]] is missing: the stock FFS volumes a RAM boot mounts')
    data = next(r for r in regions if r.kind == 'data')
    block = flash['block']
    volumes = []
    for i, entry in enumerate(entries):
        ctx = f'stock_ffs[{i}].'
        if not isinstance(entry, dict):
            c.fail(f'"{ctx[:-1]}" must be a table')
        c.only(entry, STOCK_FFS_KEYS, ctx)
        v = {
            'name': c.str(entry, 'name', ctx, r'FFS_[0-9A-Z]'),
            'mount': c.str(entry, 'mount', ctx, r'/[a-z]{1,15}'),
            'layout': c.str(entry, 'layout', ctx),
            'start': c.int(entry, 'start', ctx),
            'blocks': c.int(entry, 'blocks', ctx, 2, 0xFFFF),
            'ids': c.int(entry, 'ids', ctx, 0x10, 0xFFFF),
            'records': c.int(entry, 'records', ctx, 16, 2048, required=False) or 0,
            'first': c.int(entry, 'first', ctx, 0, 0xFFFF, required=False) or 0,
            'chunk': c.int(entry, 'chunk', ctx, 256, 4096),
        }
        if v['layout'] not in STOCK_FFS_LAYOUTS:
            c.fail(f'"{ctx}layout" = "{v["layout"]}" must be one of {", ".join(STOCK_FFS_LAYOUTS)}')
        if v['chunk'] & (v['chunk'] - 1):
            c.fail(f'"{ctx}chunk" = {v["chunk"]} is not a power of two')
        if v['first'] >= v['blocks']:
            c.fail(f'"{ctx}first" = {v["first"]} is past the volume\'s {v["blocks"]} blocks')
        v['size'] = v['blocks'] * block
        if v['start'] % block:
            c.fail(f'{ctx[:-1]} at 0x{_hex(v["start"])} isn\'t on an erase block')
        if v['start'] < data.start or v['start'] + v['size'] > data.start + data.size:
            c.fail(f'{ctx[:-1]} 0x{_hex(v["start"])}+0x{v["size"]:X} isn\'t inside the data region')
        volumes.append(v)
    for kind in ('name', 'mount'):
        if len({v[kind] for v in volumes}) != len(volumes):
            c.fail(f'two [[stock_ffs]] have the same {kind}')
    volumes.sort(key=lambda v: v['start'])
    for a, b in zip(volumes, volumes[1:]):
        if a['start'] + a['size'] > b['start']:
            c.fail(f'stock_ffs {a["name"]} and {b["name"]} overlap')
    return volumes


def _die(c, text, ctx):
    """"VVVV:DDDD <n>M", "* <n>M" or "none" -> (vendor, device, size_log2, any_id)."""
    if text == 'none':
        return (0, 0, 0, 0)
    m = re.fullmatch(r'(?:([0-9A-Fa-f]{4}):([0-9A-Fa-f]{4})|(\*)) (\d+)M', text) \
        if isinstance(text, str) else None
    size = int(m.group(4)) if m else 0
    if not m or size & (size - 1) or not 1 <= size <= 2048:
        c.fail(f'{ctx} = {text!r} must be "VVVV:DDDD <n>M", "* <n>M" (n a power of two) or "none"')
    log2 = size.bit_length() - 1 + 20
    if m.group(3):
        return (0, 0, log2, 1)
    return (int(m.group(1), 16), int(m.group(2), 16), log2, 0)


def _detect(c, overlay):
    """[detect]: the flash dies the stock's ID probe finds on CS0, CS2 and CS3 (D84)."""
    table = c.table(overlay, 'detect', '')
    c.only(table, {'flash'}, 'detect.')
    sets = table.get('flash')
    if not isinstance(sets, list) or not sets or not all(
            isinstance(s, list) and 1 <= len(s) <= len(DETECT_CHIP_SELECTS) for s in sets):
        c.fail('"detect.flash" must be a list of 1-3 dies (CS0, CS2, CS3) per accepted package')
    dies = []
    for i, entry in enumerate(sets):
        found = [_die(c, d, f'detect.flash[{i}][{j}]') for j, d in enumerate(entry)]
        found += [(0, 0, 0, 0)] * (len(DETECT_CHIP_SELECTS) - len(found))
        if not found[0][2]:
            c.fail(f'detect.flash[{i}]: CS0 must have a die (FW89 runs from it)')
        if found in dies:
            c.fail(f'detect.flash[{i}] is listed twice')
        dies.append(found)
    return dies
def _audio(c, overlay, flash):
    """[audio]: the stock audio-routing script (doc/hw/audio-scripts.md, D85). "script" is where
    the base firmware keeps it (read in place by RAM boot, searched for elsewhere);
    "script_sha256" and "script_words" give each accepted script and its length in words."""
    table = c.table(overlay, 'audio', '', required=False) or {}
    c.only(table, {'script', 'script_sha256', 'script_words'}, 'audio.')
    audio = {
        'script': c.int(table, 'script', 'audio.', flash['base'],
                        flash['base'] + flash['size'] - 1, required=False),
        'sha256': table.get('script_sha256', []),
        'words': table.get('script_words', []),
    }
    if not isinstance(audio['sha256'], list) or not all(
            isinstance(h, str) and re.fullmatch(r'[0-9a-f]{64}', h) for h in audio['sha256']):
        c.fail('"audio.script_sha256" must be a list of lower-case SHA-256 hex strings')
    if not isinstance(audio['words'], list) or len(audio['words']) != len(audio['sha256']) or \
            not all(isinstance(w, int) and 0x1B < w < 0x10000 for w in audio['words']):
        c.fail('"audio.script_words" must give each accepted script\'s length in words '
               '(0x1C-0xFFFF), in the order of "audio.script_sha256"')
    if audio['sha256'] and audio['script'] is None:
        c.fail('accepted hashes are listed but "audio.script" (its address) is missing')
    return audio


def _roles(c, overlay, key_names):
    table = c.table(overlay, 'keys', '')
    c.only(table, set(ROLES), 'keys.')
    roles = {}
    used = {}
    for role, required in ROLES.items():
        key = c.str(table, role, 'keys.', required=False)
        if key is None:
            if required:
                c.fail(f'key role "keys.{role}" is missing')
            roles[role] = None
            continue
        if key not in key_names:
            c.fail(f'keys.{role} = "{key}": the board has no such key '
                   f'(keys: {", ".join(sorted(key_names))})')
        if key in used:
            c.fail(f'keys.{role} and keys.{used[key]} are both "{key}"')
        used[key] = role
        roles[role] = key
    return roles


def _key_names(c, overlay, roles):
    table = overlay.get('key_names', {})
    if not isinstance(table, dict):
        c.fail('"key_names" must be a table')
    c.only(table, set(KEY_LABELS), 'key_names.')
    names = {}
    for role, default in KEY_LABELS.items():
        name = table.get(role, default)
        if name not in KEY_LABELS_KNOWN:
            c.fail(f'key_names.{role} = {name!r} is unknown '
                   f'(names: {", ".join(sorted(KEY_LABELS_KNOWN))})')
        if role in table and not roles[role]:
            c.fail(f'key_names.{role}: the board has no such key role')
        names[role] = name if roles[role] else None
    return names


def load(name, boards_dir, data_dir):
    """Reads boards_dir/<name>.toml and its bsp board from data_dir; returns the checked Board."""
    if not re.fullmatch(r'[a-z0-9_]{1,8}', name):
        raise BoardError(f'bad board name "{name}" (1-8 of a-z, 0-9, _)')
    path = Path(boards_dir) / f'{name}.toml'
    if not path.is_file():
        raise BoardError(f'no board "{name}": {path} doesn\'t exist')
    overlay = bsp.parse_toml(path)
    c = _Checker(path)
    c.only(overlay, TOP_KEYS, '')

    bsp_name = c.str(overlay, 'bsp', '', r'[a-z0-9-]+')
    try:
        cfg, bsp_files = bsp.load_board(data_dir, bsp_name)
    except BoardError as error:
        c.fail(f'bsp = "{bsp_name}": {error}')
    peripherals = cfg.get('peripheral', {})
    cpu = cfg.get('soc', {}).get('type')
    if not isinstance(cpu, str):
        c.fail(f'bsp board {bsp_name} has no soc.type')
    cpu_pins = bsp.cpu_gpios(data_dir, cpu)
    gpios = _gpio_names(c, cfg, cpu_pins)

    def resolve(pin_name):
        if pin_name in gpios:
            return gpios[pin_name]
        if pin_name in cpu_pins:
            return cpu_pins[pin_name]
        c.fail(f'"{pin_name}" is neither a {cpu} pin nor one of the bsp board\'s GPIO names')

    flash, regions = _check_flash(c, overlay, _flash_chips(c, peripherals, data_dir))

    boot_table = c.table(overlay, 'bootcore', '')
    c.only(boot_table, {'name', 'version'}, 'bootcore.')
    bootcore = {'name': c.str(boot_table, 'name', 'bootcore.', r'[A-Za-z0-9]{1,8}'),
                'version': c.int(boot_table, 'version', 'bootcore.', 0, 0xFFFF)}

    dsp_table = c.table(overlay, 'dsp', '')
    c.only(dsp_table, {'mask', 'personality', 'stream', 'stream_sha256'}, 'dsp.')
    dsp = {
        'mask': c.int(dsp_table, 'mask', 'dsp.', 0, 0xFFFF),
        'personality': c.str(dsp_table, 'personality', 'dsp.', r'[a-z0-9][a-z0-9-]{0,31}'),
        'stream': c.int(dsp_table, 'stream', 'dsp.', flash['base'],
                        flash['base'] + flash['size'] - 1, required=False),
        'sha256': dsp_table.get('stream_sha256', []),
    }
    rom = bsp.dsp_rom_version(data_dir, cfg, cpu)
    if dsp['mask'] != rom:
        c.fail(f'dsp.mask {dsp["mask"]:#06x} isn\'t the bsp board\'s DSP ROM version '
               f'{rom:#06x}' if isinstance(rom, int) else 'the bsp board has no DSP ROM version')
    if not isinstance(dsp['sha256'], list) or not all(
            isinstance(h, str) and re.fullmatch(r'[0-9a-f]{64}', h) for h in dsp['sha256']):
        c.fail('"dsp.stream_sha256" must be a list of lower-case SHA-256 hex strings')
    if dsp['sha256'] and dsp['stream'] is None:
        c.fail('accepted hashes are listed but "dsp.stream" (its address) is missing')

    audio = _audio(c, overlay, flash)

    lcd = peripherals.get('LCD0')
    if not lcd:
        c.fail(f'bsp board {bsp_name} has no LCD0')
    panel_table = c.table(overlay, 'panel', '')
    c.only(panel_table, {'driver', 'other_drivers', 'backlight', 'width', 'height', 'rotation'}, 'panel.')
    driver = c.str(panel_table, 'driver', 'panel.')
    if driver not in PANELS:
        c.fail(f'panel.driver "{driver}" is unknown (drivers: {", ".join(PANELS)})')
    others = panel_table.get('other_drivers', [])
    if not isinstance(others, list) or not all(o in PANELS for o in others):
        c.fail(f'"panel.other_drivers" must be a list of drivers ({", ".join(PANELS)})')
    if lcd.get('type') not in (driver, *others):
        c.fail(f'panel.driver "{driver}" isn\'t the bsp board\'s LCD0 type "{lcd.get("type")}"')
    backlight = c.str(panel_table, 'backlight', 'panel.')
    if backlight not in BACKLIGHTS:
        c.fail(f'panel.backlight "{backlight}" is unknown (drivers: {", ".join(BACKLIGHTS)})')
    panel = {'driver': driver, 'id': PANELS[driver], 'backlight': backlight}
    for key in ('width', 'height'):
        panel[key] = c.int(panel_table, key, 'panel.', 0, 1024)
    mine = c.int(panel_table, 'rotation', 'panel.', 0, 270, required=False)
    theirs = lcd.get('props', {}).get('rotation')
    if mine is not None and theirs is not None and mine != theirs:
        c.fail(f'panel.rotation = {mine} but the bsp\'s LCD0 has {theirs}')
    panel['rotation'] = mine if mine is not None else theirs or 0
    if panel['rotation'] % 90:
        c.fail(f'panel rotation {panel["rotation"]} isn\'t a multiple of 90')

    pmic_cfg = peripherals.get('PMIC', {})
    pmic_props = pmic_cfg.get('props', {})
    pmic = {'type': pmic_cfg.get('type'), 'addr': pmic_props.get('addr'),
            'revision': pmic_props.get('revision')}
    if not isinstance(pmic['type'], str) or not isinstance(pmic['addr'], int) \
            or not isinstance(pmic['revision'], int):
        c.fail(f'bsp board {bsp_name}: PMIC needs type, addr and revision')

    ram_size = peripherals.get('SDRAM', {}).get('props', {}).get('size')
    if not isinstance(ram_size, int):
        c.fail(f'bsp board {bsp_name} has no SDRAM size')

    kp_out, kp_in, keys = _keypad(c, peripherals, resolve)
    end = _end_key(c, peripherals, resolve)
    if end['key'] not in KEY_NAMES:
        c.fail(f'bsp END_KEY "{end["key"]}" has no FW89 key code')
    roles = _roles(c, overlay, {k[0] for k in keys} | {end['key']})
    adc, battery = _adc(c, cfg, overlay)

    slider, debounce = [], 0
    slider_table = c.table(overlay, 'slider', '', required=False)
    if slider_table is not None:
        c.only(slider_table, {'gpio', 'debounce_ms'}, 'slider.')
        names = slider_table.get('gpio')
        if not isinstance(names, list) or not names or not all(isinstance(n, str) for n in names):
            c.fail('"slider.gpio" must be a non-empty list of GPIO names')
        slider = [(n, resolve(n)) for n in names]
        debounce = slider_table.get('debounce_ms')
        if type(debounce) is not int or not 0 <= debounce <= 1000:
            c.fail('"slider.debounce_ms" must be 0 to 1000')

    card = {}
    card_table = c.table(overlay, 'card', '', required=False)
    if card_table is not None and 'SD_SLOT' not in peripherals:
        c.fail(f'[card] is set but bsp board {bsp_name} has no SD_SLOT')
    if card_table is None and 'SD_SLOT' in peripherals:
        c.fail(f'[card] is missing: bsp board {bsp_name} has an SD_SLOT')
    has_card = 'SD_SLOT' in peripherals
    if card_table is not None:
        c.only(card_table, {'detect', 'detect_needs_power'}, 'card.')
        detect = c.str(card_table, 'detect', 'card.')
        if detect not in CARD_DETECT:
            c.fail(f'"card.detect" = "{detect}" must be one of {", ".join(CARD_DETECT)}')
        needs_power = card_table.get('detect_needs_power')
        if not isinstance(needs_power, bool):
            c.fail('"card.detect_needs_power" must be true or false')
        for pin in ('MMC_CD', 'MMC_VCC_EN'):
            resolve(pin)
        card = {'detect': detect, 'detect_needs_power': needs_power}

    battery_profile = _battery(c, overlay)
    charging = _charging(c, overlay)
    stock_ffs = _stock_ffs(c, overlay, flash, regions)
    hardware_id = c.int(overlay, 'hardware_id', '', 0, 0xFFFF, required=False)
    if cpu not in CHIP_IDS:
        c.fail(f'bsp board {bsp_name}: CPU {cpu} has no SCU_CHIPID value in CHIP_IDS')
    dies = _detect(c, overlay)
    pmic_stock = _pmic_stock(c, overlay)
    exit_region = _exit(c, overlay, regions)
    light = _light(c, overlay, resolve)
    w2182 = peripherals.get('GPU', {}).get('type') == W2182_GPU
    if (light['interlock'] == 'w2182_flash') != w2182:
        c.fail(f'"light.interlock" = "{light["interlock"]}", but bsp board {bsp_name} has '
               f'{"a" if w2182 else "no"} W2182')
    return Board(
        name=name, overlay=path, bsp_name=bsp_name, bsp_files=bsp_files, cpu=cpu,
        hardware_id=hardware_id or 0, ram_size=ram_size, flash=flash, regions=regions,
        bootcore=bootcore, dsp=dsp, audio=audio, panel=panel, pmic=pmic, has_card=has_card,
        gpios=gpios, kp_out=kp_out, kp_in=kp_in, keys=keys, end=end, roles=roles,
        key_names=_key_names(c, overlay, roles),
        adc=adc, adc_battery=battery, slider=slider, slider_debounce_ms=debounce, card=card, battery=battery_profile, charging=charging,
        stock_ffs=stock_ffs, dies=dies, pmic_stock=pmic_stock, exit=exit_region, light=light,
        w2182=w2182, wake_external=_flag(c, overlay, 'sleep', 'wake_external'),
        usb_div2=_flag(c, overlay, 'usb', 'clk48m_div2'), **_radio(c, overlay))
