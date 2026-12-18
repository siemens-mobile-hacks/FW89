#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""/data/logs (D101) in the emulator, for one board, on the debug flash image.

1. Boot; "fw89 logs flush"; /data/logs/dmesg.log holds the boot's lines (the "FW89 " banner,
   powerd's "start mode=") with the stamp "YYYY-MM-DD HH:MM:SS up=S.mmm ", and none of the
   command thread's replies.
2. A charging log at the old place (/data/powerd-charge.log, written with NSH's echo), then
   "fw89 restart": it is now /data/logs/powerd-charge.log and gone from /data.
3. The first start wrote the EXIT log's block header, FW89's firmware info and a turn-off record
   (type 1, the PMIC's reason) in the stock's format (doc/hw/exit-crashlog.md, siesexit).
4. An ordinary switch-off (END, Switch off, "power: off"), a power cycle: one more turn-off
   record, the older ones checked (F0); "logs: EXIT ... turn-off seq" in dmesg.log.
5. "fw89 logs crash": a data abort and the panic, "crash: report written to EXIT, seq <n>", and no
   restart (D101, D83: the phone stops, the PMIC switches it off). The run's flash (emu.py --rw)
   holds an unchecked exit record (type 7, Data_Abort!) and the report's kind-0x89 parts, complete
   with their CRC.
6. A power cycle: crash-1.log has the registers and the stack, dmesg.log the line "logs: crash
   report /data/logs/crash-1.log from EXIT seq <n>", and the record and its parts are checked.
7. A second crash and power cycle: crash-2.log, crash-1.log still there.
8. EXIT filled close to the stock's boot threshold with unknown-kind records (as another firmware
   might leave it), then a start: FW89 compacts it (an erase through the ordinary NOR driver with
   IRQs on, holding /data's lock), logs "compacted", and /data still reads and writes after it.
After every power cycle the EXIT region passes a model of the stock's checks (nothing that would
make the stock erase or compact it).

  test/emu/logs_test.py --board el71|e71|s75|s68 [--name N] [--no-build]
"""
import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import tomllib
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from key_log import QEMU_KEYS  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]

STAMP = r'\d{4}-\d\d-\d\d \d\d:\d\d:\d\d up=\d+\.\d{3} '
READY = r'fw89_main: ui 0'
WRITTEN = r'crash: report written to EXIT, seq (\d+), \d+ bytes in \d+ us[^\n]*stopped'
NOT_WRITTEN = r'crash: (?:report not written to EXIT|exit record written to EXIT)[^\n]*'
KIND = 0x89
OK_STATUS = (0xFE, 0xFC, 0xF8, 0xF0, 0xE0, 0xC0, 0x80, 0x00)
SHORT_MS = 120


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


def fill_exit(board, flash, free_left):
    """Appends unknown-kind (0x90) records of 255 bytes to EXIT until about free_left is free."""
    fm = json.loads((ROOT / 'build' / f'{board}-debug' / 'gen' / 'flashmap.json').read_text())
    region = next(r for r in fm['flash']['region'] if r['name'] == 'EXIT')
    ahalf = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['exit']['layout'] == 'a-half'
    base = region['start'] - fm['flash']['base']
    e = Exit(board, flash)
    data, pos = bytearray(Path(flash).read_bytes()), e.end
    while len(e.data) - pos - 0x103 >= free_left:
        rec = bytes([0x00, 0xFF, 0x90, 0xF8]) + bytes([0x55]) * 0xFF
        for i, b in enumerate(rec):
            o = pos + i
            data[base + ((o // 16) * 32 + o % 16 if ahalf else o)] = b
        pos += len(rec)
    Path(flash).write_bytes(bytes(data))


class Exit:
    """The EXIT region of a flash file, read as the stock's walker does (siesexit's
    doc/stock-exit.md): its records and the conditions the stock's scans act on."""

    def __init__(self, board, flash):
        fm = json.loads((ROOT / 'build' / f'{board}-debug' / 'gen' / 'flashmap.json').read_text())
        region = next(r for r in fm['flash']['region'] if r['name'] == 'EXIT')
        layout = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['exit']['layout']
        off = region['start'] - fm['flash']['base']
        raw = Path(flash).read_bytes()[off:off + region['size']]
        if layout == 'a-half':
            self.b_halves_blank = all(b == 0xFF for i in range(16, len(raw), 32)
                                      for b in raw[i:i + 16])
            self.data = b''.join(raw[i:i + 16] for i in range(0, len(raw), 32))
        else:
            self.b_halves_blank = True
            self.data = raw
        self.records, self.problems, pos = [], [], 0
        d, limit = self.data, len(self.data)
        while True:
            if pos + 4 > limit:
                self.problems.append('a record reaches the limit')
                break
            flag, ln, kind, st = d[pos:pos + 4]
            if st == 0xFF:
                if (flag, ln, kind) != (0xFF, 0xFF, 0xFF):
                    self.problems.append(f'corrupt header at 0x{pos:x}')
                break
            body = d[pos + 4:pos + 4 + ln] if st != 0xFE else b''
            self.records.append((pos, flag, kind, st, body))
            if st not in OK_STATUS:
                self.problems.append(f'bad status {st:02X} at 0x{pos:x}')
            pos += 4 + (ln if st < 0xFE else 0)
            if pos >= limit:
                self.problems.append('a record reaches the limit')
                break
        self.end, self.free = pos, max(limit - pos, 0)
        if any(b != 0xFF for b in d[pos:]):
            self.problems.append('written bytes after the last record')
        if self.free < 0xFDC:
            self.problems.append(f'only 0x{self.free:x} bytes free')
        if not self.b_halves_blank:
            self.problems.append('a B half written')
        done = [r for r in self.records if r[3] not in (0xFE, 0xFC)]
        if not done or done[0][2] != 1 or done[0][0] != 0:
            self.problems.append('no block header first')
        if sum(1 for r in done if r[2] == 1) > 1:
            self.problems.append('a second block header')
        seqs, info = [], False
        for r in done:
            info |= r[2] == 2
            if r[2] == 3:
                seqs.append(struct.unpack_from('<H', r[4])[0])
                if not info:
                    self.problems.append('an exit record before any firmware info')
        if any(b <= a for a, b in zip(seqs, seqs[1:])):
            self.problems.append(f'sequences not rising: {seqs}')

    def exits(self):
        """(seq, status, type, code, FILE, ExitString) of every complete exit record."""
        out = []
        for pos, flag, kind, st, body in self.records:
            if kind == 3 and st not in (0xFE, 0xFC) and len(body) == 0xF8:
                seq, = struct.unpack_from('<H', body)
                typ, code = body[5], struct.unpack_from('<H', body, 6)[0]
                text = body[0x18:0x38].split(b'\0')[0].decode(errors='replace')
                file = body[0x38:0x58].split(b'\0')[0].decode(errors='replace')
                out.append((seq, st, typ, code, file, text))
        return out

    def report(self, seq):
        """The kind-0x89 report of seq: (bytes or None, statuses of its parts, why)."""
        parts, statuses = {}, []
        for pos, flag, kind, st, body in self.records:
            if kind != KIND or len(body) < 12 or struct.unpack_from('<H', body)[0] != seq:
                continue
            statuses.append(st)
            index, count, total, _, crc = struct.unpack_from('<BBHHI', body, 2)
            parts[index] = (count, total, crc, body[12:])
        if not parts:
            return None, statuses, 'no parts'
        count, total, crc, _ = parts[min(parts)]
        if sorted(parts) != list(range(count)):
            return None, statuses, f'{len(parts)} of {count} parts'
        data = b''.join(parts[i][3] for i in range(count))
        if len(data) != total or zlib.crc32(data) != crc:
            return None, statuses, 'length or CRC-32 wrong'
        return data, statuses, ''


def power_cycle(a, name, n):
    """Stops the phone (the power goes) and returns a copy of its flash for the next start."""
    emu_ok('stop', name)
    kept = ROOT / 'build' / f'{a.board}-debug' / f'flash-{name}-cycle{n}.bin'
    shutil.copyfile(ROOT / 'build/run' / name / 'flash.bin', kept)
    return kept


def boot(a, name, flash):
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
               '--rw'])
    return emu_ok('wait', name, '--serial', READY, '--timeout', 180)


def crash(phone, failures):
    """"fw89 logs crash": the report goes to EXIT and the phone stops. Returns its sequence."""
    start = phone.size()
    phone.send('fw89 logs crash', rf'(?:{WRITTEN}|{NOT_WRITTEN})', 60)
    text = phone.text(start)
    bad = re.search(NOT_WRITTEN, text)
    good = re.search(WRITTEN, text)
    if bad or not good:
        failures.append(f'after "fw89 logs crash": {bad.group(0) if bad else "no report line"}')
        return None
    print(f'logs: {good.group(0)}', flush=True)
    if phone.wait_after(start, r'FW89 [0-9a-f]{8}', 15):
        failures.append('the phone restarted after the panic')
        return None
    return int(good.group(1))


def stock_safe(exit_, what, failures):
    for p in exit_.problems:
        failures.append(f'{what}: EXIT: {p}')
    if not exit_.problems:
        print(f'logs: {what}: EXIT {len(exit_.records)} records, end 0x{exit_.end:x}, '
              f'0x{exit_.free:x} free, nothing the stock would act on', flush=True)


def switch_off(a, phone, failures):
    """The UI's ordinary switch-off: END on the idle screen, Switch off, "power: off"."""
    keys = tomllib.loads((ROOT / f'boards/{a.board}.toml').read_text())['keys']
    # The boot's END, held to switch on: until its release an END press only extends the hold.
    deadline = time.monotonic() + 60
    while True:
        log = phone.text(0)
        held = log.rfind('input: END held at start')
        if held < 0 or 'input: END released' in log[held:]:
            break
        if time.monotonic() > deadline:
            failures.append('switch-off: no "input: END released"')
            return False
        time.sleep(0.5)
    start = phone.size()
    if not phone.send('fw89 test-cfg trace=1 noanim=1', r'test-cfg: (?:OK|FAIL)'):
        failures.append('switch-off: no answer to test-cfg')
    phone.wait_after(start, r'ui: shown (\S+) keys', 10)
    shown = re.search(r'ui: shown (\S+) keys', phone.text(start))
    if shown and '+lowbattery' in shown.group(1):
        # The S75's and S68's emulated battery reads 10 % and 3 % (their calibrations of the
        # emulator's fixed 3700 mV, doc/emu-gaps/2026-12-06-battery-adc-fixed.md): "Battery low"
        # is up. Closed as a user would.
        start = phone.size()
        emu_ok('key', phone.name, f'{QEMU_KEYS[keys["soft_right"]]}:{SHORT_MS}')
        if not phone.wait_after(start, r'ui: shown home keys', 20):
            failures.append('switch-off: "Battery low" did not close')
            return False
    start = phone.size()
    emu_ok('key', phone.name, f'{QEMU_KEYS[keys["end"]]}:{SHORT_MS}')
    if not phone.wait_after(start, r'ui: shown home\+sheet', 20):
        failures.append('switch-off: END on the idle screen did not open its menu')
        return False
    emu_ok('key', phone.name, f'{QEMU_KEYS[keys["center"]]}:{SHORT_MS}')
    if not phone.wait_after(start, r'power: off', 60):
        failures.append('switch-off: no "power: off"')
        return False
    print('logs: switched off', flush=True)
    return True


def after_crash(a, phone, flash, n, seq, failures):
    """The flash after the panic holds the unchecked exit record and the report; after the
    start it is crash-<n>.log and both are checked."""
    e = Exit(a.board, flash)
    stock_safe(e, f'crash {n} before the start', failures)
    rec = [x for x in e.exits() if x[0] == seq]
    if not rec or rec[0][1] != 0xF8 or rec[0][2] != 7 or rec[0][3] != 0x205 or \
            rec[0][4] != 'Data_Abort!' or not rec[0][5].startswith('Address: 0x'):
        failures.append(f'crash {n}: no unchecked type-7 Data_Abort! exit record seq {seq}: {rec}')
    else:
        print(f'logs: crash {n}: EXIT seq {seq} type 7 {rec[0][4]} "{rec[0][5]}" status F8',
              flush=True)
    data, statuses, why = e.report(seq)
    if data is None or any(st != 0xF8 for st in statuses):
        failures.append(f'crash {n}: the report of seq {seq} in EXIT: {why or statuses}')
    else:
        print(f'logs: crash {n}: report {len(data)} bytes in {len(statuses)} kind-0x89 parts, '
              'CRC-32 right', flush=True)
    log = phone.output(f'cat /data/logs/crash-{n}.log') or ''
    for what in (r'FW89 crash report', r'kind: panic', r'pc [0-9a-f]{8} lr [0-9a-f]{8}',
                 r'r0  [0-9a-f]{8}', r'stack [0-9a-f]{8}-[0-9a-f]{8}, \d+ words from sp',
                 r'\n[0-9a-f]{8}:( [0-9a-f]{8}){1,8}\n', r'last lines:', r'dump:'):
        if not re.search(what, log):
            failures.append(f'crash-{n}.log has no "{what}"')
    dmesg = phone.output('cat /data/logs/dmesg.log') or ''
    line = re.search(rf'logs: crash report /data/logs/crash-{n}\.log from EXIT seq {seq}: [^\n]*',
                     dmesg)
    if not line:
        failures.append(f'dmesg.log has no "logs: crash report /data/logs/crash-{n}.log from EXIT '
                        f'seq {seq}"')
    else:
        print(line.group(0), flush=True)


def checked_after(a, name, n, seq, failures):
    """After the start that copied it: the exit record and its parts are F0, the turn-off
    record of that start is there, and the stock would accept the region."""
    e = Exit(a.board, ROOT / 'build/run' / name / 'flash.bin')
    stock_safe(e, f'crash {n} after the start', failures)
    rec = [x for x in e.exits() if x[0] == seq]
    _, statuses, _ = e.report(seq)
    if not rec or rec[0][1] != 0xF0 or not statuses or any(st != 0xF0 for st in statuses):
        failures.append(f'crash {n}: seq {seq} and its parts not checked (F0): {rec} {statuses}')
    later = [x for x in e.exits() if x[0] > seq and x[2] == 1]
    if not later:
        failures.append(f'crash {n}: no turn-off record after seq {seq}')


def check(a, base, name):
    flash = ROOT / 'build' / f'{a.board}-debug' / f'flash-{name}.bin'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board, '--debug'])
    run(FW89 + ['flash', '--board', a.board, '--debug', '--base', base, '--out', flash])
    phone = Phone(name)
    failures = []
    try:
        if not boot(a, name, flash):
            return [f'no "{READY}"']
        if not phone.send('fw89 logs flush', r'logs: flush 0'):
            return ['"fw89 logs flush" did not answer 0']
        # Other threads' console lines (the governor's "cpu: ... by=sim" at each SIM exchange)
        # can land inside a line of the cat: a line missing from one read is read again.
        wanted = [r'FW89 [0-9a-f]{8}', r'powerd: start mode=', r'data: ',
                  r'logs: EXIT 0 crashes copied, turn-off seq 1 ']
        for _ in range(3):
            dmesg = phone.output('cat /data/logs/dmesg.log')
            if dmesg is None:
                return ['no answer to cat /data/logs/dmesg.log']
            lines = [ln for ln in dmesg.split('\n') if re.match(STAMP, ln)]
            print(f'logs: dmesg.log {len(lines)} stamped lines', flush=True)
            wanted = [w for w in wanted if not any(re.match(STAMP + w, ln) for ln in lines)]
            if not wanted:
                break
        for what in wanted:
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

        # An ordinary switch-off and a power cycle: one more turn-off record.
        if not switch_off(a, phone, failures):
            return failures
        flash = power_cycle(a, name, 0)
        before = Exit(a.board, flash)
        stock_safe(before, 'after the switch-off', failures)
        offs = [x for x in before.exits() if x[2] == 1]
        if not before.records or before.records[0][2] != 1 or \
                not any(r[2] == 2 for r in before.records) or len(offs) < 2:
            failures.append(f'after the switch-off: EXIT has no header, firmware info or the two '
                            f'turn-off records: {before.exits()}')
        if not boot(a, name, flash):
            return failures + [f'no "{READY}" after the switch-off']
        if not phone.send('fw89 logs flush', r'logs: flush 0'):
            failures.append('"fw89 logs flush" after the switch-off')
        emu_ok('stop', name)
        after = Exit(a.board, ROOT / 'build/run' / name / 'flash.bin')
        stock_safe(after, 'start after the switch-off', failures)
        offs2 = [x for x in after.exits() if x[2] == 1]
        if len(offs2) != len(offs) + 1 or any(x[1] != 0xF0 for x in offs2[:-1]) or \
                offs2[-1][1] != 0xF8 or offs2[-1][4] != 'TurnOff!':
            failures.append(f'after the switch-off: turn-off records {offs} then {offs2}')
        else:
            print(f'logs: turn-off record seq {offs2[-1][0]} {offs2[-1][4]} "{offs2[-1][5]}" '
                  f'code {offs2[-1][3]}, {len(offs)} older ones checked', flush=True)
        if not boot(a, name, power_cycle(a, name, 1)):
            return failures + [f'no "{READY}" before the first crash']

        # D101: a panic stops the phone (no restart, D83); the report survives in EXIT.
        for n in (1, 2):
            seq = crash(phone, failures)
            if seq is None:
                return failures
            flash = power_cycle(a, name, 10 + n)
            if not boot(a, name, flash):
                return failures + [f'crash {n}: no "{READY}" after the power cycle']
            after_crash(a, phone, flash, n, seq, failures)
            ls = phone.output('ls /data/logs') or ''
            for k in range(1, n + 1):
                if f'crash-{k}.log' not in ls:
                    failures.append(f'crash {n}: /data/logs has no crash-{k}.log')
            emu_ok('stop', name)
            checked_after(a, name, n, seq, failures)
            if n == 1 and not boot(a, name, power_cycle(a, name, 20 + n)):
                return failures + [f'no "{READY}" before the second crash']
        # A nearly full EXIT: the start compacts it with IRQs on, under /data's lock.
        flash = power_cycle(a, name, 30)
        fill_exit(a.board, flash, 0x1800)
        full = Exit(a.board, flash)
        print(f'logs: EXIT filled, 0x{full.free:x} free', flush=True)
        if not boot(a, name, flash):
            return failures + [f'no "{READY}" after filling EXIT']
        if not phone.send('fw89 logs flush', r'logs: flush 0'):
            failures.append('"fw89 logs flush" after the compaction')
        dmesg = phone.output('cat /data/logs/dmesg.log') or ''
        line = [ln for ln in dmesg.split('\n') if 'logs: EXIT ' in ln]
        if not line or ', compacted,' not in line[-1]:
            failures.append(f'compaction: {line[-1] if line else "no logs: EXIT line"}')
        else:
            print(line[-1], flush=True)
        if not phone.send('echo after-compaction > /data/logs/compact.txt', r'.') or \
                'after-compaction' not in (phone.output('cat /data/logs/compact.txt') or ''):
            failures.append('compaction: /data not written and read back after it')
        emu_ok('stop', name)
        done = Exit(a.board, ROOT / 'build/run' / name / 'flash.bin')
        stock_safe(done, 'after the compaction', failures)
        if done.free <= full.free + 0x2000:
            failures.append(f'compaction: 0x{done.free:x} free after it')
        # The last run's flash, for a stock boot on top (doc/hw/exit-crashlog.md, "Tests").
        shutil.copyfile(ROOT / 'build/run' / name / 'flash.bin',
                        ROOT / 'build' / f'{a.board}-debug' / f'flash-{name}-exit.bin')
    finally:
        emu_ok('stop', name)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 's68'])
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
