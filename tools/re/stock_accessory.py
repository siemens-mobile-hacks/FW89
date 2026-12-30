#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How an SGOLD stock tells what is plugged into its connector, read from its own code and its own
run (facts only: doc/hw/sgold-accessory.md).

    tools/re/stock_accessory.py [--check] FULLFLASH...     its code table, one JSON object per file
    tools/re/stock_accessory.py --run [--check] FULLFLASH...  what it does with the lines

A code is one byte: the low nibble is read with AC_TX high, the high one with it low. Bit 0 is
AC_RTS low, bit 1 AC_DCD low, bit 2 AC_CTS low, bit 3 AC_RX high.

The table is a routine; it is executed for all 256 codes in Unicorn (GPL-2.0, optional and not part
of FW89, as in charge_compare.py; without it the tool exits 77). --check compares the headsets' and
the serial cables' codes with HEADSETS and SERIAL below, which test/host/platform holds FW89 to.

--run boots a copy of each dump in pmb887x-emu, puts a stereo and a mono headset in and out, and
reports the writes to the lines' pins, the edges it waits for and how long AC_TX was low. --check
compares them with STEREO and MONO. test/emu/sgold_accessory.py uses the same facts for FW89.
"""
import argparse
import importlib.util
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FLASH, RAM, RET = 0xA0000000, 0x00100000, 0x00200000


def _load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / 'tools/re' / f'{name}.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


stock_light = _load('stock_light')

HEADSETS = {'stereo': [0x39, 0x7D], 'mono': [0x5C, 0x7E]}
SERIAL = [0xCC, 0xEE, 0xFF]
RX, TX, RTS, CTS, DCD = 11, 12, 13, 14, 15
# The last write to each pin while the headset is in, and the edges (of CTS, RTS and DCD) waited for:
# one line's rising edge is the headset gone, the other's both edges are its button.
STEREO = {'pins': {TX: 0x700, RX: 0x100, DCD: 0x100, RTS: 3, CTS: 3}, 'edges': {RTS: 1, CTS: 3}}
MONO = {'pins': {TX: 0x700, RX: 0x100, RTS: 0x100, CTS: 3, DCD: 3}, 'edges': {CTS: 1, DCD: 3}}
# The CF75 has no client for a stereo headset: it reads its code and starts again, for as long as it is in.
REFUSED = {('cf75', 'stereo')}
EDGE_OF = {0xF4000018: (8, RTS), 0xF4100014: (8, CTS), 0xF4100018: (8, DCD)}
SETTLE_S, LOW_S = 0.2, 0.01
LATE_S = 0.0005  # FW89 times the low by its tick, whose interrupt others put off
WRITE = re.compile(r'\[\s*([\d.]+)\] \[(\w+)\]\s+WRITE\[4\] ([0-9A-F]+): ([0-9A-F]+)')

# The two shapes of the routine, up to the first codes it compares (r1 is the code). The second's
# start is also found inside the first.
SHAPES = (
    struct.pack('<4I', 0xE351007D, 0x0A000054, 0xCA000028, 0xE3510055),  # cmp #7D; beq; bgt; cmp #55
    struct.pack('<3I', 0xE351007C, 0x03A0000C, 0x012FFF1E),  # cmp #7C; moveq r0,#12; bxeq
)


def table_routines(data):
    for shape in SHAPES:
        found, at = [], data.find(shape)
        while at >= 0:
            if at % 4 == 0:
                found.append(FLASH + at)
            at = data.find(shape, at + 4)
        if found:
            break
    return found


def table_of(data, at):
    """{power: {type: [codes]}} for the three states the routine knows of the PMIC's supply."""
    import unicorn as uc
    from unicorn import arm_const as arm
    u = uc.Uc(uc.UC_ARCH_ARM, uc.UC_MODE_ARM)
    page = (at - FLASH) & ~0xFFF
    u.mem_map(at & ~0xFFF, 0x2000)
    u.mem_write(at & ~0xFFF, data[page:page + 0x2000])
    u.mem_map(RAM, 0x1000)
    u.mem_map(RET, 0x1000)
    out = {}
    for power in range(3):
        u.mem_write(RAM, bytes([power]) * 0x100)
        types = out[power] = {}
        for code in range(256):
            u.reg_write(arm.UC_ARM_REG_R0, RAM)
            u.reg_write(arm.UC_ARM_REG_R1, code)
            u.reg_write(arm.UC_ARM_REG_LR, RET)
            u.emu_start(at, RET, count=1000)
            if kind := u.reg_read(arm.UC_ARM_REG_R0):
                types.setdefault(kind, []).append(code)
    return out


def table_problems(table):
    out = []
    for types in table.values():
        for kind, name in ((3, 'mono'), (4, 'stereo')):
            if types.get(kind) != HEADSETS[name]:
                out.append(f'{name} codes {types.get(kind)}')
    if table[2].get(5) != SERIAL:
        out.append(f'serial codes {table[2].get(5)}')
    return out


def writes_of(text):
    return [(float(m[1]), int(m[3], 16), int(m[4], 16)) for m in WRITE.finditer(text)]


def sequence_of(writes):
    """What the writes after a plug left: pins, edges waited for, and AC_TX's low pulse."""
    pins, edges, low, start = {}, {}, None, writes[0][0] if writes else 0.0
    settle = 0.0
    for t, a, v in writes:
        if a in EDGE_OF:
            shift, pin = EDGE_OF[a]
            edges[pin] = v >> shift & 7
        pin = (a - 0xF4300020) // 4
        if not RX <= pin <= DCD:
            continue
        if pin == TX and v & 0x600 == 0x400:  # an output, low
            low, settle = t, t - start
        elif pin == TX and low is not None and v & 0x200:
            low, pulse = None, t - low
            pins['low_s'] = round(pulse, 4)
        pins[pin] = v
    if low is not None:
        pins['low_s'] = None
    return {'pins': {k: v for k, v in pins.items() if k != 'low_s'}, 'low_s': pins.get('low_s'),
            'settle_s': round(settle, 4),
            'edges': {k: v for k, v in edges.items() if pins.get(k) == 3}}


def sequence_problems(name, got):
    want, out = {'stereo': STEREO, 'mono': MONO}[name], []
    if got['pins'] != want['pins']:
        out.append(f'{name}: pins ' + ' '.join(f'{k}={v:X}' for k, v in sorted(got['pins'].items())))
    if got['edges'] != want['edges']:
        out.append(f'{name}: edges {got["edges"]}')
    if not got['low_s'] or not LOW_S - LATE_S <= got['low_s'] < 2 * LOW_S:
        out.append(f'{name}: AC_TX low {got["low_s"]} s')
    if not SETTLE_S <= got['settle_s'] < SETTLE_S + 0.1:
        out.append(f'{name}: AC_TX low {got["settle_s"]} s after the plug')
    return out


def device_of(phone, folder):
    """emu.py's --device: a board file with switchable accessory pins for the SK65."""
    if phone != 'sk65':
        return f'siemens-{phone}'
    sys.path.insert(0, str(ROOT / 'tools/emu'))
    import emu  # noqa: E402
    base = os.path.relpath(emu.emulator_boards() / 'siemens-sk65.toml', folder)
    out = Path(folder) / 'sk65-connector.toml'
    out.write_text(f'''[board]
extends = "{base}"

[peripheral.IO_CONNECTOR]
type = "accessory-connector"
props = {{ accessory = "data-cable", unplugged = "none" }}
accessories = {{
	none = {{ AC_RX = 0, AC_CTS = 1, AC_RTS = 1, AC_DCD = 1 }},
	data-cable = {{ AC_RX = 1, AC_CTS = 0, AC_RTS = 0, AC_DCD = 0 }},
	usb-cable = {{
		AC_RX = 0, AC_CTS = 0, AC_RTS = 0, AC_DCD = 0,
		"PMIC:VBUS" = "USB_PORT:VBUS",
		"USB_PORT:DPLUS" = "USB_DPLUS",
		"USB_PORT:DMINUS" = "USB_DMINUS",
	}},
	headset-mono = {{ AC_RX = "AC_TX", AC_CTS = 0, AC_RTS = "AC_TX", AC_DCD = 1 }},
	headset-stereo = {{ AC_RX = "AC_TX", AC_CTS = 1, AC_RTS = 0, AC_DCD = "AC_TX" }},
}}
''')
    return str(out)


def run(path, phone, boot_s, sim, keep=None, order=tuple(HEADSETS)):
    """{'stereo': the writes after the plug, 'mono': ...}, plugged in `order`."""
    name = f'{ROOT.name}-stock-accessory-{phone}-{os.getpid()}'
    emu = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
    quiet = {'cwd': ROOT, 'stdout': subprocess.DEVNULL, 'stderr': subprocess.DEVNULL}
    trace, out = ROOT / 'build/run' / name / 'trace.log', {}

    def plug(accessory):
        before = trace.stat().st_size
        subprocess.run(emu + ['mon', name, 'qom-set /machine/peripheral/IO_CONNECTOR accessory '
                              + accessory], check=True, **quiet)
        subprocess.run(emu + ['wait', name, '--seconds', '2'], check=True, **quiet)
        with trace.open(errors='replace') as f:
            f.seek(before)
            return [w for w in writes_of(f.read()) if w[1] >= 0xF4000000]

    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='stock-accessory-') as d:
        flash = Path(d) / 'flash.bin'
        shutil.copyfile(path, flash)
        try:
            subprocess.run(emu + ['start', name, '--device', device_of(phone, d), '--flash',
                                  str(flash), '--accessory', 'none', '--sim', sim, '--trace-io',
                                  'GPIO,CAPCOM0,CAPCOM1', '--trace-time'], check=True, **quiet)
            subprocess.run(emu + ['wait', name, '--seconds', str(boot_s)], check=True, **quiet)
            for kind in order:
                writes = plug(f'headset-{kind}')
                # From AC_TX taken: before it are the edge's own handlers and the watchdog.
                first = next((i for i, w in enumerate(writes) if w[1] == 0xF4300050), len(writes))
                out[kind] = [w for w in writes[first:]
                             if w[1] in EDGE_OF or RX <= (w[1] - 0xF4300020) // 4 <= DCD]
                plug('none')
        finally:
            subprocess.run(emu + ['stop', name], **quiet)
            if keep and trace.exists():
                shutil.copyfile(trace, Path(keep) / f'{phone}.log')
            shutil.rmtree(trace.parent, ignore_errors=True)
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--run', action='store_true', help='record the stock in the emulator')
    parser.add_argument('--boot-seconds', type=float, default=25,
                        help='phone seconds from the start to the first headset (default 25)')
    parser.add_argument('--sim', default='virtual', help="emu.py's; none for the SP65")
    parser.add_argument('--order', nargs='+', choices=HEADSETS, default=list(HEADSETS),
                        help='the headsets in the order they are plugged in')
    parser.add_argument('--keep', help='folder for the whole traces')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    if not args.run and not importlib.util.find_spec('unicorn'):
        print('Unicorn is not installed (optional, not part of FW89): nothing was compared')
        return 77
    failed = 0
    for path in args.fullflash:
        phone = stock_light.phone_of(path)
        result, problems = {'file': str(path), 'phone': phone}, []
        if not args.run:
            data = Path(path).read_bytes()
            at = table_routines(data)
            result['routine'] = [f'{a:08X}' for a in at]
            if len(at) == 1:
                table = table_of(data, at[0])
                result['types'] = {p: {k: ' '.join(f'{c:02X}' for c in v) for k, v in sorted(t.items())}
                                   for p, t in table.items() if p != 1 or t != table[0]}
                problems = table_problems(table)
            else:
                problems = ['code table not found']
        elif phone:
            for kind, writes in run(path, phone, args.boot_seconds, args.sim, args.keep,
                                    args.order).items():
                got = sequence_of(writes)
                result[kind] = {'pins': {k: f'{v:X}' for k, v in sorted(got['pins'].items())},
                                'edges': got['edges'], 'low_s': got['low_s'],
                                'settle_s': got['settle_s']}
                bad = sequence_problems(kind, got)
                if (phone, kind) not in REFUSED:
                    problems += bad
                elif not bad:
                    problems.append(f'{kind}: accepted')
        else:
            problems = ['phone not recognised']
        result['problems'] = problems
        print(json.dumps(result), flush=True)
        failed += bool(problems)
    return 1 if args.check and failed else 0


if __name__ == '__main__':
    sys.exit(main())
