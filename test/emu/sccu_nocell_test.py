#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""SCCU sleep with GSM on and no network (doc/sleep.md "Without a cell"), and the cell that comes
into reach afterwards.

The emulator can't switch its cell on in a run, so the receiver is detuned instead: a wrong band
code (hal/src/rf/rf.c BAND_CODE, the E71's rf_bright.c RX_BAND) for the cell's band, written through
the emulator's gdb server before the phone starts its radio. Every search then runs whole and hears
nothing. The right code back is the cell in reach.

  1. pauses: the screen off, PAUSES pauses between two searches, by the trace: each as long as the
     stock's (30 s), at least SLEEP_PCT % of it with the oscillator off (the stock: 90 to 93 %), no
     sleep with the receiver's supply on (EL71, S75), the PMIC watchdog within its window, the
     clock right.
     With --sim pin the phone doesn't search: one rest of REST_S instead, and no step 3.
  2. key: a key ends a sleep and turns the screen on.
  3. cell: the next search finds it, and the phone sleeps between its paging blocks.
The time is the trace's: the phone's STM stands still in a sleep.

  test/emu/sccu_nocell_test.py --board el71|e71|s75|s68|c81 [--sim virtual|none|pin] [--name N]
      [--no-build]
"""
import argparse
import os
import re
import socket
import subprocess
import sys
import time

from sccu_off_test import sleeping
from sccu_sleep_test import (Console, EMU, FW89, PM_RF2_EN, RF_KEPT_ON, ROOT, SCCU_SCCTRL,
                             SCCU_TDMINI, TIME_SLACK_S, WDOG_MAX_S, WDOG_MIN_S, emu, emu_ok, run,
                             trace_lines, trace_now, wadog_gaps)

PAUSES = 2
PAUSE_S = (28, 33)
SLEEP_PCT = 80
REST_S = 60
SEARCH_S = 1.5  # the phone is awake at most a few ticks at a time in a pause
MAX_FRAMES = 459
# A pause and a search. The S68's emulated dump has no receive calibration: some 70 channels of noise
# pass for cells and are tried, 30 s a search (11 s on the others).
CYCLE_S = 65
FOUND_S = 100  # the rest of a search that passed the cell by, a pause and a search
STUCK_S = 300  # of the host's, without a new line in the trace
DCS1800, CODE, DEAF = 1, 2, 1
SIM = {'virtual': [], 'none': ['--sim', 'none'], 'pin': ['--sim-pin1', '1234']}


class Gdb:
    """The emulator's gdb server for one write: the phone stands still meanwhile."""

    def __init__(self, name):
        self.name = name
        self.path = ROOT / 'build/run' / name / 'gdb.sock'

    def command(self, sock, text):
        body = text.encode()
        sock.sendall(b'$' + body + b'#%02x' % (sum(body) & 0xFF))
        data = b''
        while not re.search(rb'\$[^#]*#..', data):
            chunk = sock.recv(4096)
            if not chunk:
                break
            data += chunk
        sock.sendall(b'+')
        return re.search(rb'\$([^#]*)#', data)[1].decode() if b'#' in data else ''

    def write(self, addr, was, value):
        """Until the byte there is WAS: right after the start the flash isn't mapped yet."""
        for _ in range(100):
            if self.swap(addr, was, value):
                return True
            time.sleep(0.05)
        return False

    def swap(self, addr, was, value):
        self.path.unlink(missing_ok=True)
        emu.monitor(self.name, f'gdbserver unix:{self.path},server=on,wait=off')
        with socket.socket(socket.AF_UNIX) as sock:
            sock.settimeout(60)
            sock.connect(str(self.path))
            self.command(sock, '?')
            found = self.command(sock, f'm{addr:x},1') == f'{was:02x}'
            if found:
                self.command(sock, f'M{addr:x},1:{value:02x}')
                found = self.command(sock, f'm{addr:x},1') == f'{value:02x}'
            self.command(sock, 'D')
        emu.monitor(self.name, 'gdbserver none')
        emu.monitor(self.name, 'cont')
        return found


def until(trace, seconds, done, step=2):
    """done()'s first true answer, asked every STEP seconds of the trace's time, or None after
    SECONDS of it."""
    since = asked = trace_now(trace)
    moved, last = time.monotonic(), since
    while time.monotonic() - moved < STUCK_S:
        now = trace_now(trace)
        if now != last:
            moved, last = time.monotonic(), now
        if now >= asked + step:
            asked = now
            answer = done()
            if answer:
                return answer
            if now >= since + seconds:
                return None
        time.sleep(0.2)
    return None


def band_code(board):
    """The address of the receiver's band codes in the image."""
    table = 'RX_BAND' if board == 'e71' else 'BAND_CODE'
    elf = ROOT / 'build' / f'{board}-debug' / f'fw89-{board}.elf'
    out = subprocess.run(['arm-none-eabi-nm', elf], capture_output=True, text=True, check=True).stdout
    found = re.findall(rf'^([0-9a-f]{{8}}) \w {table}$', out, re.M)
    return int(found[0], 16) if len(found) == 1 else None


def pauses(records, searches=True):
    """The pauses as (start, end, the sleeps in it as (start, end, frames)): the whole ones between
    two searches, or all of them."""
    sleeps, cur = [], None
    for t, mod, rw, addr, val in records:
        if mod != 'SCCU' or rw != 'WRITE':
            continue
        if addr == SCCU_TDMINI:
            cur = [None, None, val + 1]
        elif addr == SCCU_SCCTRL and cur:
            if val & 1 and cur[0] is None:
                cur[0] = t
            if val & 2 and cur[0] is not None:
                cur[1] = t
                sleeps.append(tuple(cur))
                cur = None
    groups = []
    for s in sleeps:
        if groups and s[0] - groups[-1][-1][1] < SEARCH_S:
            groups[-1].append(s)
        else:
            groups.append([s])
    # The first began before the trace's mark, the last isn't over.
    return [(g[0][0], g[-1][1], g) for g in (groups[1:-1] if searches else groups)]


def check(a):
    name = a.name or f'sccu-nocell-{a.board}'
    base = os.environ[f'FW89_FULLFLASH_{a.board.upper()}']
    flash = ROOT / 'build' / f'{a.board}-debug' / f'{name}.bin'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    code = band_code(a.board)
    if code is None:
        return 'the band codes are not in the image'
    run(FW89 + ['flash', '--board', a.board, '--debug', '--base', base, '--no-samples', '--out', flash])
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
               '--accessory', 'none', *SIM[a.sim], '--trace-io', 'SCCU,GPIO', '--trace-time'])
    c = Console(name)
    trace = c.log.parent / 'trace.log'
    gdb = Gdb(name)
    try:
        if not gdb.write(code + DCS1800, CODE, DEAF):
            return 'the receiver was not detuned'
        if not emu_ok('wait', name, '--serial', 'fw89_main: ui 0', '--timeout', 120):
            return 'boot'
        if not c.send('fw89 powerd set backlight 5', 'powerd: set'):
            return 'backlight'
        if not emu_ok('wait', name, '--serial', 'powerd: screen off', '--timeout', 120):
            return 'screen off'
        t0 = c.time()
        _, mark = trace_lines(trace)
        records, searches = [], a.sim != 'pin'

        def enough():
            records[:], _ = trace_lines(trace, mark)
            found = pauses(records, searches)
            if not searches:  # one rest, without an end
                return found if found and found[-1][1] - found[-1][0] >= REST_S else None
            return found if len(found) >= PAUSES else None

        found = until(trace, CYCLE_S * (PAUSES + 2), enough, step=5)
        t1 = c.time()
        if not found:
            return f'{len(pauses(records))} pauses with sleep between two searches, not {PAUSES}' if searches \
                else f'no {REST_S} s of rest'
        level, high = None, []
        for t, mod, rw, addr, val in records:
            if mod == 'GPIO' and rw == 'WRITE' and addr == PM_RF2_EN and (val >> 9 & 1) != level:
                level = val >> 9 & 1
                if level:
                    high.append([t, float('inf')])
                elif high:
                    high[-1][1] = t
        for (start, end, sleeps), after in zip(found, [p[0] for p in found[1:]] + [None]):
            pct = 100 * sum(s[1] - s[0] for s in sleeps) / (end - start)
            longest = max(s[2] for s in sleeps)
            search = f' search={after - end:.1f}s' if after else ''
            print(f'pause: {end - start:.1f}s asleep={pct:.1f}% sleeps={len(sleeps)} '
                  f'longest={longest}{search}', flush=True)
            if searches and not PAUSE_S[0] <= end - start <= PAUSE_S[1]:
                return f'a pause of {end - start:.1f} s'
            if pct < SLEEP_PCT:
                return f'{pct:.1f} % of a pause asleep, expected {SLEEP_PCT} %'
            if longest > MAX_FRAMES:
                return f'a sleep of {longest} frames'
            if a.board not in RF_KEPT_ON and \
                    any(h[0] < s[1] and h[1] > s[0] for s in sleeps for h in high):
                return 'a sleep with the receiver on'
        gaps = wadog_gaps(records)
        if not gaps or min(gaps) < WDOG_MIN_S or max(gaps) > WDOG_MAX_S:
            return f'the PMIC watchdog served outside its window: {min(gaps, default=0)} to {max(gaps, default=0)} s'
        if not t0 or not t1 or abs((t1[0] - t0[0]) - (t1[1] - t0[1])) > TIME_SLACK_S:
            return 'the system clock and the RTC moved apart'
        state = c.sleep()
        if not state or state['drx']:
            return 'the phone camped without a cell'

        if not sleeping(name):
            return 'no sleep before the key'
        start = c.log.stat().st_size
        emu.key(name, 'up')
        if not emu_ok('wait', name, '--serial', 'powerd: screen on', '--timeout', 30) or \
                b'powerd: screen on' not in c.log.read_bytes()[start:]:
            return 'the key left the screen off'
        print('key: screen on', flush=True)
        if not searches:
            return None

        if not gdb.write(code + DCS1800, DEAF, CODE):
            return 'the receiver was not tuned again'
        since, start = trace_now(trace), c.log.stat().st_size
        if not until(trace, FOUND_S, lambda: b'telephony: serving arfcn' in c.log.read_bytes()[start:]):
            return f'the cell in reach not found within {FOUND_S} s'
        print(f'cell: found after {trace_now(trace) - since:.0f}s', flush=True)
        if a.sim == 'none':  # no IMSI, no paging block of its own
            return None
        # The attach and its READY timer (44 s) come before the paging blocks alone.
        if not until(trace, 120, lambda: (c.sleep() or {}).get('drx'), step=5):
            return 'no DRX on the cell'
        return None
    finally:
        emu_ok('stop', name)
        flash.unlink(missing_ok=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'])
    parser.add_argument('--sim', default='virtual', choices=list(SIM),
                        help='a SIM, none, or one that waits for its PIN')
    parser.add_argument('--name')
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    failure = check(args)
    print(f'FAIL {args.board}: {failure}' if failure else f'PASS {args.board}: sleep without a cell')
    sys.exit(bool(failure))
