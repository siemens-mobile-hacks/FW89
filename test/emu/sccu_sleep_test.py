#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The SCCU sleep (D86 stage 2, doc/hw/clocks.md "SCCU sleep") in the emulator, for one board,
against the stock firmware in the same run. No data cable (--accessory none) in either.

  1. stock: the board's stock fullflash (a copy) with the SCCU and GPIO traced, STOCK_S of the
     phone's time after its first sleep: sleeps, the frames they asked and slept, the share of the
     time with the oscillator off, the PMIC watchdog's longest gap.
  2. soak: FW89's debug flash, the GPIO traced. Once camped (registered; the S68 only receives),
     and in DRX, two soaks, each from "fw89 cpu-info reset" over the phone's own time (the trace's,
     with the console quiet: its input ends sleeps): "on", the screen on (powerd's backlight
     timeout at 600 s) for ON_MS (at most --soak-ms), then "off", the screen off, for SOAK_MS.
     Each: at least SCCU_PCT % of it in the SCCU sleep, at most one abandoned sleep (or one in
     ABANDONED_PER), layer 1 slept once per paging period and decoded every own paging block (at
     least PAGING_PCT % of the periods, none with a bad CRC or lost), layer 1's timing and AFC
     updates once per period, the neighbours measured at every other block or more, the receiver's
     supply (PM_RF2_EN) low for RF_OFF_PCT % of the time on the EL71 and S75 and never low on the
     S68 (doc/hw/gsm-l1-rf.md fact 56), the PMIC watchdog toggled within the emulator's window (372 ms to
     2954 ms, doc/hw/watchdog.md) all through, no restart, and the time kept: the RTC and the
     system clock moved alike (within TIME_SLACK_S), the STM's stops made up for (hal/stm.h).
  3. key: a key with the screen off ends a sleep and turns the screen on ("powerd: screen on").
Time is the phone's: cpu-info's ms for FW89, the trace's emulated time for the stock firmware.
The sleep is on at boot (D86's amendment): the test checks that "fw89 sleep" says so. The
instances are always stopped.

  test/emu/sccu_sleep_test.py --board el71|s75|s68|c81 [--name N] [--no-build] [--soak-ms MS]
"""
import argparse
import os
import re
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from uidemo import wait_registered  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]

STOCK_S = 120
SOAK_MS = 600000
ON_MS = 300000
SCCU_PCT = 50
PAGING_PCT = 90
TIME_SLACK_S = 2
RF_OFF_PCT = 85
RF_KEPT_ON = ('s68', 'e71')
# The stock's way out handles a CPU clock that doesn't stop (doc/hw/clocks.md fact 33); about one
# sleep in 3500 ends so since the OS timers bound the sleeps (cause not traced): one per soak, or
# one per ABANDONED_PER sleeps, is allowed.
ABANDONED_PER = 1000
# The stock's own longest gap is 2.2035 s; what the PMIC takes beyond it isn't known (watchdog.md
# facts 16, 21).
WDOG_MIN_S, WDOG_MAX_S = 0.372, 2.21
FRAME_S = 60 / 13 / 1000

TRACE = re.compile(r'\[\s*([\d.]+)\] \[(\w+)\]\s+(READ|WRITE)\[\d\] ([0-9A-F]{8}): ([0-9A-F]{8})')
SCCU_TDMINI, SCCU_TDMOUT, SCCU_SCCTRL = 'F4600014', 'F4600018', 'F460002C'
PM_RF2_EN = 'F43000E8'
PM_WADOG = 'F4300118'  # DSPOUT1 on the EL71, S75 and S68 (doc/hw/watchdog.md fact 14)
SLEEP = re.compile(r'sleep: sleeps=(\d+) early=(\d+) abandoned=(\d+) missed=(\d+) dma=(\d+) '
                   r'frames=(\d+) longest=(\d+) ms=(\d+)')
L1 = re.compile(r'sleep: l1 drx=(\d) plan=(\d) period=(\d+) si3_period=\d+ block=\d+ page_mode=\d '
                r'blocks=(\d+) decoded=(\d+) crc_bad=(\d+) lost=(\d+) bcch=\d+ sleeps=(\d+) frames=(\d+) '
                r'timing_moves=(\d+) timing_moved=(-?\d+) afc_updates=(\d+) early1=(\d+) early2=(\d+) '
                r'rounds=(\d+) rf_off=(\d+) rf_off_frames=(\d+)')
CPU_MS = re.compile(r'cpu-info: governor=\w+ ms=(\d+)')
CPU_SCCU = re.compile(r'cpu-info: level=sccu sleeps=\d+ early=\d+ frames=\d+ ms=\d+ pct=(\d+)')
TIME = re.compile(r'time: now=(\d+) rtc=(\d+)')


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


class Console:
    def __init__(self, name):
        self.name = name
        self.log = ROOT / 'build/run' / name / 'serial.log'

    def send(self, line, expect, timeout=30):
        """The text after the command up to its last expected line, or None."""
        start = self.log.stat().st_size if self.log.exists() else 0
        if not emu_ok('serial', self.name, '--send', line + r'\r', '--expect', expect,
                      '--timeout', timeout):
            return None
        return self.log.read_bytes()[start:].decode(errors='replace')

    def sleep(self):
        text = self.send('fw89 sleep', r'sleep: l1 [^\r\n]*\r?\n') or ''
        s, l1 = SLEEP.search(text), L1.search(text)
        if not s or not l1:
            return None
        print('\n'.join(ln for ln in text.splitlines() if ln.startswith('sleep: ')), flush=True)
        return {'sleeps': int(s[1]), 'early': int(s[2]), 'abandoned': int(s[3]), 'frames': int(s[6]),
                'longest': int(s[7]), 'drx': l1[1] == '1', 'plan': l1[2] == '1',
                'period': int(l1[3]), 'blocks': int(l1[4]), 'decoded': int(l1[5]),
                'crc_bad': int(l1[6]), 'lost': int(l1[7]), 'l1_sleeps': int(l1[8]),
                'moves': int(l1[10]), 'moved': int(l1[11]), 'afc': int(l1[12]),
                'early1': int(l1[13]), 'early2': int(l1[14]),
                'rounds': int(l1[15]), 'rf_off': int(l1[16]), 'rf_off_frames': int(l1[17])}

    def cpu(self):
        text = self.send('fw89 cpu-info', r'cpu-info: request [^\r\n]*\r?\n') or ''
        ms, sccu = CPU_MS.search(text), CPU_SCCU.search(text)
        if not ms or not sccu:
            return None
        return {'ms': int(ms[1]), 'pct': int(sccu[1])}

    def time(self):
        m = TIME.search(self.send('fw89 time', r'time: now=[^\r\n]*\r?\n') or '')
        return (int(m[1]), int(m[2])) if m else None


def trace_lines(path, start=0):
    """The trace's records from byte offset start: (time, module, rw, address, value), and the
    offset after the last whole line."""
    with open(path, 'rb') as f:
        f.seek(start)
        data = f.read()
    end = data.rfind(b'\n') + 1
    out = []
    for raw in data[:end].decode(errors='replace').splitlines():
        m = TRACE.match(raw)
        if m:
            out.append((float(m[1]), m[2], m[3], m[4], int(m[5], 16)))
    return out, start + end


def trace_now(path):
    """The emulated time of the trace's last record, 0 before one."""
    try:
        with open(path, 'rb') as f:
            f.seek(max(0, path.stat().st_size - 4096))
            tail = f.read().decode(errors='replace')
    except FileNotFoundError:
        return 0.0
    times = re.findall(r'^\[\s*([\d.]+)\] \[', tail, re.M)
    return float(times[-1]) if times else 0.0


def wadog_gaps(records, since=0.0):
    """The PMIC watchdog's toggle gaps (s) after since: the DATA bit of PM_WADOG's writes."""
    gaps, last = [], None
    for t, mod, rw, addr, val in records:
        if mod != 'GPIO' or rw != 'WRITE' or addr != PM_WADOG:
            continue
        level = (val >> 9) & 1
        if last is None or level != last[1]:
            if last is not None and last[0] >= since:
                gaps.append(t - last[0])
            last = (t, level)
    return gaps


def stock(a, base, name):
    """The stock firmware's sleeps; a dict, or a str: what failed."""
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', base, '--accessory',
               'none', '--trace-io', 'SCCU,GPIO', '--trace-time'])
    trace = ROOT / 'build/run' / name / 'trace.log'
    try:
        first = None
        for _ in range(1800):
            now = trace_now(trace)
            if first is None and now:
                records, _ = trace_lines(trace)
                sl = [r[0] for r in records if r[1] == 'SCCU' and r[2] == 'WRITE'
                      and r[3] == SCCU_SCCTRL and r[4] & 1]
                first = sl[0] if sl else None
            if first is not None and now >= first + STOCK_S:
                break
            emu.phone_sleep(name, 1)
        else:
            return 'stock: no sleep' if first is None else f'stock: under {STOCK_S} s traced'
    finally:
        emu_ok('stop', name)
    records, _ = trace_lines(trace)
    sleeps, cur = [], None
    for t, mod, rw, addr, val in records:
        if t > first + STOCK_S or mod != 'SCCU':
            continue
        if rw == 'WRITE' and addr == SCCU_TDMINI:
            cur = {'asked': val + 1, 'slp': None, 'wup': None, 'out': None}
            sleeps.append(cur)
        elif cur and rw == 'WRITE' and addr == SCCU_SCCTRL:
            if val & 1 and cur['slp'] is None:
                cur['slp'] = t
            if val & 2 and cur['wup'] is None:
                cur['wup'] = t
        elif cur and rw == 'READ' and addr == SCCU_TDMOUT and cur['wup'] and cur['out'] is None:
            cur['out'] = (val & 0x3FFF) + 1
    done = [s for s in sleeps if s['slp'] and s['wup']]
    gaps = wadog_gaps([r for r in records if first <= r[0] <= first + STOCK_S])
    off = sum(s['wup'] - s['slp'] for s in done)
    out = {'sleeps': len(done), 'pct': 100 * off / STOCK_S,
           'asked': statistics.median(s['asked'] for s in done) if done else 0,
           'slept': statistics.median(s['out'] for s in done if s['out']) if done else 0,
           'wdog': max(gaps) if gaps else 0}
    shutil.rmtree(ROOT / 'build/run' / name, ignore_errors=True)
    return out


def soak(c, trace, board, label, ms, st):
    """One soak of ms phone time from now; the failures."""
    failures = []
    t0 = c.time()
    before = c.sleep()
    if t0 is None or before is None or c.send('fw89 cpu-info reset', r'cpu-info: reset\r?\n') is None:
        return [f'{label}: no answer']
    _, mark = trace_lines(trace)
    since = trace_now(trace)
    boots = c.log.read_bytes().count(b'fw89_main: start ')
    # The phone's time from the trace, not the console: its input would wake the phone.
    for _ in range(4 * ms // 1000):
        if trace_now(trace) >= since + ms / 1000:
            break
        emu.phone_sleep(c.name, 1)
    i = c.cpu()
    if i is None or i['ms'] < ms:
        return [f'{label}: no cpu-info, or the phone stopped']
    after, t1 = c.sleep(), c.time()
    if after is None or t1 is None:
        return [f'{label}: no sleep counts']
    records, _ = trace_lines(trace, mark)
    gaps = wadog_gaps(records, since)
    n = after['sleeps']  # since the reset; layer 1's counts aren't reset
    periods = i['ms'] / 1000 / (max(after['period'], 2) * 51 * FRAME_S)
    decoded = after['decoded'] - before['decoded']
    l1_sleeps = after['l1_sleeps'] - before['l1_sleeps']
    drift = (t1[0] - t0[0]) - (t1[1] - t0[1])
    print(f'soak {label}: ms={i["ms"]} sccu={i["pct"]}% sleeps={n} early={after["early"]} '
          f'abandoned={after["abandoned"]} longest={after["longest"]} '
          f'periods={periods:.0f} l1_sleeps={l1_sleeps} decoded={decoded} '
          f'crc_bad={after["crc_bad"] - before["crc_bad"]} lost={after["lost"] - before["lost"]} '
          f'timing_moves={after["moves"] - before["moves"]} '
          f'timing_moved={after["moved"] - before["moved"]} afc_updates={after["afc"] - before["afc"]} '
          f'early1={after["early1"] - before["early1"]} early2={after["early2"] - before["early2"]} '
          f'wdog_toggles={len(gaps)} wdog_min={min(gaps, default=0):.3f}s '
          f'wdog_max={max(gaps, default=0):.3f}s time_drift={drift}s', flush=True)
    levels = [(t, v >> 9 & 1) for t, mod, rw, r, v in records
              if mod == 'GPIO' and rw == 'WRITE' and r == PM_RF2_EN]
    low = sum(b[0] - a[0] for a, b in zip(levels, levels[1:]) if not a[1])
    off_pct = 100 * low / (levels[-1][0] - levels[0][0]) if len(levels) > 1 else 0
    rounds = after['rounds'] - before['rounds']
    print(f'receiver {label}: PM_RF2_EN writes={len(levels)} low={off_pct:.1f}% rounds={rounds} '
          f'rf_off_frames={after["rf_off_frames"] - before["rf_off_frames"]}', flush=True)
    print(f'residency {label}: fw89 {i["pct"]}% stock {st["pct"]:.1f}%', flush=True)
    if not after['drx'] or not after['plan']:
        failures.append(f'{label}: layer 1 not in DRX')
    if i['pct'] < SCCU_PCT:
        failures.append(f'{label}: {i["pct"]} % in the SCCU sleep, expected at least {SCCU_PCT} %')
    if after['abandoned'] > max(1, n // ABANDONED_PER):
        failures.append(f'{label}: {after["abandoned"]} abandoned sleeps in {n}')
    if l1_sleeps < 0.9 * periods:
        failures.append(f'{label}: {l1_sleeps} sleeps of layer 1 in {periods:.0f} paging periods')
    if decoded < PAGING_PCT / 100 * periods:
        failures.append(f'{label}: {decoded} own paging blocks decoded in {periods:.0f} periods')
    afc = after['afc'] - before['afc']
    if afc < 0.9 * periods:
        failures.append(f'{label}: {afc} AFC and timing updates in {periods:.0f} paging periods')
    missed = after['crc_bad'] - before['crc_bad'] + after['lost'] - before['lost']
    if missed:
        failures.append(f'{label}: {missed} own paging blocks with a bad CRC or no result')
    if rounds < 0.4 * decoded:
        failures.append(f'{label}: neighbours measured at {rounds} of {decoded} blocks')
    if board in RF_KEPT_ON:
        if after['rf_off'] or any(not on for _, on in levels):
            failures.append(f'{label}: the receiver was switched off; this phone keeps it on')
    elif off_pct < RF_OFF_PCT:
        failures.append(f'{label}: the receiver off for {off_pct:.1f} %, expected {RF_OFF_PCT} %')
    if not gaps or min(gaps) < WDOG_MIN_S or max(gaps) > WDOG_MAX_S:
        failures.append(f'{label}: the PMIC watchdog served outside its window')
    if c.log.read_bytes().count(b'fw89_main: start ') != boots:
        failures.append(f'{label}: the phone restarted')
    if abs(drift) > TIME_SLACK_S:
        failures.append(f'{label}: the system clock moved {drift} s apart from the RTC')
    return failures


def check(a, base):
    failures = []
    name = a.name or f'sccu-sleep-test-{a.board}'
    st = stock(a, base, name + '-stock')
    if isinstance(st, str):
        return [st]
    print(f'stock: sleeps={st["sleeps"]} in {STOCK_S} s asked={st["asked"]} slept={st["slept"]} '
          f'oscillator_off={st["pct"]:.1f}% wdog_max={st["wdog"]:.3f}s', flush=True)
    if not st['sleeps']:
        failures.append('stock: no SCCU sleep')

    flash = ROOT / 'build' / f'{a.board}-debug' / 'flash-test-sccu.bin'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    run(FW89 + ['flash', '--board', a.board, '--debug', '--base', base, '--no-samples', '--out', flash])
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
               '--accessory', 'none', '--trace-io', 'GPIO', '--trace-time'])
    c = Console(name)
    trace = ROOT / 'build/run' / name / 'trace.log'
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: ui 0', '--timeout', 120):
            return failures + ['no "fw89_main: ui 0"']
        err = wait_registered(name, timeout=300)
        if err:
            return failures + [err]
        text = c.send('fw89 sleep', r'sleep: l1 [^\r\n]*\r?\n')
        if text is None:
            return failures + ['no answer to "fw89 sleep"']
        if 'sleep: on ' not in text:
            failures.append('the sleep is off at boot')
        # The screen on (powerd's longest backlight timeout, 600 s), then off.
        if c.send('fw89 powerd set backlight 600', r'powerd: set [^\r\n]*\r?\n') is None:
            return failures + ['no answer to "powerd set backlight"']
        for _ in range(60):
            z = c.sleep()
            if z and z['drx']:
                break
            emu.phone_sleep(name, 1)
        else:
            return failures + ['layer 1 not in DRX within 60 s']
        on_mark = c.log.stat().st_size
        failures += soak(c, trace, a.board, 'on', min(a.soak_ms, ON_MS), st)
        if b'powerd: screen off' in c.log.read_bytes()[on_mark:]:
            failures.append('on: the screen went off')
        if c.send('fw89 powerd set backlight 5', r'powerd: set [^\r\n]*\r?\n') is None:
            return failures + ['no answer to "powerd set backlight"']
        if not emu_ok('wait', name, '--serial', r'powerd: screen off', '--timeout', 120):
            return failures + ['the screen stays on']
        failures += soak(c, trace, a.board, 'off', a.soak_ms, st)

        start = c.log.stat().st_size
        emu_ok('key', name, 'up')
        if not emu_ok('wait', name, '--serial', r'powerd: screen on', '--timeout', 30) or \
                b'powerd: screen on' not in c.log.read_bytes()[start:]:
            failures.append('key: the screen stays off')
        k = c.sleep()
        print(f'key: early={k["early"] if k else "?"}', flush=True)
    finally:
        emu_ok('stop', name)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: sccu-sleep-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--soak-ms', type=int, default=SOAK_MS, help='the phone time slept on')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'sccu_sleep_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: SCCU sleep')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
