#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""S66/S65 flash image: the key click and the switch-off's dark screen, read from the emulator's trace.

  test/emu/sgold_click_off.py --board s66|s65|cx70 --name N [--base FULLFLASH] [--no-build]

Key clicks switched on in Settings > Sound, three key presses each write the stocks' click to the
PMIC (doc/hw/pmic.md "S66 and S65 key click"): 44 = 62, 46 = 67, 42 with bit 3 set over its route.
Then End on the home screen and Switch off: before the PMIC's POWER write (0E = 14) the panel gets a
black frame, the stocks' LR38826 switch-off words with their waits, and its reset held low
(doc/hw/sgold-s66-peripherals.md "Switch-off").
"""
import argparse
import collections
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from sgold_shell import Console, EMU, ROOT, monitor, require, run, wait
sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

TIME = r'\[\s*([0-9.]+)\] '
DIF_TB = re.compile(TIME + r'\[DIF\] WRITE\[\d\] F1B00020: ([0-9A-F]+) ')
RESET_LOW = re.compile(TIME + r'\[GPIO\] WRITE\[4\] F43000F0: ([0-9A-F]{8})')
PMIC = re.compile(TIME + r'\[PMIC\] WRITE\[1\] ([0-9A-F]{2}): ([0-9A-F]{2})')
WINDOW = [0xef90, 0x0983, 0x0800, 0x0baf, 0x0a00, 0x0500, 0x0600, 0x0700]
# The S66v34 and S65v58 stocks' words, each with the wait after it in ms.
OFF = [(0xef00, 0), (0x7e04, 58), (0xefb0, 0), (0x5a48, 0), (0xef00, 0), (0x7f01, 60),
       (0xefb0, 0), (0x64ff, 0), (0x6500, 0), (0xef00, 0), (0x7f01, 60), (0xe262, 92),
       (0xe202, 60), (0xefb0, 0), (0xbc02, 0), (0xef00, 0), (0x7f01, 18), (0xe200, 18),
       (0x8000, 0), (0xe204, 18), (0xe200, 18), (0xe100, 18), (0xefb0, 0), (0xbc00, 0),
       (0xef00, 0), (0x7f01, 60)]
PIXELS = 132 * 176


def press(name, con, key, ms=100):
    mark = len(con.text())
    monitor(name, f'sendkey {key} {ms}')
    wait(con, r'sgold: \w+ release', mark)
    time.sleep(.4)


def clicks(trace, offset):
    """(44, 46, 42) of each key click among the PMIC writes after byte offset."""
    with open(trace, 'rb') as f:
        f.seek(offset)
        writes = [(int(m.group(2), 16), int(m.group(3), 16))
                  for line in f if b'[PMIC]' in line
                  for m in [PMIC.search(line.decode(errors='replace'))] if m]
    out, i = [], 0
    while i + 2 < len(writes):
        a, b, c = writes[i:i + 3]
        if (a[0], b[0], c[0]) == (0x44, 0x46, 0x42) and c[1] & 0x08:
            out.append((a[1], b[1], c[1]))
            i += 3
        else:
            i += 1
    return out


def switch_off(trace):
    """The panel's last words, the reset and the POWER write, as the trace ends with them."""
    words = collections.deque(maxlen=PIXELS + len(WINDOW) + len(OFF))
    reset = power = None
    with open(trace, 'rb') as f:
        for raw in f:
            if b'F1B00020' in raw:
                m = DIF_TB.search(raw.decode(errors='replace'))
                if m:
                    words.append((float(m.group(1)), int(m.group(2), 16)))
            elif b'F43000F0' in raw and b'WRITE' in raw:
                m = RESET_LOW.search(raw.decode())
                if m and not int(m.group(2), 16) & 0x200:
                    reset = float(m.group(1))
            elif b'[PMIC] WRITE[1] 0E: 14' in raw:
                power = float(PMIC.search(raw.decode()).group(1))
    words = list(words)
    off = words[-len(OFF):]
    frame = words[len(WINDOW):len(WINDOW) + PIXELS]
    print(f'switch-off: window {" ".join(f"{w:04X}" for _, w in words[:len(WINDOW)])}, '
          f'{sum(1 for _, w in frame if w == 0)} black pixels, then '
          f'{" ".join(f"{w:04X}" for _, w in off)}', flush=True)
    require([w for _, w in words[:len(WINDOW)]] == WINDOW, 'no full-screen window before the off')
    require(all(w == 0 for _, w in frame), 'the last frame is not black')
    require([w for _, w in off] == [w for w, _ in OFF], 'not the stocks\' LR38826 off words')
    for (t, _), (later, _), (_, ms) in zip(off, off[1:], OFF):
        require(later - t >= ms / 1000 * .95, f'{ms} ms wait missing: {later - t:.4f} s')
    require(power is not None, 'no POWER write 0E = 14')
    require(reset is not None and off[-1][0] < reset < power,
            f'panel reset not held low between the off words and POWER: {reset} {power}')
    print(f'switch-off: first word {power - off[0][0]:.3f} s, reset {1000 * (power - reset):.2f} ms '
          'before 0E = 14', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', choices=['s66', 's65', 'cx70'], required=True)
    p.add_argument('--name', required=True)
    p.add_argument('--base', type=Path)
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'skipped {a.board}: FW89_FULLFLASH_{a.board.upper()} is not set')
        return 0
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176')
    out = ROOT / 'build/sgold-132x176'
    trace = ROOT / 'build/run' / a.name / 'trace.log'
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        flash = Path(directory) / 'guest.bin'
        package(a.board, Path(base).read_bytes(), (out / 'fw89-sgold-132x176.img').read_bytes(),
                flash)
        subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
        run(*EMU, 'start', a.name, '--device', f'siemens-{a.board}', '--flash', flash, '--rw',
            '--serial', '--sim', 'none', '--trace-io', 'PMIC,GPIO,DIF', '--trace-time')
        try:
            con = Console(a.name)
            wait(con, 'fw89_main: ui 0', timeout=240)
            wait(con, 'input: END released', timeout=60)
            emu.phone_sleep(a.name, 3)
            # Menu, Settings (#), Sound, Key clicks on.
            for k in ('kp_enter', 'kp_divide', 'kp_enter', 'down', 'down', 'kp_enter'):
                press(a.name, con, k)
            emu.phone_sleep(a.name, 1)
            mark = trace.stat().st_size
            for k in ('down', 'up', 'down'):
                press(a.name, con, k)
            emu.phone_sleep(a.name, 2)
            got = clicks(trace, mark)
            print(f'clicks: {len(got)}: ' + ' '.join(f'44={g:02X} 46={t:02X} 42={m:02X}'
                                                    for g, t, m in got), flush=True)
            require(len(got) == 3, f'3 key presses made {len(got)} clicks')
            require(all((g, t) == (0x62, 0x67) for g, t, _ in got), 'not the stocks\' click')
            require('audiod: key click' not in con.text(), 'key click error')
            # Home, End's menu, Switch off.
            press(a.name, con, 'f4')
            emu.phone_sleep(a.name, 1)
            press(a.name, con, 'f4')
            press(a.name, con, 'kp_enter')
            wait(con, 'power: off', timeout=60)
            pid = int((trace.parent / 'pid').read_text())
            deadline = emu.PhoneDeadline(a.name, 30)
            while not deadline.expired():
                try:
                    os.kill(pid, 0)
                except ProcessLookupError:
                    break
                time.sleep(.2)
            require('power: display off' not in con.text(), 'display off failed')
        finally:
            subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
    switch_off(trace)
    print(f'PASS {a.board}: key click and switch-off')
    return 0


if __name__ == '__main__':
    sys.exit(main())
