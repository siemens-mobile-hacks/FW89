#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""/data/logs (D101) in the emulator, for one board, on the debug flash image.

1. Boot; "fw89 logs flush"; /data/logs/dmesg.log holds the boot's lines (the "FW89 " banner,
   powerd's "start mode=") with the stamp "YYYY-MM-DD HH:MM:SS up=S.mmm ", and none of the
   command thread's replies.
2. A charging log at the old place (/data/powerd-charge.log, written with NSH's echo), then
   "fw89 restart": it is now /data/logs/powerd-charge.log and gone from /data.
3. "fw89 logs crash": a data abort and the panic, "crash: report kept in SRAM, stopped", and no
   restart (D101: the phone stops, the PMIC switches it off; no report survives yet).

  test/emu/logs_test.py --board el71|s75|s68 [--name N] [--no-build]
"""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]

STAMP = r'\d{4}-\d\d-\d\d \d\d:\d\d:\d\d up=\d+\.\d{3} '
READY = r'fw89_main: ui 0'


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT,
                          stdout=subprocess.DEVNULL).returncode == 0


class Phone:
    def __init__(self, name):
        self.name = name
        self.log = ROOT / 'build/run' / name / 'serial.log'

    def size(self):
        return self.log.stat().st_size

    def text(self, start):
        return self.log.read_bytes()[start:].decode(errors='replace').replace('\r', '')

    def wait_after(self, start, regex, timeout):
        """Waits for regex in the output after start (emu.py wait reads the whole log)."""
        for _ in range(int(timeout * 2)):
            if re.search(regex, self.text(start)):
                return True
            emu_ok('wait', self.name, '--seconds', 0.5)
        return False

    def send(self, line, expect, timeout=60):
        return emu_ok('serial', self.name, '--send', line + r'\r', '--expect', expect,
                      '--timeout', timeout)

    def output(self, line, timeout=60):
        """A command's output up to the "logs: flush" that follows it."""
        start = self.size()
        if not self.send(line, r'.', timeout) or not self.send('fw89 logs flush',
                                                                r'logs: flush -?\d+', timeout):
            return None
        text = self.text(start)
        return text[:text.rfind('logs: flush')]


def check(a, base, name):
    flash = ROOT / 'build' / f'{a.board}-debug' / f'flash-{name}.bin'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    run(FW89 + ['flash', '--board', a.board, '--debug', '--base', base, '--out', flash])
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial'])
    phone = Phone(name)
    failures = []
    try:
        if not emu_ok('wait', name, '--serial', READY, '--timeout', 180):
            return [f'no "{READY}"']
        if not phone.send('fw89 logs flush', r'logs: flush 0'):
            return ['"fw89 logs flush" did not answer 0']
        dmesg = phone.output('cat /data/logs/dmesg.log')
        if dmesg is None:
            return ['no answer to cat /data/logs/dmesg.log']
        lines = [ln for ln in dmesg.split('\n') if re.match(STAMP, ln)]
        print(f'logs: dmesg.log {len(lines)} stamped lines', flush=True)
        for what in (r'FW89 [0-9a-f]{8}', r'powerd: start mode=', r'data: '):
            if not any(re.match(STAMP + what, ln) for ln in lines):
                failures.append(f'dmesg.log has no stamped line "{what}"')
        if any('logs: flush' in ln for ln in lines):
            failures.append("dmesg.log holds the command thread's replies")

        # The charging log's move needs a restart: the old file, then "fw89 restart".
        if not phone.send('echo old-charge-line > /data/powerd-charge.log', r'.'):
            failures.append('echo to /data/powerd-charge.log')
        start = phone.size()
        phone.send('fw89 restart', r'.')
        if not phone.wait_after(start, r'FW89 [0-9a-f]{8}', 120) or \
                not phone.wait_after(start, READY, 180):
            return failures + ['the phone did not start again after "fw89 restart"']
        moved = phone.output('cat /data/logs/powerd-charge.log') or ''
        if 'old-charge-line' not in moved:
            failures.append('the old charging log was not moved to /data/logs')
        old = phone.output('ls /data') or ''
        if re.search(r'^\s*powerd-charge\.log', old, re.M):
            failures.append('/data/powerd-charge.log is still there')

        # D101: a panic stops the phone (no restart, D83); no report survives for now.
        start = phone.size()
        if not phone.send('fw89 logs crash', r'crash: report kept in SRAM, stopped', 60):
            failures.append('no "crash: report kept in SRAM, stopped" after "fw89 logs crash"')
        elif phone.wait_after(start, r'FW89 [0-9a-f]{8}', 15):
            failures.append('the phone restarted after the panic')
        else:
            print('logs: stopped after the panic, as D101 says', flush=True)
    finally:
        emu_ok('stop', name)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 's68'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: logs-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'SKIP {a.board}: logs: FW89_FULLFLASH_{a.board.upper()} is not set')
        sys.exit(77)
    failures = check(a, str(Path(base).resolve()), a.name or f'logs-{a.board}')
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: logs')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
