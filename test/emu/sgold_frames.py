#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How FW89 sends its frames on an SGOLD phone, against its stock (doc/hw/sgold-s66-peripherals.md "All
16 phones"), from the register trace.

  test/emu/sgold_frames.py [--phone s66] [--base FULLFLASH] [--image IMG] --name N [--no-build]

Boots the debug image, scrolls the menu while the clock's cap goes up to 208 MHz and back until one
change has fallen into a frame, and runs "fw89 ui-bench". Then every area must have gone by DMA channel 1
with the stock's writes in the stock's order, a full one in the stock's time, nothing may touch the DIF or
the controller while it runs, and the idle wait may not divide the clock by 4 under it.
tools/re/stock_frame.py on the phone's stock shows the same lines for comparison."""
import argparse
from collections import Counter
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from sgold_shell import Console, EMU, FAULT, ROOT, SGOLD_KEYS, require, run, wait
sys.path[:0] = [str(ROOT), str(ROOT / 'tools/emu'), str(ROOT / 'tools/re')]
import emu  # noqa: E402
import stock_frame  # noqa: E402
from tools.boardgen import boardgen  # noqa: E402
from tools.sgold.full import package  # noqa: E402

START = ['DIF_TXFCON=101', 'CH1_SRC', 'CH1_DST=F1B00020', 'CH1_LLI', 'CH1_CONTROL', 'CH1_CONFIG=C900',
         'DIF_DMAE=1', 'DIF_ISR=1']
# phone: (a full frame's milliseconds at its stock's rate, pixels)
FRAME = dict.fromkeys(('s66', 's65', 'sp65', 'cx65', 'cx70', 'm65', 'sk65', 'c75', 'me75'), (28.6, 132 * 176))
FRAME |= dict.fromkeys(('c65', 'c6v', 'c72'), (41.6, 130 * 130)) | {
    'sl65': (31.2, 130 * 130), 'cf75': (37.8, 128 * 160), 'cx75': (14.3, 132 * 176), 'm75': (14.3, 132 * 176)}
HALT = {'CH1_CONFIG=4C901', 'CH1_CONFIG=6C901', 'CH1_CONFIG=C901'}  # bit 17: it still holds data
CON2 = 0xF45000AC


def check(trace, phone):
    pins = {25, 26, 54, 55, 58}
    with trace.open(errors='replace') as lines:
        found = stock_frame.transfers(lines, pins)
    require(len(found) > 30, f'only {len(found)} transfers by DMA')
    halted = 0
    for t in found:
        writes = [n if n in ('CH1_SRC', 'CH1_LLI', 'CH1_CONTROL') else f'{n}={v:X}' for n, v in t['before']]
        require(writes[-8:] == START, f'at {t["start"]:.6f} s not the stock\'s start: {writes}')
        require((t['channel'], t['config']) == (1, 0xC901), 'not the stock\'s channel and configuration')
        require(t['control'] & 0x7FFFF000 in (0x14281000, 0x14241000), f'control {t["control"]:08X}')
        require(set(t['during']) <= HALT, f'at {t["start"]:.6f} s during a frame: {t["during"][:4]}')
        halted += bool(t['during'])
        require(t['end'], 'a transfer without its terminal count')
    # The stock's times leave out nothing: the wire's 16 bits a pixel.
    ms, pixels = FRAME[phone]
    times = Counter(round(1e3 * (t['end'] - t['start']), 1) for t in found if not t['during'])
    # A transfer ends with its interrupt's first write here, which other interrupts can put off.
    full = sorted(t for t in times.elements() if t > ms * .9)
    require(full, f'no full frame: the longest area takes {max(times)} ms, the stock\'s {ms} ms')
    typical = full[len(full) // 2]
    require(abs(typical - ms) < .2, f'a full area takes {typical} ms, a frame of the stock {ms} ms')
    require(full[-1] < ms + 1, f'a full area took {full[-1]} ms, a frame of the stock {ms} ms')
    spans = iter((t['start'], t['end']) for t in found)
    span, deep, waits = next(spans), 0, 0
    with trace.open(errors='replace') as lines:
        for line in lines:
            m = stock_frame.LINE.match(line)
            if not m or m[2] != 'WRITE' or int(m[3], 16) != CON2:
                continue
            at = float(m[1])
            while span and at > span[1]:
                span = next(spans, None)
            if not span:
                break
            # At the very end the channel has switched itself off and its interrupt waits.
            if span[0] < at < span[1] - 10e-6:
                waits += 1
                deep += int(m[4], 16) & 0x1300 == 0x1300
    require(halted, 'no clock change fell into a frame')
    require(waits and not deep, f'{deep} of {waits} clock changes under DMA divide by 4')
    print(f'frames: {phone}: {len(found)} areas by DMA as the stock starts them, a full one {typical} ms, '
          f'{halted} held for the 208 MHz change, idle at / 2 under them')


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--board', choices=['s66'], default='s66')
    p.add_argument('--phone', default='s66')
    p.add_argument('--base', type=Path)
    p.add_argument('--image', type=Path, default=ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img')
    p.add_argument('--name', required=True)
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--bench-only', action='store_true', help='print ui-bench\'s figures, check nothing')
    a = p.parse_args()
    base = a.base or os.environ.get('FW89_FULLFLASH_' + a.phone.upper())
    if not base:
        print(f'skipped: FW89_FULLFLASH_{a.phone.upper()} not set')
        sys.exit(77)
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    con = Console(a.name)

    def ask(text, answer, timeout=60):
        at = len(con.text())
        emu.serial_send(a.name, f'fw89 {text}\r'.encode())
        wait(con, answer, at, timeout)
        return re.search(answer, con.text()[at:])

    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        flash = Path(directory) / 'flash.bin'
        package(a.phone, Path(base).read_bytes(), a.image.read_bytes(), flash)
        trace = [] if a.bench_only else ['--trace-io', 'DMAC,DIF,GPIO,CGU', '--trace-time']
        try:
            run(*EMU, 'start', a.name, '--device', f'siemens-{boardgen.R65_BSP.get(a.phone, a.phone)}', '--flash',
                flash, '--rw', '--serial', '--sim', 'none', '--gsm', 'off', *trace)
            wait(con, r'fw89_main: ui 0', timeout=90)
            emu.phone_sleep(a.name, 4)
            run(*EMU, 'key', a.name, SGOLD_KEYS['NAV_CENTER'])
            emu.phone_sleep(a.name, 1)
            # The menu scrolls all the time while the console changes the clock.
            scrolling = None if a.bench_only else subprocess.Popen(
                [*EMU, 'key', a.name, *[SGOLD_KEYS['NAV_DOWN']] * 2000], cwd=ROOT, stdout=subprocess.DEVNULL)
            for i in range(0 if a.bench_only else 300):
                at = len(con.text())
                emu.serial_send(a.name, f'fw89 cpu max {104 if i & 1 else 208}\r'.encode())
                wait(con, r'cpu: run=\d+', at, 20)
                if i % 20 == 19 and re.search(r'F3000130: 000[46]C901', (con.log.parent / 'trace.log').read_text(
                        errors='replace')):
                    break
            if scrolling:
                scrolling.terminate()
                scrolling.wait()
            at = len(con.text())
            ask('ui-bench', r'ui-bench: heap[^\r\n]*', 120)
            print(re.search(r'ui-bench: full[^\r\n]*', con.text()[at:])[0])
            text = con.text()
            require(not re.search(FAULT, text), 'firmware fault')
            require(not re.search(r'display: (DMA timeout|no DMA)', text), 'the display\'s DMA failed')
        finally:
            subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
    if not a.bench_only:
        check(con.log.parent / 'trace.log', a.phone)
        print(f'PASS {a.phone}: frames by DMA as the stock')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, StopIteration) as exc:
        sys.exit(f'FAIL {exc!r}')
