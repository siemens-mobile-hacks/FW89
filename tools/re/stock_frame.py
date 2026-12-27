#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How an SGOLD stock sends its pixels: the accesses to the DMA controller, the DIF and the panel's pins
around each transfer, recorded in the emulator (doc/hw/sgold-s66-peripherals.md "Frames by DMA").

  tools/re/stock_frame.py FULLFLASH --device siemens-s66 --name N [--seconds 30] [--trace FILE]

Prints each kind of transfer once with its number: the writes from the panel's last command to the start,
those from the terminal count to the next command, the times between, and the sizes. --trace reads a trace
of an earlier run instead."""
import argparse
from collections import OrderedDict
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402

LINE = re.compile(r'\[\s*([\d.]+)\] \[\w+\]\s+(WRITE|READ)\[\d\] ([0-9A-F]{8}): ([0-9A-F]+)')
DMAC, DIF, GPIO = 0xF3000000, 0xF1B00000, 0xF4300000
DIF_NAMES = {0x00: 'CLC', 0x10: 'CON', 0x14: 'BR', 0x20: 'TB', 0x24: 'RB', 0x34: 'TXFCON', 0x30: 'RXFCON', 0x38: 'FSTAT',
             0x48: 'IMSC', 0x4C: 'RIS', 0x54: 'ICR', 0x58: 'ISR', 0x5C: 'DMAE'}
CHANNEL = {0: 'SRC', 4: 'DST', 8: 'LLI', 0xC: 'CONTROL', 0x10: 'CONFIG'}


def name(address, pins):
    at = address - DMAC
    if 0x100 <= at < 0x200:
        return f'CH{(at - 0x100) >> 5}_{CHANNEL.get(at & 0x1F, hex(at & 0x1F))}'
    if 0 <= at < 0x100:
        return {8: 'TC_CLEAR', 0x10: 'ERR_CLEAR', 0x30: 'DMAC_CONFIG'}.get(at, f'DMAC_{at:02X}')
    if DIF <= address < DIF + 0x1000:
        return 'DIF_' + DIF_NAMES.get(address - DIF, f'{address - DIF:02X}')
    if GPIO + 0x20 <= address < GPIO + 0x20 + 4 * 114:
        pin = (address - GPIO - 0x20) // 4
        return f'GPIO{pin}' if pin in pins else None
    return None


def transfers(trace, pins):
    """[(start time, channel, control words, before, after, end time, next command's time)]"""
    before, out, open_ = [], [], None
    lli = {}
    for line in trace:
        m = LINE.match(line)
        if not m or m[2] == 'READ':
            continue
        t, address, value = float(m[1]), int(m[3], 16), int(m[4], 16)
        what = name(address, pins)
        if not what:
            continue
        if open_ and open_['end'] is None:
            if what == 'TC_CLEAR' and value & 1 << open_['channel']:
                open_['end'] = t
            elif what == 'DIF_TB':
                open_['words'] += 1
            else:
                open_['during'].append(f'{what}={value:X}')
            continue
        if open_ and what == 'DIF_TB':
            open_['next'] = t
            out.append(open_)
            open_ = None
            before = []
        elif open_:
            open_['after'].append((what, value))
        if re.fullmatch(r'CH\d_CONFIG', what) and value & 1 and lli.get(what[:3] + '_DST') == DIF + 0x20:
            open_ = {'start': t, 'channel': int(what[2]), 'config': value, 'before': before, 'after': [],
                     'during': [], 'end': None, 'words': 0, 'control': lli.get(what[:3] + '_CONTROL')}
            before = []
            continue
        if what.startswith('CH'):
            lli[what] = value
        if what == 'DIF_TB':
            before = [(what, value)]
        elif not open_:
            before.append((what, value))
    return out


def show(items):
    hidden = re.compile(r'CH\d_(SRC|LLI)')
    return ' '.join(n + ('=*' if hidden.fullmatch(n) or n == 'DIF_TB' else f'={v:X}') for n, v in items)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('fullflash', type=Path, nargs='?')
    p.add_argument('--device')
    p.add_argument('--name')
    p.add_argument('--seconds', type=float, default=30)
    p.add_argument('--trace', type=Path)
    p.add_argument('--pins', default='18,25,26,54,55,58')
    a = p.parse_args()
    trace = a.trace
    if not trace:
        run = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
        subprocess.run([*run, 'start', a.name, '--device', a.device, '--flash', str(a.fullflash), '--sim', 'none', '--gsm',
                        'off', '--trace-io', 'DMAC,DIF,GPIO', '--trace-time'], check=True, stdout=subprocess.DEVNULL)
        try:
            emu.phone_sleep(a.name, a.seconds)
        finally:
            subprocess.run([*run, 'stop', a.name], check=False, stdout=subprocess.DEVNULL)
        trace = ROOT / 'build/run' / a.name / 'trace.log'
    with trace.open(errors='replace') as lines:
        found = transfers(lines, {int(x) for x in a.pins.split(',')})
    if not found:
        sys.exit('no transfer by DMA to the DIF in the trace')
    kinds = OrderedDict()
    for t in found:
        kinds.setdefault((t['channel'], t['config'], (t['control'] or 0) & 0x7FFFF000, show(t['before']), show(t['after'])),
                         []).append(t)
    print(f'{len(found)} transfers, {len(kinds)} kinds')
    for (channel, config, control, before, after), ts in kinds.items():
        words = sorted({t['words'] for t in ts})
        us = [1e6 * (t['end'] - t['start']) for t in ts]
        print(f'{len(ts)} x channel {channel} config {config:X} control {control:08X}, pixels {words[:8]}, '
              f'{min(us):.0f} to {max(us):.0f} us, last {1e9 * (ts[-1]["next"] - ts[-1]["end"]):.0f} ns to the next word')
        print(f'  before: {before}\n  after:  {after}')
        during = sorted({d for t in ts for d in t['during']})
        if during:
            print('  during: ' + ' '.join(during[:12]))


if __name__ == '__main__':
    main()
