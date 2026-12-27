#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""What a firmware sends to its display for given display straps, read from its own run (facts only:
doc/hw/sgold-small-panels.md).

    tools/re/stock_panel.py --device siemens-c65 [--strap DISPLAY_CS1=0 ...] FULLFLASH

Boots a copy of FULLFLASH (a stock's, or FW89's own) in pmb887x-emu on DEVICE with the named
[gpio.inputs] levels, in a board file of its own, and prints the words of the display bus up to the
end of the second full frame, one group per line:

    0.2854 r1 16@3 d /8000 /0682 /0101 ...   seconds, RESET level, bits@baud divider, RS (c low, d high)
    0.3011 r1 16@3 c pixels 16900            a run of at least RUN words without a pause

A / is a new select: DIF_CS (GPIO26) went high since the word before. "bridge" marks words for the
bridge itself (GPIO54 low); --direct is for a phone without one (SK65), where GPIO54 isn't that.

Straps are the bsp's pin names (DISPLAY_CS1 = GPIO26, DISPLAY_RESET = GPIO52, DISP_CS2 = GPIO18);
the emulator's own controller doesn't change unless --lcd names another, so the picture is not the
panel's: only the words count. On the Sirius phones the strap is a wire from one of the bridge's
FPDAT pins to DISP_CS1: --device include/siemens-sgl-sirius --wire FPDAT5 sets it (with the board's
HW_DET straps). words() is what a test compares.
"""
import argparse
import itertools
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RUN = 512
KEEP = 4 * RUN
FILL = 8  # no register takes more equal bytes in a row
PAUSE = 0.0009
RS, CS, RESET, BRIDGE_CS = 25, 26, 52, 54
TB = re.compile(r'\[\s*([\d.]+)\] \[DIF\] WRITE\[\d\] [0-9A-F]+: ([0-9A-F]+) \(DIF_TB\)')
PIN = re.compile(r'\[\s*([\d.]+)\] \[GPIO\] WRITE\[\d\] [0-9A-F]+: ([0-9A-F]+) \(GPIO_PIN(\d+)')
REG = re.compile(r'\] \[DIF\] WRITE\[\d\] [0-9A-F]+: ([0-9A-F]+) \(DIF_(CON|BR)\)')


def level(config, before):
    """The level a pin configuration word drives; an input floats to its pull-up or strap."""
    if config & 0x400:  # DIR(OUT)
        return (config >> 9) & 1
    return 1 if before is None else before


def groups(lines, frames=2, direct=False):
    """[(seconds, (reset, bits, br, rs, bridge), [words], count)] of a trace; long runs keep RUN words
    and what follows but fills, up to KEEP, with their length in the last field. A word after a new
    select is negative (-1 - word). Ends after `frames` pixel runs of a full frame."""
    pins = {RS: 1, CS: 1, RESET: 0, BRIDGE_CS: 1}
    if direct:
        del pins[BRIDGE_CS]
    bits, br, out, last, full, selected, before, same = 8, 1, [], -1.0, 0, True, None, 0
    for line in lines:
        if '(DIF_TB)' in line:
            m = TB.match(line)
            if not m:
                continue
            t, word = float(m[1]), int(m[2], 16)
            key = (pins[RESET], bits, br, pins[RS], pins.get(BRIDGE_CS, 1))
            if not out or out[-1][1] != key or t - last > PAUSE:
                full += bool(out) and out[-1][3] >= 128 * 128
                if full >= frames:
                    break
                out.append([t, key, [], 0])
            same = same + 1 if word == before else 0
            if out[-1][3] < RUN or (len(out[-1][2]) < KEEP and same < FILL):
                out[-1][2].append(-1 - word if selected else word)
            before = word
            out[-1][3] += 1
            last, selected = t, False
        elif '[GPIO] WRITE' in line:
            m = PIN.match(line)
            if m and int(m[3]) in pins:
                pin = int(m[3])
                pins[pin] = level(int(m[2], 16), pins[pin])
                selected |= pin == CS and pins[pin] == 1
        elif '(DIF_CON)' in line or '(DIF_BR)' in line:
            m = REG.search(line)
            if m and m[2] == 'BR':
                br = int(m[1], 16)
            elif m and int(m[1], 16) & 0x30000:
                bits = 16 if int(m[1], 16) & 0x80000 else 8
    return out


def words(found):
    """The panel's words without times: [(rs, bits, word)], pixel runs as ('pixels', count)."""
    out = []
    for _, (_, bits, _, rs, bridge), values, count in found:
        if not bridge:
            continue
        if count >= RUN:
            out.append(('pixels', count))
        else:
            out += [(rs, bits, w if w >= 0 else -1 - w) for w in values]
    return out


def bridge_bytes(found):
    """The panel's bytes sent through the S1D13732 (doc/hw/sgold-sirius.md): [(data, byte)], a fill's
    repeated bytes left out."""
    out = []
    for _, (_, _, _, rs, bridge), values, _ in found:
        for w in values if not bridge and not rs else ():
            w = w if w >= 0 else -1 - w
            if w & 0xF000 in (0x1000, 0x3000) and w & 0xF == 0:
                out.append((w >> 12 == 1, w >> 4 & 0xFF))
    runs = [(key, len(list(same))) for key, same in itertools.groupby(out)]
    return [key for key, count in runs if not (key[0] and count > FILL) for _ in range(count)]


def show(found):
    for t, (reset, bits, br, rs, bridge), values, count in found:
        digits = bits // 4
        text = [f'{w:0{digits}x}' if w >= 0 else f'/{-1 - w:0{digits}x}' for w in values]
        body = f'pixels {count} first {text[0]}' if count >= RUN else ' '.join(text)
        yield (f'{t:.4f} r{reset} {bits}@{br} {"d" if rs else "c"}{"" if bridge else " bridge"} {body}')


def write_board(board, device, straps, wire=None, lcd=None):
    """An emulator board file: a phone's with display straps, or an include with a panel of its own."""
    import emu
    device, own = emu.DERIVED.get(device, (device, {}))
    base = os.path.relpath(emu.emulator_boards() / f'{device}.toml', board.parent)
    text = f'[board]\nextends = "{base}"\n'
    if '/' in device:  # an include, which names no phone (the two Sirius phones' common part)
        text += 'vendor = "Siemens"\nmodel = "CX75"\naudio-script = "CX75"\n'
    if wire:
        text += f'\n[peripheral.GIMMICK]\npins = {{ {wire} = "DISP_CS1" }}\n'
    if lcd:
        text += f'\n[peripheral.LCD0]\n{lcd}\n'
    text += '\n[gpio.inputs]\n' + ''.join(f'{k} = {v}\n' for k, v in {**own, **straps}.items())
    board.write_text(text)


def run(flash, device, straps, seconds, name=None, lcd=None, wire=None, keep=None,
        direct=False, serial=None):
    """Boots a copy of the dump and returns groups() of its trace; serial: where to keep its serial log."""
    sys.path.insert(0, str(ROOT / 'tools/emu'))
    import emu
    name = name or f'{ROOT.name}-stock-panel-{os.getpid()}'
    driver = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='stock-panel-') as d:
        copy = Path(d) / 'flash.bin'
        shutil.copyfile(flash, copy)
        board = Path(d) / 'board.toml'
        write_board(board, device, straps, wire, lcd)
        subprocess.run([*driver, 'start', name, '--device', str(board), '--flash', str(copy), '--rw',
                        '--sim', 'none', '--trace-io', 'DIF,GPIO', '--trace-time',
                        *(['--serial'] if serial else [])], check=True,
                       cwd=ROOT, stdout=subprocess.DEVNULL)
        folder = ROOT / 'build/run' / name
        try:
            subprocess.run([*driver, 'wait', name, '--seconds', str(seconds)], check=True, cwd=ROOT,
                           stdout=subprocess.DEVNULL)
            if keep:
                subprocess.run([*driver, 'shot', name, str(keep)], check=True, cwd=ROOT,
                               stdout=subprocess.DEVNULL)
        finally:
            subprocess.run([*driver, 'stop', name], cwd=ROOT, stdout=subprocess.DEVNULL)
        try:
            if serial:
                shutil.copyfile(folder / 'serial.log', serial)
            with (folder / 'trace.log').open(errors='replace') as f:
                return groups(f, direct=direct)
        finally:
            shutil.rmtree(folder, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--device', required=True)
    parser.add_argument('--strap', action='append', default=[], metavar='PIN=LEVEL')
    parser.add_argument('--lcd', help='TOML lines of another [peripheral.LCD0]')
    parser.add_argument('--wire', help='the FPDAT pin of the panel strap (CX75, M75)')
    parser.add_argument('--direct', action='store_true', help='the phone has no serial bridge')
    parser.add_argument('--seconds', type=float, default=2.5)
    parser.add_argument('--shot', type=Path)
    parser.add_argument('--trace', type=Path, help='read this trace instead of running')
    parser.add_argument('fullflash', nargs='?')
    args = parser.parse_args()
    straps = dict(s.split('=', 1) for s in args.strap)
    if args.trace:
        with args.trace.open(errors='replace') as f:
            found = groups(f, direct=args.direct)
    else:
        found = run(args.fullflash, args.device, straps, args.seconds, lcd=args.lcd,
                    wire=args.wire, keep=args.shot, direct=args.direct)
    for line in show(found):
        print(line)
    return 0 if found else 1


if __name__ == '__main__':
    sys.exit(main())
