#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The idle phone's wake-ups in the emulator (doc/power-wakeups.md), for one board.

FW89's debug flash, booted with the serial console; once registered on the emulator's cell and
SETTLE_MS later:
  1. on: the screen on and static (powerd's backlight timeout at its longest), "fw89 wakeups
     reset", then SOAK_MS of the phone's own time: the OS timers that expired, by owner, and the
     interrupts, per second.
  2. off: the backlight timeout at its shortest, the screen off, the same.
Each phase fails if the timers woke the phone more than --max-rate times a second (the ticks in
which any timer expired), or (--strict) if an owner not in ALLOWED expired, or one in it more
often than its period allows. Owners are
named by task, or by function from the image's ELF. The instance is always stopped.

  test/emu/wakeups_test.py --board el71|s75|s68|c81 [--name N] [--no-build] [--soak-ms MS]
                           [--max-rate R] [--strict] [--json FILE]
"""
import argparse
import json
import os
import re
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

SETTLE_MS, SOAK_MS = 15000, 60000
# The periodic wake-ups the stock has too (doc/power-wakeups.md, "What stays periodic"): owner to
# the most expiries a minute in each phase. The watchdog's check every 2.2 s, the battery
# reading every 5 s, the clock's minute while the screen is lit (and LVGL's redraw for it), the
# log's batch of the test's own console lines, telephony's one summary 30 s after its start.
# The GSM stack's one is inferred to be the packet service's READY timer (44 s after the last
# packet).
# Dark, the UI's few are LVGL's refresh after an event (S68: 2 a minute, inferred to be the
# status bar's signal level; doc/power-wakeups.md), not a tick, and at most one for the
# watchdog's liveness ping (every 3 min to an idle client, so 0.006/s).
ALLOWED = {
    'watchdog': {'on': 30, 'off': 30},
    'powerd:thread': {'on': 14, 'off': 14},
    # Lit: the minute's tick and LVGL's refresh for it; a 61 s phase can hold two minutes.
    'ui:ui_thread': {'on': 6, 'off': 3},
    'logs': {'on': 2, 'off': 2},
    'fw89_main:report_thread': {'on': 1, 'off': 1},
    'gsm:stack_thread': {'on': 1, 'off': 0},
}

HEAD = re.compile(r'wakeups: ms=(\d+) instants=(\d+)')
TIMER = re.compile(r'wakeups: timer (\S+)=(\d+)')
IRQ = re.compile(r'wakeups: irq (\d+)=(\d+)')


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


def symbols(elf):
    """Address -> function name, from the image's ELF."""
    out = subprocess.run(['arm-none-eabi-nm', '-C', str(elf)], capture_output=True, text=True)
    table = {}
    for line in out.stdout.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in 'tTwW':
            table.setdefault(int(parts[0], 16) & ~1, parts[2])
    return table


class Console:
    def __init__(self, name):
        self.name = name
        self.log = ROOT / 'build/run' / name / 'serial.log'

    def send(self, line, expect, timeout=30):
        start = self.log.stat().st_size if self.log.exists() else 0
        if not emu_ok('serial', self.name, '--send', line + r'\r', '--expect', expect,
                      '--timeout', timeout):
            return None
        return self.log.read_bytes()[start:].decode(errors='replace')

    def wakeups(self):
        text = self.send('fw89 wakeups', r'wakeups: ms=\d+[^\r\n]*\r?\n')
        if text is None:
            return None
        # The command prints its lines at once; give the rest a moment to reach the log.
        emu.phone_sleep(self.name, 1)
        text = self.log.read_bytes()[-20000:].decode(errors='replace')
        h = None
        for h in HEAD.finditer(text):
            pass
        if not h:
            return None
        rest = text[h.end():]
        end = rest.find('nsh>')
        rest = rest if end < 0 else rest[:end]
        return {'ms': int(h.group(1)), 'instants': int(h.group(2)),
                'timers': {m.group(1): int(m.group(2)) for m in TIMER.finditer(rest)},
                'irqs': {int(m.group(1)): int(m.group(2)) for m in IRQ.finditer(rest)}}

    def after(self, ms):
        """The counts once they span ms of the phone's time, asking rarely (asking wakes too)."""
        for _ in range(200):
            emu.phone_sleep(self.name, max(2.0, ms / 1000 / 4))
            w = self.wakeups()
            if w is None or w['ms'] >= ms:
                return w
            ms_left = ms - w['ms']
            emu.phone_sleep(self.name, ms_left / 1000)
            w = self.wakeups()
            if w is None or w['ms'] >= ms:
                return w
        return None


def named(owner, syms):
    if ':p:' in owner:
        task, addr = owner.split(':p:')
        return f'{task}:{syms.get(int(addr, 16) & ~1, addr)}'
    if owner[:2] in ('f:', 'w:'):
        addr = int(owner[2:], 16) & ~1
        return f'{owner[:2]}{syms.get(addr, owner[2:])}'
    return owner


def phase(tag, c, syms, soak_ms, max_rate, strict):
    failures = []
    if c.send('fw89 wakeups reset', r'wakeups: reset\r?\n') is None:
        return None, [f'{tag}: no answer to "wakeups reset"']
    w = c.after(soak_ms)
    if w is None:
        return None, [f'{tag}: no wakeups line']
    s = w['ms'] / 1000
    rate = w['instants'] / s
    print(f'{tag}: ms={w["ms"]} instants={w["instants"]} per_s={rate:.2f}', flush=True)
    timers = {}
    for owner, n in sorted(w['timers'].items(), key=lambda kv: -kv[1]):
        name = named(owner, syms)
        timers[name] = timers.get(name, 0) + n
    for name, n in sorted(timers.items(), key=lambda kv: -kv[1]):
        print(f'{tag}: timer {name} {n} per_s={n / s:.2f}', flush=True)
    for irq, n in sorted(w['irqs'].items(), key=lambda kv: -kv[1]):
        print(f'{tag}: irq {irq} {n} per_s={n / s:.2f}', flush=True)
    if max_rate is not None and rate > max_rate:
        failures.append(f'{tag}: {rate:.2f} timer wake-ups a second, at most {max_rate}')
    if strict:
        for name, n in sorted(timers.items()):
            most = ALLOWED.get(name, {}).get(tag, 0) * s / 60
            if n > most:
                failures.append(f'{tag}: timer {name} expired {n} times, at most {most:.0f}')
    return {'ms': w['ms'], 'instants': w['instants'], 'timers': timers,
            'irqs': w['irqs']}, failures


def check(a, base):
    failures = []
    flash = ROOT / 'build' / f'{a.board}-debug' / f'flash-test-wakeups.bin'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    run(FW89 + ['flash', '--board', a.board, '--debug', '--base', base, '--out', flash])
    syms = symbols(ROOT / 'build' / f'{a.board}-debug' / f'fw89-{a.board}.elf')
    name = a.name or f'wakeups-test-{a.board}'
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial'])
    c = Console(name)
    result = {}
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: ui 0', '--timeout', 90):
            return ['no "fw89_main: ui 0"'], result
        err = wait_registered(name)
        if err:
            return [err], result
        if c.send('fw89 powerd set backlight 600', r'powerd: set [^\r\n]*\r?\n') is None:
            return ['no answer to "powerd set backlight"'], result
        if c.send('fw89 wakeups reset', r'wakeups: reset\r?\n') is None:
            return ['no answer to "wakeups reset"'], result
        if c.after(SETTLE_MS) is None:
            return ['no wakeups line'], result
        r, f = phase('on', c, syms, a.soak_ms, a.max_rate, a.strict)
        failures += f
        result['on'] = r
        if c.send('fw89 powerd set backlight 5', r'powerd: set [^\r\n]*\r?\n') is None:
            return failures + ['no answer to "powerd set backlight"'], result
        if not emu_ok('wait', name, '--serial', r'powerd: screen off', '--timeout', 120):
            return failures + ['the screen stays on'], result
        emu.phone_sleep(name, 3)
        r, f = phase('off', c, syms, a.soak_ms, a.max_rate, a.strict)
        failures += f
        result['off'] = r
    finally:
        emu_ok('stop', name)
    return failures, result


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: wakeups-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--soak-ms', type=int, default=SOAK_MS)
    p.add_argument('--max-rate', type=float, help='timer wake-ups a second allowed')
    p.add_argument('--strict', action='store_true', help='only the stock\'s periodic timers')
    p.add_argument('--json', help='write the counts here')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'wakeups_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures, result = check(a, str(Path(base).resolve()))
    if a.json:
        Path(a.json).write_text(json.dumps(result, indent=1))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: wake-ups')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
