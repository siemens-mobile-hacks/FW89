#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Developer → Crash now in the emulator, on the debug flash image.

1. Cancel leaves the phone running.
2. Crash: the transmitter, the SIM and the charge gate are stopped, the report goes to the exit log,
   and the phone stays off the UI for good. The EL71, E71, S75 and S68 then play the crash sound:
   the PMIC trace has the speaker switched to the ringer after the report.
3. The next start copies the report to crash-1.log, a panic, and Developer → Exit log has it first
   (build/check/crash-now-<board>/exits.png, exit.png).

  test/emu/crash_now_test.py --board el71|e71|s75|s68 [--name N] [--no-build]
"""
import argparse
import os
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from logs_test import (EMU, FW89, NOT_WRITTEN, READY, STOPPED, WRITTEN, emu_ok, run)  # noqa: E402
from uidemo import Phone, boot_screen_gone  # noqa: E402

# MONO_CONTROL to the ringer's input, then the first gain up from the mute (doc/hw/pmic.md)
SOUND_ON, SOUND_LEVEL = ('42', '04'), ('40', '1C')
PMIC_WRITE = re.compile(r'\[PMIC\] WRITE\[\d\] ([0-9A-F]{2}): ([0-9A-F]{2})')


class Failed(Exception):
    pass


def need(ok, what):
    if not ok:
        raise Failed(what)
    return ok


def boot(a, flash):
    run(EMU + ['start', a.name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
               '--rw', '--trace-io', 'PMIC'])
    phone = Phone(a.name, a.board)
    need(phone.wait(re.compile(READY.encode()), 0, 180), 'FW89 does not start')
    need(not phone.command('test-cfg trace=1 noanim=1'), 'test-cfg')
    need(boot_screen_gone(phone.name), 'the boot screen stays')
    return phone


def press(phone, key, shown):
    start = phone.size()
    need(not phone.key(key), f'key {key}')
    need(phone.wait(re.compile(rb'ui: shown ' + shown), start, 30), f'after {key}: no {shown.decode()}')


def developer(phone):
    start = phone.size()
    need(not phone.command('app-open developer'), 'Developer does not open')
    need(phone.wait(re.compile(rb'ui: shown developer/developer '), start, 30), 'no Developer menu')


def trace(phone):
    return (phone.log.parent / 'trace.log').read_text(errors='replace')


def check(a, flash, out):
    phone = boot(a, flash)
    developer(phone)
    press(phone, '7', rb'developer/developer\+dialog')
    emu_ok('shot', phone.name, out / 'ask.png')
    press(phone, 'soft_right', rb'developer/developer ')

    press(phone, '7', rb'developer/developer\+dialog')
    before, start = len(PMIC_WRITE.findall(trace(phone))), phone.size()
    phone.key('soft_left')
    # By the address it writes to: the app's own last line can still be in the console's queue.
    need(phone.wait(re.compile(rb'Data abort\. PC: \w+ FAR: 30000000'), start, 30), 'no crash asked for')
    m = need(phone.wait(re.compile(rf'(?:{WRITTEN}|{NOT_WRITTEN})'.encode()), start, 60),
             'no line about the report')
    print('crash-now:', m.group(0).decode(errors='replace'), flush=True)
    need(re.search(WRITTEN, m.group(0).decode(errors='replace')), 'the report was not written')
    stop = need(phone.wait(re.compile(STOPPED.encode()), start, 5), 'no "crash: stopped"')
    need(stop.start() < m.start(), 'the radio was stopped after the report')
    print('crash-now:', stop.group(0).decode(), flush=True)
    need(not phone.wait(re.compile(rb'FW89 [0-9a-f]{8} board='), m.end(), 15),
         'the phone started again by itself')
    writes = PMIC_WRITE.findall(trace(phone))[before:]
    need(SOUND_ON in writes and SOUND_LEVEL in writes[writes.index(SOUND_ON):],
         f'no crash sound: {writes}')
    print('crash-now: the speaker plays the ringer after the report', flush=True)

    emu_ok('stop', phone.name)
    kept = flash.with_name(flash.stem + '-after.bin')
    shutil.copyfile(ROOT / 'build/run' / a.name / 'flash.bin', kept)
    phone = boot(a, kept)
    need(phone.wait(re.compile(rb'logs: crash report \S*crash-1\.log from EXIT seq \d+[^\n]*'), 0, 60),
         'the next start copies no report')
    developer(phone)
    press(phone, '5', rb'developer/developer-exits ')
    emu_ok('shot', phone.name, out / 'exits.png')
    press(phone, 'center', rb'developer/developer-exit ')
    emu_ok('shot', phone.name, out / 'exit.png')
    start = phone.size()
    emu_ok('serial', phone.name, '--send', r'cat /data/fw89var/logs/crash-1.log\r', '--expect',
           'kind: [^\r\n]*', '--timeout', 60)
    need(phone.wait(re.compile(rb'kind: panic'), start, 10), 'the report is not of a panic')


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--board', required=True, choices=('el71', 'e71', 's75', 's68'))
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    a.name = a.name or f'crash-now-{a.board}'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    flash = ROOT / f'build/{a.board}-debug/flash-{a.name}.bin'
    flash.parent.mkdir(parents=True, exist_ok=True)
    run(FW89 + ['flash', '--board', a.board, '--debug', '--base',
               os.environ[f'FW89_FULLFLASH_{a.board.upper()}'], '--out', flash])
    out = ROOT / f'build/check/crash-now-{a.board}'
    out.mkdir(parents=True, exist_ok=True)
    ret = 0
    try:
        check(a, flash, out)
    except Failed as e:
        print(f'FAIL {a.board}: {e}', flush=True)
        ret = 1
    finally:
        emu_ok('stop', a.name)
        for f in flash.parent.glob(f'{flash.stem}*.bin'):
            f.unlink()
    if not ret:
        print(f'PASS {a.board}: crash-now', flush=True)
    return ret


if __name__ == '__main__':
    sys.exit(main())
