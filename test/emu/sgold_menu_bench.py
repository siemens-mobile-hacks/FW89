#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Main-menu cursor moves on the SGOLD flash image, timed by the phone (doc/hw/sgold-ui-speed.md).

  test/emu/sgold_menu_bench.py --board s66|s65 --name N [--no-build] [--mhz 104,26] [--moves 8]
                               [--profile] [--interval S] [--top N] [--no-memory-timing] [--navigation]

Boots the image on a copy of the board's fullflash with PMB887X_MEMORY_TIMING=1, caps the
CPU in Settings > Processor at each --mhz (a fresh copy and boot each), opens the main menu and moves its cursor right --moves
times. Every move prints the image's own "ui-stats:" line (ui/port/port_nuttx.c), and a summary
line per clock:

  bench: 104 MHz moves 8 handle 10.1 wait 18.0 render 30.2 flush 29.1 total 87.4 ms (medians)

--profile samples the guest PC through the QEMU monitor between each key and its ui-stats line
and prints the hottest functions of the image's ELF (`prof: MHZ pct name`). The emulator's memory
model is about 8 times faster than the S66's NOR and SDRAM line fills (doc/emu-gaps), so the
phone spends more of each move on memory than these figures show.
--navigation also prints timings for opening the menu, entering Settings, scrolling down
seven rows and back up three, opening Apps and returning to Settings (fresh boot at each --mhz).
"""
import argparse
import bisect
import collections
import os
from pathlib import Path
import re
import socket
import statistics
import subprocess
import sys
import tempfile
import time

from sgold_shell import default_apps, Console, EMU, ROOT, monitor, require, run, wait
sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402

STATS = re.compile(r'ui-stats: key (\S+) handle ([\d.]+) wait ([\d.]+) render ([\d.]+) '
                   r'flush ([\d.]+) total ([\d.]+) ms px (\d+) areas (\d+) cpu (\d+) MHz')
FIELDS = ('handle', 'wait', 'render', 'flush', 'total')
# Settings > Processor's rows, top to bottom (ui/sdk: FW89_SYSTEM_SETTING_CPU_MAX_MHZ).
RATES = (208, 104, 52, 26)
OUTSIDE = '<outside linked code>'


class Monitor:
    def __init__(self, name):
        self.s = socket.socket(socket.AF_UNIX)
        self.s.settimeout(60)
        self.s.connect(str(ROOT / 'build/run' / name / 'mon.sock'))
        self.read()

    def read(self):
        buf = b''
        while not buf.endswith(b'(qemu) '):
            chunk = self.s.recv(65536)
            if not chunk:
                break
            buf += chunk
        return buf.decode(errors='replace')

    def cmd(self, line):
        self.s.sendall(line.encode() + b'\n')
        return self.read()

    def pc(self):
        """Stopped, QEMU has the exact PC (a running read charges leaf code to its caller)."""
        self.cmd('stop')
        regs = self.cmd('info registers')
        self.cmd('cont')
        m = re.search(r'R15=([0-9a-f]{8})', regs)
        return int(m.group(1), 16) if m else None

    def close(self):
        self.s.close()


def symbols(elf):
    out = subprocess.run(['arm-none-eabi-nm', '-n', str(elf)], capture_output=True, text=True,
                         check=True).stdout
    addrs, names = [], []
    for line in out.splitlines():
        p = line.split(' ', 2)
        if len(p) == 3 and p[1] in 'tTwW' and not p[2].startswith('$'):
            addrs.append(int(p[0], 16))
            names.append(p[2])
    return addrs, names


def key(con, k, measure=False):
    mark = len(con.text())
    # wait() reads the guest clock over the monitor, which accepts one client.
    monitor(con.name, f'sendkey {k} 100')
    wait(con, r'sgold: \w+ release', mark)
    if measure:
        print(wait(con, STATS, mark).group(0), flush=True)
    time.sleep(.4)


def set_cap(con, mhz):
    """Home > menu > Settings > Processor > the rate (from the default 208); back home with End."""
    # # opens the grid's Settings slot wherever the cursor is; Processor is row 8.
    for k in ['kp_enter', 'kp_divide'] + ['down'] * 7 + ['kp_enter']:
        key(con, k)
    step = RATES.index(mhz) - RATES.index(208)
    mark = len(con.text())
    for _ in range(abs(step)):
        key(con, 'down' if step > 0 else 'up')
    key(con, 'kp_enter')
    wait(con, rf'cpu: run=\d+ idle=[\d.]+ cap={mhz} by=cap', mark, 30)
    key(con, 'f4')
    time.sleep(2)


def moves(mon, con, a, syms, mhz):
    rows, samples = [], collections.Counter()
    for _ in range(a.moves):
        mark = len(con.text())
        mon.cmd('sendkey right 100')
        deadline = time.monotonic() + 60
        while True:
            m = STATS.search(con.text(), mark)
            if m:
                break
            require(time.monotonic() < deadline, 'no ui-stats line after a move')
            if a.profile:
                pc = mon.pc()
                if pc is not None:
                    samples[pc] += 1
                time.sleep(a.interval)
            else:
                time.sleep(.05)
        rows.append(dict(zip(FIELDS, map(float, m.group(2, 3, 4, 5, 6)))) |
                    {'px': int(m.group(7)), 'areas': int(m.group(8)), 'cpu': int(m.group(9))})
        print(m.group(0), flush=True)
        time.sleep(.6)
    med = {f: statistics.median(r[f] for r in rows) for f in FIELDS}
    px = statistics.median(r['px'] for r in rows)
    print(f'bench: {mhz} MHz moves {len(rows)} ' +
          ' '.join(f'{f} {med[f]:.1f}' for f in FIELDS) + f' ms px {px:.0f} (medians)', flush=True)
    require(all(r['cpu'] == mhz for r in rows), f'not at {mhz} MHz: {rows}')
    if samples:
        addrs, names = syms
        by = collections.Counter()
        for pc, c in samples.items():
            i = bisect.bisect_right(addrs, pc) - 1
            by[names[i] if i >= 0 else OUTSIDE] += c
        total = sum(samples.values())
        print(f'prof: {mhz} {total} samples', flush=True)
        for sym, c in by.most_common(a.top):
            print(f'prof: {mhz} {100 * c / total:5.1f}% {sym}', flush=True)
    return med


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', choices=['s66', 's65'], required=True)
    p.add_argument('--name', required=True)
    p.add_argument('--base', type=Path)
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--mhz', default='104,26')
    p.add_argument('--moves', type=int, default=8)
    p.add_argument('--profile', action='store_true')
    p.add_argument('--navigation', action='store_true')
    p.add_argument('--interval', type=float, default=0.002)
    p.add_argument('--top', type=int, default=30)
    p.add_argument('--no-memory-timing', action='store_true')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'skipped {a.board}: FW89_FULLFLASH_{a.board.upper()} is not set')
        return 0
    if not a.no_memory_timing:
        os.environ['PMB887X_MEMORY_TIMING'] = '1'
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold')
    out = ROOT / 'build/sgold'
    syms = symbols(out / 'fw89-sgold.elf') if a.profile else None
    for mhz in map(int, a.mhz.split(',')):
        with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
            flash = Path(directory) / 'guest.bin'
            package(a.board, Path(base).read_bytes(),
                    (out / 'fw89-sgold.img').read_bytes(), flash)
            default_apps(flash)
            subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
            run(*EMU, 'start', a.name, '--device', f'siemens-{a.board}', '--flash', flash, '--rw',
                '--serial', '--sim', 'none')
            mon = None
            try:
                con = Console(a.name)
                wait(con, 'fw89_main: ui 0', timeout=180)
                wait(con, 'input: END released', timeout=60)
                time.sleep(3)
                if mhz != 208:
                    set_cap(con, mhz)
                key(con, 'kp_enter', a.navigation)
                time.sleep(2)
                mon = Monitor(a.name)
                moves(mon, con, a, syms, mhz)
                mon.close()
                mon = None
                if a.navigation:
                    for k in ['kp_divide'] + ['down'] * 7 + ['up'] * 3 + ['kp_enter', 'f2']:
                        key(con, k, True)
                key(con, 'f4')
            finally:
                if mon:
                    mon.close()
                subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
    print(f'PASS {a.board}: menu bench')
    return 0


if __name__ == '__main__':
    sys.exit(main())
