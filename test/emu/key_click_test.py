#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The key press click on the PMIC's key-click generator (doc/hw/pmic.md fact 42, D103).

With key clicks on, every key press that reaches the UI writes the stock's click to the PMIC:
AMPLIFIER_GAIN_2 (0x44) = 0x62, TONE_CONTROL (0x46) = 0x67 and MONO_CONTROL (0x42) with bit 3 set
over its routing. With key clicks off nothing is written. The writes are read from the emulator's
PMIC trace; the sound itself is not judged.

  test/emu/key_click_test.py --board e71|el71|s68|s75 [--base FULLFLASH] [--name N] [--no-build]
"""
import argparse
import os
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from settings_test import (BOOTED, OPEN_SETTINGS, SCRIPT_OPEN_SOUND, SCRIPT_SOUND,  # noqa: E402
                           TRACE,  # noqa: E402
                           Phone, emu_ok, run, setup_ui)
from uidemo import EMU, FW89IMG, ROOT, wait_registered  # noqa: E402

GAIN_2, TONE, MONO = 0x44, 0x46, 0x42
KEY_CLICK_EN = 0x08
# SCRIPT_OPEN_SOUND leaves the volume row selected; this reaches "Key clicks" and switches it on.
CLICKS_ON = SCRIPT_SOUND[:10]


def pmic_writes(rundir, first_line):
    """(register, value) of the PMIC writes in the trace from line first_line on."""
    p = rundir / 'trace.log'
    out = []
    if not p.exists():
        return out
    for line in p.read_text(errors='replace').splitlines()[first_line:]:
        m = TRACE.match(line)
        if m and m.group(2) == 'PMIC' and m.group(3) == 'WRITE':
            out.append((int(m.group(4), 16), int(m.group(5), 16)))
    return out


def trace_lines(rundir):
    p = rundir / 'trace.log'
    return len(p.read_text(errors='replace').splitlines()) if p.exists() else 0


def clicks_in(writes):
    """The key clicks among writes: each is 44, 46, then 42 with bit 3, in that order."""
    clicks, i = [], 0
    while i + 2 < len(writes):
        a, b, c = writes[i:i + 3]
        if a[0] == GAIN_2 and b[0] == TONE and c[0] == MONO and c[1] & KEY_CLICK_EN:
            clicks.append((a[1], b[1], c[1]))
            i += 3
        else:
            i += 1
    return clicks


def press(phone, key, failures, label):
    if err := phone.key(key):
        failures.append(f'{label}: {err}')


def check(a, base):
    failures = []
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    flash = out / f'flash-test-key-click.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base', base,
         '--image', out / f'fw89-{a.board}.img', '--out', flash])
    name = a.name or f'key-click-{a.board}'
    rundir = ROOT / 'build/run' / name
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
               '--trace-io', 'PMIC', '--trace-time', '--siemens-imei', '490154203237518',
               '--siemens-esn', '12345678'])
    try:
        phone = Phone(name, a.board)
        if not phone.wait(BOOTED, 0, 90):
            return ['no "fw89_main: bus OK"']
        if b'input: END held at start' in phone.log.read_bytes() and not phone.wait(
                re.compile(rb'input: END released\r?\n'), 0, timeout=60):
            return ['no "input: END released"']
        if err := wait_registered(phone.name):
            print(f'note: {err}', flush=True)
        if not setup_ui(phone, failures, 'setup'):
            return failures
        # The S75's emulated battery is low: its alert would take the first key.
        shown = re.findall(rb'ui: shown (\S+) keys', phone.log.read_bytes())
        if shown and b'+lowbattery' in shown[-1]:
            press(phone, 'center', failures, 'low battery alert')
        for k in OPEN_SETTINGS + SCRIPT_OPEN_SOUND + CLICKS_ON:
            press(phone, k, failures, 'key clicks on')

        mark = trace_lines(rundir)
        for k in ('down', 'up', 'down'):
            press(phone, k, failures, 'click')
        import time
        time.sleep(3)
        clicks = clicks_in(pmic_writes(rundir, mark))
        print(f'clicks after the keys: {len(clicks)}: ' +
              ' '.join(f'44={g:02X} 46={t:02X} 42={m:02X}' for g, t, m in clicks), flush=True)
        if len(clicks) != 3:
            failures.append(f'3 key presses made {len(clicks)} key-click sequences')
        for g, t, m in clicks:
            if (g, t) != (0x62, 0x67) or m & ~KEY_CLICK_EN not in (0x00, 0x01, 0x02, 0x04, 0x06):
                failures.append(f'click 44={g:02X} 46={t:02X} 42={m:02X} is not the stock\'s')
    finally:
        emu_ok('stop', name)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['e71', 'el71', 's68', 's75'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: key-click-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'key_click_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: key click')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
