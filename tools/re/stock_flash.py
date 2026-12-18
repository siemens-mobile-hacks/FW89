#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The flash chips a stock firmware identifies, read from a fullflash (raw, read only, facts only:
doc/hw/flash-chips.md).

    tools/re/stock_flash.py FULLFLASH...           one JSON object per file
    tools/re/stock_flash.py --check FULLFLASH...   also check the phone's board against them

Finds the stock's table of (type, vendor, device) records its identification looks the probed IDs
up in (doc/hw/nor-flash.md facts 20-23): the 16-entry SGOLD2 table, the 11-entry SGOLD table of
layout A and the 8-entry one of layout B. --check fails when the phone's FW89 board (boards/*.toml
`[detect] flash`, boardgen's SGOLD dies) would refuse a chip of its stock's table that FW89's NOR
driver programs, in the layout the board's flash map has: FW89 must start wherever the stock does
(D84 amendment 2026-12-16). It prints the chips it compared (CHECKED) and each one it could not
(UNCHECKED, with the reason), and also fails when a dump has more than one table or a supported
phone had no chip compared.
"""
import argparse
import json
import re
import struct
import sys
import tomllib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from stock_identity import Verdict, identity, report  # noqa: E402

BASE = 0xA0000000
ROOT = Path(__file__).resolve().parents[2]
VENDORS = {0x0089, 0x0020, 0x0001, 0x00EC, 0x0022}
ANCHOR = struct.pack('<2I', 0x0089, 0x880D)
# Size (log2 bytes) and CFI command set of the table's chips where a source gives them
# (flash-chips.md fact 3): the emulator's parts with their datasheets, the stock's size code.
KNOWN = {
    (0x0089, 0x880D, 0): (25, 0x0001),
    (0x0089, 0x881C, 0): (25, 0x0001),
    (0x0089, 0x8819, 0): (25, 0x0001),
    (0x0089, 0x887E, 0): (26, 0x0200),
    (0x0020, 0x8819, 0): (26, 0x0200),
    (0x0001, 0x227E, 0x2230): (25, 0x0002),
}
DRIVABLE = {0x0001, 0x0200, 0x0002}


def chip_tables(data):
    """Every run of at least three (type, vendor, device) records that holds 0089:880D."""
    found = []
    start = 0
    while (i := data.find(ANCHOR, start)) >= 0:
        start = i + 1
        if i % 4:
            continue
        first = i - 4
        while first >= 12:
            t, v, d = struct.unpack_from('<3I', data, first - 12)
            if v in VENDORS and t < 0x40 and d & 0xFFFF:
                first -= 12
            else:
                break
        records, off = [], first
        while off + 12 <= len(data):
            t, v, d = struct.unpack_from('<3I', data, off)
            if v not in VENDORS or t >= 0x40 or not d & 0xFFFF:
                break
            # A device word over 0xFFFF carries the second ID word (AMD, Samsung) in its low half.
            dev, dev2 = (d >> 16, d & 0xFFFF) if d > 0xFFFF else (d, 0)
            records.append({'type': t, 'vendor': v, 'device': dev, 'device2': dev2})
            off += 12
        if len(records) >= 3:
            found.append({'address': f'{BASE + first:08X}', 'chips': records})
    return found


def scan(path):
    data = Path(path).read_bytes()
    bootcore, model = identity(data)
    return {'file': str(path), 'bootcore': bootcore, 'model': model, 'tables': chip_tables(data)}


def die_spec(text):
    """A [detect] die: "VVVV:DDDD <n>M" or "* <n>M" -> (vendor or None, device, size_log2)."""
    if text == 'none':
        return None
    m = re.fullmatch(r'(\*|([0-9A-Fa-f]{4}):([0-9A-Fa-f]{4})) (\d+)M', text)
    size = (int(m.group(4)) << 20).bit_length() - 1
    return (None, None, size) if m.group(1) == '*' else (int(m.group(2), 16), int(m.group(3), 16), size)


def board_sets(model):
    """The die sets (CS0, CS2) the phone's FW89 board accepts, None if FW89 has no such board."""
    name = model.lower()
    toml = ROOT / 'boards' / f'{name}.toml'
    if toml.exists():
        sets = tomllib.loads(toml.read_text())['detect']['flash']
        return [tuple(die_spec(d) for d in (s + ['none'])[:2]) for s in sets]
    sys.path.insert(0, str(ROOT / 'tools'))
    from boardgen import boardgen
    if name not in boardgen.R65:
        return None
    text = (ROOT / 'tools/boardgen/boardgen.py').read_text()
    pair = re.search(r"sk65_dies\[\] = \{',\s*'\s*\{\.cs = \{\{\.size_log2 = 25, \.any_id = 1\}, "
                     r"\{\.size_log2 = 25, \.any_id = 1\}", text)
    single = re.search(r"r65_dies\[\] = \{',\s*'\s*\{\.cs = \{\{\.size_log2 = 25, \.any_id = 1\}\}",
                       text)
    any32 = (None, None, 25)
    if name == 'sk65':
        return [(any32, any32)] if pair else []
    return [(any32, None)] if single else []


def accepts(sets, cs0, cs2):
    def fits(want, die):
        if want is None or die is None:
            return want is None and die is None
        return want[2] == die[2] and (want[0] is None or (want[0], want[1]) == die[:2])
    return any(fits(s[0], cs0) and fits(s[1], cs2) for s in sets)


def chip_name(chip):
    return f'{chip["vendor"]:04X}:{chip["device"]:04X}' + \
        (f':{chip["device2"]:04X}' if chip['device2'] else '')


def check(result):
    """(verdict, whether FW89 has a board for the phone): the phone's board against its stock's
    table."""
    if not result['model'] or not result['tables']:
        return Verdict([], [], [f'{result["file"]}: no model or no chip table']), False
    sets = board_sets(result['model'])
    if sets is None:
        return Verdict([], [f'{result["model"]}: no FW89 board'], []), False
    if len(result['tables']) > 1:
        where = ', '.join(t['address'] for t in result['tables'])
        return Verdict([], [], [f'{result["model"]}: {len(result["tables"])} chip tables '
                                f'({where}), --check reads one']), True
    checked, unchecked, problems = [], [], []
    total = max(sum(1 << d[2] for d in s if d) for s in sets)
    for chip in result['tables'][0]['chips']:
        name = chip_name(chip)
        known = KNOWN.get((chip['vendor'], chip['device'], chip['device2']))
        if not known:
            unchecked.append(f'{name}: size and command set unknown')
            continue
        if known[1] not in DRIVABLE:
            unchecked.append(f'{name}: command set {known[1]:04X}, not FW89\'s NOR driver\'s')
            continue
        # A die larger than the board's map is the open point of flash-chips.md.
        if 1 << known[0] > total:
            unchecked.append(f'{name}: {1 << (known[0] - 20)} MiB, larger than the board\'s map')
            continue
        die = (chip['vendor'], chip['device'], known[0])
        # In the layout of the board's own map: one die of its size, or two halves of it.
        layouts = [(die, None)] + ([(die, die)] if known[0] == 25 else [])
        if any(accepts(sets, *layout) for layout in layouts):
            checked.append(name)
        else:
            problems.append(f'{result["model"]}: board refuses {chip["vendor"]:04X}:'
                            f'{chip["device"]:04X} ({1 << (known[0] - 20)} MiB), in its stock\'s table')
    return Verdict(checked, unchecked, problems), True


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    failed = False
    for path in args.fullflash:
        result = scan(path)
        print(json.dumps(result), flush=True)
        if args.check:
            failed |= report(path, *check(result))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
