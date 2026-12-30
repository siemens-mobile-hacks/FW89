#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""/data/fw89var/logs (D101, D113) in the emulator, for one board, on the flash image.

1. Boot; "fw89 logs flush"; /data/fw89var/logs/dmesg.log holds the boot's lines (the "FW89 "
   banner, powerd's "start mode=") with the stamp "YYYY-MM-DD HH:MM:SS up=S.mmm ", and none of
   the command thread's replies.
2. "fw89 restart": /data's top holds FW89's folder fw89var (with logs/ and settings/) and none
   of the places FW89 wrote before D113.
3. The first start wrote the EXIT log's block header, FW89's firmware info and a turn-off record
   (type 1, the PMIC's reason) in the stock's format (doc/hw/exit-crashlog.md, siesexit). The
   emulator's PMIC always starts with "Undervoltage_REG_2a" (doc/emu-gaps/2026-12-06-pmic-d1094xx.md),
   a fault; that ordinary turn-offs get no record is test_exitlog's.
4. A switch-off (END, Switch off, "power: off"), a power cycle: one more turn-off record, the older
   ones checked (F0); "logs: EXIT ... turn-off ... recorded" in dmesg.log.
   "fw89 logs assert": a task's assertion is in crash-1.log at once, its dump included.
5. "fw89 logs crash": a data abort and the panic, first "crash: stopped radio=...", then "crash:
   report written to EXIT, seq <n>", and no
   restart (D101, D83: the phone stops, the PMIC switches it off). The run's flash (emu.py --rw)
   holds an unchecked exit record (type 7, Data_Abort!) and the report's kind-0x89 parts, complete
   with their CRC.
6. A power cycle: crash-1.log has the registers and the stack, dmesg.log the line "logs: crash
   report /data/fw89var/logs/crash-1.log from EXIT seq <n>", and the record and its parts are
   checked.
7. A second crash and power cycle: crash-2.log, crash-1.log still there.
8. EXIT filled close to the stock's boot threshold with unknown-kind records (as another firmware
   might leave it), then a start: FW89 compacts it (an erase through the ordinary NOR driver with
   IRQs on, holding /data's lock), logs "compacted", and /data still reads and writes after it.
9. A third crash, and a written byte behind EXIT's last record: the start copies the crash, rewrites
   the region and keeps every crash that was in it, and leaves no exit.sav behind.
10. EXIT full and /data not mountable: the start compacts EXIT from RAM, a crash writes its whole
   report, and the next start leaves it unread in EXIT.
Every start after a run that did not end with a switch-off says so from the end of its log ("logs:
the last run ended without a switch-off"), and a start after a switch-off doesn't.
After every power cycle the EXIT region passes a model of the stock's checks (nothing that would
make the stock erase or compact it).

--spansion (S75, C81): the same on the phone with a Spansion flash, every sector protected at power-up,
with the stock's volumes and EXIT log as installing leaves them.

SGOLD (--board s66|s65|c75|sk65, D117): the release sgold image on the board's stock. It has no
console, so the faults come in through the emulator's gdb server at a key press (a data abort on
the UI thread; every watchdog client's timeout cut to 1 ms), and EXIT is read from the flash file: the
first start's firmware info and turn-off behind the stock's own records, two crashes each written
at the panic with the board's crash sound and copied and checked at the next start, a watchdog
stop, compaction, and a factory header. EELITE and EEFULL stay as they were. The run's last flash
with the stock's OS put back is flash-<name>-stock.bin.

  test/emu/logs_test.py --board el71|e71|s75|s68|c81|s66|s65|c75|sk65 [--name N] [--no-build] [--spansion]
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
import data_image  # noqa: E402
from key_log import QEMU_KEYS  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'tools/boardgen'))
import boardgen  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]

STAMP = r'\d{4}-\d\d-\d\d \d\d:\d\d:\d\d up=\d+\.\d{3} '
READY = r'fw89_main: ui 0'
WRITTEN = r'crash: report written to EXIT, seq (\d+), \d+ bytes in \d+ us[^\n]*stopped'
NOT_WRITTEN = r'crash: (?:report|the rest) not written to EXIT[^\n]*'
STOPPED = r'crash: stopped radio=[01] sim=[01] charge=0'
CUT = r'logs: the last run ended without a switch-off, its last line is from up=[\d.]+ '
CPU_LINE = re.compile(r'(?<! )cpu: run=[^\n]* cpu_mhz=\d+\n')
KIND = 0x89
NOTE = 0xFFFE  # the payload that says what was cut (platform/exitlog.h)
# SGOLD flash images (D117): the image, no console.
SGOLD = ('s66', 's65', 'c75', 'sk65')
CRASH_CLICK = [('44', '24'), ('46', '5F'), ('42', '08')]
CRASH_RINGIN = [('40', '39'), ('42', '04'), ('40', '2A'), ('42', '00'), ('40', '39')]
OK_STATUS = (0xFE, 0xFC, 0xF8, 0xF0, 0xE0, 0xC0, 0x80, 0x00)
SHORT_MS = 120
# What FW89 wrote at /data's top before D113 (all of it now under /data/fw89var).
OLD_PLACES = (r'^\s*(logs|settings|apps|cache|media|telephony|sms|rate|stress|rww\.bin|'
              r'fw89-test\.cfg|powerd-test\.cfg|powerd-charge(\.old)?\.log|\.offline-charge|\.restart)/?\s*$')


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
        if not self.send(line, r'.', timeout):
            return None
        # The flush can overtake a long output: first the console rests, 10 s at most.
        size = -1
        for _ in range(20):
            if size == self.size():
                break
            size = self.size()
            emu_ok('wait', self.name, '--seconds', 0.5)
        if not self.send('fw89 logs flush', r'logs: flush -?\d+', timeout):
            return None
        text = self.text(start)
        return text[:text.rfind('logs: flush')]

    def output_with(self, line, regex, tries=3):
        """output(line), read again while regex isn't in it: the telephony stack's lines can
        land inside a console line while its start is still logging. The CPU clock's do at any
        time and are taken out."""
        for _ in range(tries):
            text = CPU_LINE.sub('', self.output(line) or '')
            if re.search(regex, text):
                break
        return text


def region(board):
    """EXIT's flash offset, size and layout."""
    if board in SGOLD:
        start, end = boardgen.SGOLD_EXIT[boardgen.R65_MAPS[board][0]]
        return start, end - start, 'contiguous'
    fm = json.loads((ROOT / 'build' / board / 'gen' / 'flashmap.json').read_text())
    r = next(r for r in fm['flash']['region'] if r['name'] == 'EXIT')
    layout = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['exit']['layout']
    return r['start'] - fm['flash']['base'], r['size'], layout


def fill_exit(board, flash, free_left):
    """Appends unknown-kind (0x90) records of 255 bytes to EXIT until about free_left is free."""
    start, size, layout = region(board)
    ahalf = layout == 'a-half'
    base = start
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
        off, size, layout = region(board)
        raw = Path(flash).read_bytes()[off:off + size]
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
        """The report of seq, its kind-0x89 payloads in the order of their numbers: (bytes or None,
        statuses of the records, why)."""
        payloads, statuses = {}, []
        for pos, flag, kind, st, body in self.records:
            if kind != KIND or len(body) < 12 or struct.unpack_from('<H', body)[0] != seq:
                continue
            statuses.append(st)
            index, count, total, number, crc = struct.unpack_from('<BBHHI', body, 2)
            payloads.setdefault(number, {})[index] = (count, total, crc, body[12:])
        if not payloads:
            return None, statuses, 'no parts'
        out = b''
        numbers = sorted(n for n in payloads if n != NOTE)
        if numbers != list(range(len(numbers))):
            return None, statuses, f'payloads {numbers}'
        for number, parts in sorted(payloads.items()):
            count, total, crc, _ = parts[min(parts)]
            if sorted(parts) != list(range(count)):
                return None, statuses, f'payload {number}: {len(parts)} of {count} parts'
            data = b''.join(parts[i][3] for i in range(count))
            if len(data) != total or zlib.crc32(data) != crc:
                return None, statuses, f'payload {number}: length or CRC-32 wrong'
            out += data
        return out, statuses, ''


def kept_as_was(board, before, after, failures):
    """The regions of kind "kept" (the bootcore, the EEPROM), EXIT's neighbours among them."""
    toml = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())
    was, now = Path(before).read_bytes(), Path(after).read_bytes()
    for r in toml['flash']['region']:
        at = r['start'] - 0xA0000000
        if r['kind'] == 'kept' and was[at:at + r['size']] != now[at:at + r['size']]:
            failures.append(f'{r["name"]} was written')


def power_cycle(a, name, n):
    """Stops the phone (the power goes) and returns a copy of its flash for the next start."""
    emu_ok('stop', name)
    kept = ROOT / 'build' / a.board / f'flash-{name}-cycle{n}.bin'
    shutil.copyfile(ROOT / 'build/run' / name / 'flash.bin', kept)
    return kept


def boot(a, name, flash):
    device = f'siemens-{a.board}' + ('+spansion-dyb' if a.spansion else '')
    run(EMU + ['start', name, '--device', device, '--flash', flash, '--serial', '--rw'])
    return emu_ok('wait', name, '--serial', READY, '--timeout', 180)


def cut(phone, after, wanted, failures):
    """Whether this start says that the run before it, which ended by AFTER, had no switch-off."""
    if not phone.send('fw89 logs flush', r'logs: flush 0'):
        failures.append(f'"fw89 logs flush" after {after}')
    line = re.search(CUT + r'[^\n]*', phone.text(0))
    if bool(line) != wanted:
        failures.append(f'after {after}: {line.group(0) if line else "no line of how the run ended"}')
    elif line:
        print(f'logs: after {after}: {line.group(0)}', flush=True)


def assertion(phone, failures):
    """"fw89 logs assert": the report of a task's assertion, its dump included, is in crash-1.log
    while the log's own lines are still held. The file is removed."""
    emu_ok('wait', phone.name, '--seconds', 10)  # the start's many lines
    phone.output('true')
    start = phone.size()
    phone.send('fw89 logs assert', r'logs: assert 0')
    path = '/data/fw89var/logs/crash-1.log'
    if not re.search(rf'logs: crash report {re.escape(path)}: asserting .*?logs: assert 0',
                     phone.text(start), re.S):
        failures.append('no crash report of an assertion in a task before the hold ended')
        phone.output(f'rm {path}')
        return
    # The dump is whole when its last line reaches the top of the stack it names. Read again when
    # not: the flush that ends output() can overtake cat.
    for _ in range(3):
        log = phone.output(f'cat {path}') or ''
        dump = log.partition('dump:')[2]
        base = re.search(r'base: 0x([0-9a-f]+)', dump)
        size = re.search(r'size: (\d+)', dump)
        lines = re.findall(r'stack_dump: 0x([0-9a-f]+):', dump)
        whole = bool(base and size and lines) and \
            int(lines[-1], 16) + 32 > int(base.group(1), 16) + int(size.group(1))
        if whole:
            break
    if 'kind: assertion in a thread' not in log or not whole:
        failures.append(f'the assertion\'s report has no kind or no whole dump: {log[-600:]}')
    else:
        print(f'logs: an assertion in a task: {path} with its dump', flush=True)
    phone.output(f'rm {path}')


def crash(phone, failures, what='crash'):
    """"fw89 logs crash", or "align" (an unaligned load, which aborts as in the stock): the
    transmitter, the SIM and the charge gate are switched off before the report (doc/logs.md,
    "Crashes"), it goes to EXIT and the phone stops. Returns its sequence."""
    start = phone.size()
    phone.send(f'fw89 logs {what}', rf'(?:{WRITTEN}|{NOT_WRITTEN})', 180)
    text = phone.text(start)
    bad = re.search(NOT_WRITTEN, text)
    good = re.search(WRITTEN, text)
    if bad or not good:
        failures.append(f'after "fw89 logs {what}": {bad.group(0) if bad else "no report line"}')
        return None
    print(f'logs: {good.group(0)}', flush=True)
    stop = re.search(STOPPED, text)
    if not stop or stop.start() > good.start():
        failures.append('no "crash: stopped ..." line before the report\'s')
    else:
        print(f'logs: {stop.group(0)}', flush=True)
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
    # Console lines only: the dmesg.log printed earlier holds the same lines with a time stamp.
    # Another line's start can be before the release's.
    # A start before this one may have been over before the release.
    deadline = emu.PhoneDeadline(phone.name, 60)
    while True:
        log = re.split(r'(?m)^FW89 \S+ board=', phone.text(0))[-1]
        held = [m.end() for m in re.finditer(r'(?m)^input: END held at start', log)]
        if not held or re.search(r'(?m)^(?!\d{4}-).*input: END released',
                                    log[held[-1]:]):
            break
        if deadline.expired():
            failures.append('switch-off: no "input: END released"')
            return False
        time.sleep(0.5)
    start = phone.size()
    if not phone.send('fw89 test-cfg trace=1 noanim=1', r'test-cfg: (?:OK|FAIL)'):
        failures.append('switch-off: no answer to test-cfg')
    phone.wait_after(start, r'ui: shown (\S+) keys', 10)
    start = phone.size()
    emu_ok('key', phone.name, f'{QEMU_KEYS[keys["end"]]}:{SHORT_MS}')
    if not phone.wait_after(start, r'ui: shown home\+sheet', 20):
        failures.append('switch-off: END on the idle screen did not open its menu')
        return False
    emu_ok('key', phone.name, f'{QEMU_KEYS[keys["center"]]}:{SHORT_MS}')
    # The power can go before the console has sent its last lines: then the emulator has ended.
    if not phone.wait_after(start, r'power: off', 60) and emu_ok('mon', phone.name, 'info status'):
        failures.append('switch-off: no "power: off", and the phone is on')
        return False
    print('logs: switched off', flush=True)
    return True


def after_crash(a, phone, flash, n, seq, failures, safe=True):
    """The flash after the panic holds the unchecked exit record and the report; after the
    start it is crash-<n>.log and both are checked."""
    e = Exit(a.board, flash)
    if safe:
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
    # The logs worker can finish copying EXIT after the UI and shell are ready.
    wanted = rf'logs: crash report /data/fw89var/logs/crash-{n}\.log from EXIT seq {seq}: [^\n]*'
    if not phone.wait_after(0, wanted, 30):
        failures.append(f'crash {n}: no copy of EXIT seq {seq} announced on the console')
        return
    log = phone.output(f'cat /data/fw89var/logs/crash-{n}.log') or ''
    for what in (r'FW89 crash report', r'kind: panic', r'pc [0-9a-f]{8} lr [0-9a-f]{8}',
                 r'r0  [0-9a-f]{8}', r'stack [0-9a-f]{8}-[0-9a-f]{8}, \d+ words from sp',
                 r'\n[0-9a-f]{8}:( [0-9a-f]{8}){1,8}\n', r'last lines:', r'dump:'):
        if not re.search(what, log):
            failures.append(f'crash-{n}.log has no "{what}"')
    dmesg = phone.output_with('cat /data/fw89var/logs/dmesg.log', wanted)
    if not re.search(wanted, dmesg):  # so many starts fill a file, and the line is in the one before
        dmesg = phone.output_with('cat /data/fw89var/logs/dmesg.old.log', wanted)
    line = re.search(wanted, dmesg)
    if not line:
        failures.append(f'dmesg.log has no "logs: crash report /data/fw89var/logs/crash-{n}.log '
                        f'from EXIT seq {seq}"')
    else:
        print(line.group(0), flush=True)


def checked_after(a, name, n, seq, failures):
    """After the start that copied it: the exit record and its parts are F0, that start added no
    turn-off record, and the stock would accept the region."""
    e = Exit(a.board, ROOT / 'build/run' / name / 'flash.bin')
    stock_safe(e, f'crash {n} after the start', failures)
    rec = [x for x in e.exits() if x[0] == seq]
    _, statuses, _ = e.report(seq)
    if not rec or rec[0][1] != 0xF0 or not statuses or any(st != 0xF0 for st in statuses):
        failures.append(f'crash {n}: seq {seq} and its parts not checked (F0): {rec} {statuses}')
    later = [x for x in e.exits() if x[0] > seq and x[2] == 1]
    if later:
        failures.append(f'crash {n}: a turn-off record after seq {seq}: {later}')


def damaged(a, phone, name, failures):
    """A third crash whose region then has a written byte behind its last record."""
    if not boot(a, name, power_cycle(a, name, 40)):
        failures.append(f'no "{READY}" before the third crash')
        return
    seq = crash(phone, failures)
    if seq is None:
        return
    flash = power_cycle(a, name, 41)
    before = Exit(a.board, flash)
    start, _, layout = region(a.board)
    at = before.end + 64
    data = bytearray(Path(flash).read_bytes())
    data[start + ((at // 16) * 32 + at % 16 if layout == 'a-half' else at)] = 0
    Path(flash).write_bytes(bytes(data))
    if not boot(a, name, flash):
        failures.append(f'no "{READY}" with a damaged EXIT')
        return
    after_crash(a, phone, flash, 3, seq, failures, safe=False)
    if not phone.wait_after(0, r'logs: EXIT damaged(.|\n)*logs: EXIT 1 crash copied[^\n]*, compacted,', 30):
        failures.append('a damaged EXIT: not logged or not rewritten')
    if 'exit' in (phone.output('ls /data/fw89var/logs') or 'exit'):
        failures.append('a damaged EXIT: its saved records are still in /data')
    emu_ok('stop', name)
    checked_after(a, name, 3, seq, failures)
    after = Exit(a.board, ROOT / 'build/run' / name / 'flash.bin')
    # Without room for all, only the oldest read ones may go (doc/logs.md).
    kept = [y[0] for y in after.exits()]
    lost = [x[0] for x in before.exits() if x[2] != 1 and x[0] not in kept and
            (x[1] == 0xF8 or not kept or x[0] > min(kept))]
    if lost:
        failures.append(f'a damaged EXIT: crashes {lost} are gone')
    print(f'logs: EXIT damaged at 0x{at:x}: {len(after.exits())} of {len(before.exits())} records kept',
          flush=True)


def no_data(a, phone, name, failures):
    """No volume in /data's flash can be mounted, and EXIT is full: a crash still finds room, and
    its report stays in EXIT over the next start."""
    emu_ok('stop', name)
    flash = power_cycle(a, name, 50)
    fill_exit(a.board, flash, 0x1800)
    m = json.loads((ROOT / 'build' / a.board / 'gen/flashmap.json').read_text())['flash']
    data = bytearray(Path(flash).read_bytes())
    r = next(r for r in m['region'] if r['name'] == 'data')
    start = r['start'] - m['base']
    for block in range(start, start + r['size'], m['block']):
        for at in (block, block + m['block'] - 32):
            data[at:at + 32] = bytes(32)
    Path(flash).write_bytes(bytes(data))
    if not boot(a, name, flash) or \
            not phone.wait_after(0, r'logs: EXIT \d+ crash[^\n]*, compacted from RAM,', 60):
        failures.append('no /data: a full EXIT is not compacted from RAM')
        return
    if 'dmesg.log' in (phone.output('ls /data/fw89var/logs') or ''):
        failures.append('no /data: it is mounted all the same')
    seq = crash(phone, failures)
    if seq is None:
        return
    flash = power_cycle(a, name, 51)
    whole = Exit(a.board, flash).report(seq)
    if not boot(a, name, flash) or \
            not phone.wait_after(0, r'logs: EXIT: 1 crash not copied to /data, 0 dropped', 60):
        failures.append('no /data: the start after the crash does not name it')
    emu_ok('stop', name)
    after = Exit(a.board, ROOT / 'build/run' / name / 'flash.bin')
    stock_safe(after, 'without /data', failures)
    if whole[0] is None or after.report(seq)[0] != whole[0] or set(after.report(seq)[1]) != {0xF8}:
        failures.append(f'no /data: the report of seq {seq}: {whole[2]} {after.report(seq)[2]}')
    else:
        print(f'logs: without /data: EXIT compacted from RAM, then seq {seq} with {len(whole[0])} bytes '
              'stays unread in it', flush=True)


def installed(a, base, flash):
    """The phone as a user has it: the stock's volumes and its EXIT log stay, for only these
    volumes' sectors are made writable at the mount."""
    out = ROOT / 'build' / a.board
    image = (out / f'fw89-{a.board}.img').read_bytes()
    data = bytearray(Path(base).read_bytes())
    data[0x80000:0x80000 + len(image)] = image
    flash.write_bytes(data)
    data_image.install_default_packages(a.board, flash, out / 'gen/flashmap.json')


def check(a, base, name):
    flash = ROOT / 'build' / a.board / f'flash-{name}.bin'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board])
    if a.spansion:
        installed(a, base, flash)
    else:
        run(FW89 + ['flash', '--board', a.board, '--base', base, '--out', flash])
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
                  r'logs: EXIT 0 crashes copied, turn-off Undervoltage_REG_2a recorded ']
        for _ in range(3):
            dmesg = phone.output('cat /data/fw89var/logs/dmesg.log')
            if dmesg is None:
                return ['no answer to cat /data/fw89var/logs/dmesg.log']
            lines = [ln for ln in dmesg.split('\n') if re.match(STAMP, ln)]
            print(f'logs: dmesg.log {len(lines)} stamped lines', flush=True)
            wanted = [w for w in wanted if not any(re.match(STAMP + w, ln) for ln in lines)]
            if not wanted:
                break
        for what in wanted:
            failures.append(f'dmesg.log has no stamped line "{what}"')
        if any('logs: flush' in ln for ln in lines):
            failures.append("dmesg.log holds the command thread's replies")

        # D113: after a start and a restart, FW89's own files are in /data/fw89var only.
        start = phone.size()
        phone.send('fw89 restart', r'.')
        if not phone.wait_after(start, r'FW89 [0-9a-f]{8}', 120) or \
                not phone.wait_after(start, READY, 180):
            return failures + ['the phone did not start again after "fw89 restart"']
        top = phone.output_with('ls /data', r'(?m)^\s*fw89var/')
        stray = re.findall(OLD_PLACES, top, re.M)
        if stray or not re.search(r'^\s*fw89var/', top, re.M):
            failures.append(f'/data: FW89 files outside /data/fw89var {stray} or no fw89var/: {top}')
        var = phone.output_with('ls /data/fw89var', r'logs/(.|\n)*settings/|settings/(.|\n)*logs/')
        for what in ('logs/', 'settings/'):
            if what not in var:
                failures.append(f'/data/fw89var has no {what}: {var}')
        print(f'logs: /data/fw89var holds {" ".join(var.split()[1:])}', flush=True)

        assertion(phone, failures)

        first = flash
        # A switch-off and a power cycle: one more turn-off record.
        if not switch_off(a, phone, failures):
            return failures
        flash = power_cycle(a, name, 0)
        before = Exit(a.board, flash)
        stock_safe(before, 'after the switch-off', failures)
        offs = [x for x in before.exits() if x[2] == 1]
        if not before.records or before.records[0][2] != 1 or \
                not any(r[2] == 2 for r in before.records) or not offs:
            failures.append(f'after the switch-off: EXIT has no header, firmware info or '
                            f'turn-off record: {before.exits()}')
        if not boot(a, name, flash):
            return failures + [f'no "{READY}" after the switch-off']
        cut(phone, 'the switch-off', False, failures)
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
        cut(phone, 'a cut of the power', True, failures)

        # D101: a panic stops the phone (no restart, D83); the report survives in EXIT.
        for n in (1, 2):
            seq = crash(phone, failures, 'crash' if n == 1 else 'align')
            if seq is None:
                return failures
            flash = power_cycle(a, name, 10 + n)
            if not boot(a, name, flash):
                return failures + [f'crash {n}: no "{READY}" after the power cycle']
            after_crash(a, phone, flash, n, seq, failures)
            cut(phone, f'crash {n}', True, failures)
            ls = phone.output('ls /data/fw89var/logs') or ''
            for k in range(1, n + 1):
                if f'crash-{k}.log' not in ls:
                    failures.append(f'crash {n}: /data/fw89var/logs has no crash-{k}.log')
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
        wanted = r'logs: EXIT [^\n]*, compacted,'
        dmesg = phone.output_with('cat /data/fw89var/logs/dmesg.log', wanted)
        if 'logs: EXIT ' not in dmesg:  # as in after_crash(): in the file before
            dmesg = phone.output_with('cat /data/fw89var/logs/dmesg.old.log', wanted)
        line = [ln for ln in dmesg.split('\n') if 'logs: EXIT ' in ln]
        if not line or ', compacted,' not in line[-1]:
            failures.append(f'compaction: {line[-1] if line else "no logs: EXIT line"}')
        else:
            print(line[-1], flush=True)
        if not phone.send('echo after-compaction > /data/fw89var/logs/compact.txt', r'.') or \
                'after-compaction' not in (phone.output('cat /data/fw89var/logs/compact.txt') or ''):
            failures.append('compaction: /data not written and read back after it')
        emu_ok('stop', name)
        done = Exit(a.board, ROOT / 'build/run' / name / 'flash.bin')
        stock_safe(done, 'after the compaction', failures)
        kept_as_was(a.board, first, ROOT / 'build/run' / name / 'flash.bin', failures)
        if done.free <= full.free + 0x2000:
            failures.append(f'compaction: 0x{done.free:x} free after it')
        damaged(a, phone, name, failures)
        # The last run's flash, for a stock boot on top (doc/hw/exit-crashlog.md, "Tests").
        shutil.copyfile(ROOT / 'build/run' / name / 'flash.bin',
                        ROOT / 'build' / a.board / f'flash-{name}-exit.bin')
        no_data(a, phone, name, failures)
    finally:
        emu_ok('stop', name)
    return failures


# --- SGOLD (D117): the image has no console; faults come in through the emulator's gdb
# server, and EXIT is read from the flash file. ---------------------------------------------------

SG_OUT = ROOT / 'build/sgold'
SG_ELF = SG_OUT / 'fw89-sgold.elf'
GDB_PORT = 1234
# A press of a role key draws through input_role_name() on the UI thread (port_nuttx.c ks_key).
GDB_BREAK = 'input_role_name'
UNMAPPED = 0xDEAD0000


def sg_symbol(name):
    out = subprocess.run(['arm-none-eabi-nm', SG_ELF], check=True, capture_output=True,
                         text=True).stdout
    m = re.search(rf'^([0-9a-f]{{8}}) \w {re.escape(name)}$', out, re.M)
    if not m:
        raise SystemExit(f'{SG_ELF.name}: no symbol {name}')
    return int(m.group(1), 16)


def sg_load_r0():
    """An instruction in FW89's code that loads through r0 (the data abort's place)."""
    out = subprocess.run(['arm-none-eabi-objdump', '-d', '--no-show-raw-insn', SG_ELF], check=True,
                         capture_output=True, text=True).stdout
    m = re.search(r'^\s*(a0[89a-d][0-9a-f]{5}):\s+ldr\s+r\d+, \[r0\]$', out, re.M)
    return int(m.group(1), 16)


def sg_boot(a, name, flash, gdb_cmds=None):
    """Starts the SGOLD phone; with gdb_cmds, gdb continues it and runs them at the key's
    breakpoint (sg_key), then detaches. Returns (phone, gdb process) once the UI is up."""
    args = ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial', '--rw',
            '--sim', 'none', '--trace-io', 'PMIC']
    run(EMU + args + (['--gdb'] if gdb_cmds else []))
    gdb = None
    if gdb_cmds:
        script = ROOT / 'build/run' / name / 'inject.gdb'
        script.write_text('\n'.join(['set pagination off', 'set confirm off',
                                      # 2 s by default: an answer later than that is taken for the
                                      # next question's
                                      'set remotetimeout 120', 'set architecture armv5te',
                                      f'target remote localhost:{GDB_PORT}',
                                      f'hbreak *0x{sg_symbol(GDB_BREAK):x}', 'continue',
                                      *gdb_cmds, 'delete', 'detach', 'quit']) + '\n')
        gdb = subprocess.Popen(['gdb-multiarch', '-nx', '-batch', '-x', script],
                               stdout=open(script.with_suffix('.log'), 'w'), stderr=subprocess.STDOUT)
    phone = Phone(name)
    if not emu_ok('wait', name, '--serial', READY, '--timeout', 240):
        return None, gdb
    emu_ok('wait', name, '--seconds', 4)
    return phone, gdb


def sg_key(a, phone):
    """The centre key on the idle screen (a role key): the breakpoint's moment."""
    from sgold_shell import monitor
    monitor(phone.name, 'sendkey kp_enter 100')


def sg_cycle(a, name, n):
    emu_ok('stop', name)
    kept = SG_OUT / f'flash-{name}-cycle{n}.bin'
    shutil.copyfile(ROOT / 'build/run' / name / 'flash.bin', kept)
    return kept


def sg_crash(a, name, flash, failures):
    """A data abort on the UI thread (r0 unmapped, pc at a load through r0): the panic writes the
    report into EXIT and the phone stops. Returns (seq, flash after)."""
    phone, gdb = sg_boot(a, name, flash, [f'set $r0 = 0x{UNMAPPED:x}',
                                          f'set $pc = 0x{sg_load_r0():x}'])
    if not phone:
        failures.append('crash: no UI')
        return None, None
    start = phone.size()
    sg_key(a, phone)
    phone.wait_after(start, rf'(?:{WRITTEN}|{NOT_WRITTEN})', 180)
    gdb.wait(30)
    text = phone.text(start)
    good, bad = re.search(WRITTEN, text), re.search(NOT_WRITTEN, text)
    if bad or not good:
        failures.append(f'crash: {bad.group(0) if bad else "no report line"}: {text[-600:]}')
        return None, None
    print(f'logs: {good.group(0)}', flush=True)
    if re.search(r'Data_Abort|data abort|Data abort', text, re.I) is None:
        failures.append('crash: no data abort in the panic')
    # S66 mutes, routes RINGIN, then restores the route and gain. The other boards use
    # the stock's click (doc/hw/pmic.md, "Crash sound").
    trace = ROOT / 'build/run' / name / 'trace.log'
    sound, expected = ('ringer route', CRASH_RINGIN) if a.board == 's66' else ('click', CRASH_CLICK)
    for _ in range(20):
        writes = re.findall(r'\[PMIC\] WRITE\[1\] ([0-9A-F]{2}): ([0-9A-F]{2})',
                            trace.read_text(errors='replace'))
        last = writes[-len(expected):]
        if last == expected:
            values = ' '.join(f'{reg}={value}' for reg, value in last)
            print(f'logs: crash {sound} {values}', flush=True)
            break
        time.sleep(.5)
    else:
        failures.append(f'crash: expected PMIC {sound} writes {expected}, got {last}')
    return int(good.group(1)), sg_cycle(a, name, f'crash{good.group(1)}')


def check_sgold(a, base, name):
    sys.path.insert(0, str(ROOT))
    from tools.sgold.full import package
    if not a.no_build:
        run(FW89 + ['build', '--board', 'sgold'])
    flash = SG_OUT / f'flash-{name}.bin'
    flash.unlink(missing_ok=True)
    package(a.board, Path(base).read_bytes(), SG_ELF.with_suffix('.img').read_bytes(), flash)
    failures = []
    stock = Exit(a.board, base)
    print(f'logs: the stock\'s EXIT: {len(stock.exits())} records, 0x{stock.free:x} free', flush=True)
    unread = sum(1 for r in stock.exits() if r[1] == 0xF8 and r[2] != 1)
    copied = rf'{unread} crash{"" if unread == 1 else "es"} copied'
    try:
        # The first start writes FW89's firmware info and the turn-off behind the stock's records.
        # These emulator boards use D1094DB, with ID FC and TURNOFF_REASON 01 on power-on.
        phone, _ = sg_boot(a, name, flash)
        if not phone:
            return ['no UI on the first start']
        text = phone.text(0)
        for what in (rf'sgold: crash log in EXIT at {0xA0000000 + region(a.board)[0]:08x}',
                     r'pmic: id 0xfc \(Dialog model 4 revision 15, type 0\), last turn-off '
                     r'0x01 overvoltage-vbatt',
                     rf'logs: EXIT {copied}, turn-off Overvoltage_VBATT recorded \(0\), firmware '
                     r'info written'):
            if not phone.wait_after(0, what, 30):
                failures.append(f'first start: no "{what}"')
        # The monitor's reset is a power-on for the PMIC too: no reason left, nothing to record. A real
        # restart is sgold_restart.py's.
        from sgold_shell import monitor
        start = phone.size()
        monitor(name, 'system_reset')
        if not phone.wait_after(start, r'logs: EXIT 0 crashes copied, turn-off No_Reason_Stored not '
                                r'recorded \(\S+\), firmware info unchanged', 120):
            failures.append('reset: the turn-off is not "not recorded"')
        phone.wait_after(start, READY, 120)
        emu_ok('wait', name, '--seconds', 4)
        text = phone.text(0)
        first = Exit(a.board, sg_cycle(a, name, 0))
        stock_safe(first, 'first start', failures)
        # What the stock had stays, its unread records marked checked. A log without room for a whole
        # crash report is rewritten first, with the stock's newest exits.
        n = len(stock.records)
        exits, before = ([r[4] for r in e.records if r[2] == 3] for e in (first, stock))
        compacted = re.search(r'logs: EXIT .*, compacted,', text)
        was, now = ([(*r[:3], 0xF0 if r[2] == 3 else r[3], r[4]) for r in e.records[:n]]
                    for e in (stock, first))
        if compacted:
            print(f'logs: first start: compacted, {len(exits) - 1} of the stock\'s exits kept', flush=True)
            if stock.free > 0x9000 or len(exits) < 20 or exits[:-1] != before[1 - len(exits):]:
                failures.append(f'first start: compacted at 0x{stock.free:x} free, {len(exits)} exits')
        elif was != now or [r[2] for r in first.records[n:]] != [2, 3]:
            failures.append(f'first start: {len(first.records)} records on {n} of the stock\'s, the new '
                            f'kinds {[r[2] for r in first.records[n:]]}')
        elif first.records[-1][4][4:6] != b'\3\1' or first.exits()[-1][2:4] != (1, 9) or \
                first.records[-1][4][10] != 1:
            failures.append(f'first start: the turn-off is {first.exits()[-1]}')

        # D101 on SGOLD: two panics, each copied at the next start and marked checked.
        flash = SG_OUT / f'flash-{name}-cycle0.bin'
        for n in range(unread + 1, unread + 3):
            seq, flash = sg_crash(a, name, flash, failures)
            if seq is None:
                return failures
            e = Exit(a.board, flash)
            stock_safe(e, f'crash {n} before the start', failures)
            rec = [x for x in e.exits() if x[0] == seq]
            if not rec or rec[0][1] != 0xF8 or rec[0][2:5] != (2, 0x205, 'Data_Abort!'):
                failures.append(f'crash {n}: no unchecked exit record of an abort, record seq {seq}: {rec}')
            data, statuses, why = e.report(seq)
            if data is None or any(st != 0xF8 for st in statuses):
                failures.append(f'crash {n}: the report of seq {seq}: {why or statuses}')
            else:
                print(f'logs: crash {n}: EXIT seq {seq} "{rec[0][4]}", report {len(data)} '
                      f'bytes in {len(statuses)} parts', flush=True)
            phone, _ = sg_boot(a, name, flash)
            line = rf'logs: crash report /data/fw89var/logs/crash-{n}\.log from EXIT seq {seq}: '
            if not phone or not phone.wait_after(0, line, 30):
                failures.append(f'crash {n}: no "{line}"')
            else:
                print(re.search(line + r'[^\n]*', phone.text(0)).group(0), flush=True)
            if not phone or not phone.wait_after(0, rf'logs: EXIT 1 crash copied', 30):
                failures.append(f'crash {n}: no "logs: EXIT 1 crash copied"')
            flash = sg_cycle(a, name, f'after{n}')
            e = Exit(a.board, flash)
            stock_safe(e, f'crash {n} after the start', failures)
            rec = [x for x in e.exits() if x[0] == seq]
            _, statuses, _ = e.report(seq)
            if not rec or rec[0][1] != 0xF0 or not statuses or any(st != 0xF0 for st in statuses):
                failures.append(f'crash {n}: seq {seq} and its parts not checked: {rec} {statuses}')

        # A watchdog stop: every client's timeout cut to 1 ms and its idle flag cleared
        # (platform/watchdog/watchdog.c struct client, 48 bytes: timeout_ms at 4, idle at 21), so
        # the next check finds one missed, as a hung thread's; the PMIC watchdog is no longer served (the emulator doesn't switch off:
        # doc/emu-gaps). The hang's report is written like a panic's.
        clients = sg_symbol('clients')
        phone, gdb = sg_boot(a, name, flash, [
            cmd for client in range(clients, clients + 8 * 48, 48)
            for cmd in (f'set {{unsigned int}}0x{client + 4:x} = 1',
                        f'set {{unsigned char}}0x{client + 21:x} = 0')])
        if not phone:
            return failures + ['watchdog: no UI']
        start = phone.size()
        sg_key(a, phone)
        if not phone.wait_after(start, r'wdt: \w+ missed its heartbeat for \d+ ms, switching off', 30):
            failures.append('watchdog: no "missed its heartbeat ... switching off"')
        elif not phone.wait_after(start, rf'(?:{WRITTEN}|{NOT_WRITTEN})', 30) or \
                not re.search(WRITTEN, phone.text(start)):
            failures.append(f'watchdog: no report written: {phone.text(start)[-600:]}')
        else:
            print('logs: ' + re.search(r'wdt: \w+ missed[^\n]*', phone.text(start)).group(0), flush=True)
        gdb.wait(30)
        flash = sg_cycle(a, name, 'wdt')
        hung = Exit(a.board, flash).exits()[-1]
        if hung[1:4] != (0xF8, 2, 0) or 'missed its' not in hung[5]:
            failures.append(f'watchdog: the hang\'s exit record is {hung}')
        phone, _ = sg_boot(a, name, flash)
        if not phone or not phone.wait_after(0, r'logs: EXIT 1 crash copied', 30):
            failures.append('watchdog: the next start did not log "logs: EXIT 1 crash copied"')

        # A nearly full sector: the start compacts it with IRQs on, under the storage's bus lock.
        flash = sg_cycle(a, name, 'full')
        fill_exit(a.board, flash, 0x1800)
        full = Exit(a.board, flash)
        print(f'logs: EXIT filled, 0x{full.free:x} free', flush=True)
        phone, _ = sg_boot(a, name, flash)
        if not phone or not phone.wait_after(0, r'logs: EXIT [^\n]*, compacted,', 60):
            failures.append('compaction: no "compacted" in the logs: EXIT line')
        emu_ok('stop', name)
        done_flash = sg_cycle(a, name, 'compacted')
        done = Exit(a.board, done_flash)
        stock_safe(done, 'after the compaction', failures)
        if done.free <= full.free + 0x2000:
            failures.append(f'compaction: 0x{done.free:x} free after it')

        # As a phone leaves the factory: the stock uses 0x200 bytes behind such a header. The flash of the
        # first start, as no copy of the log for a rewrite is on it.
        flash = SG_OUT / f'flash-{name}-new.bin'
        shutil.copyfile(SG_OUT / f'flash-{name}-cycle0.bin', flash)
        data, (start, size, _) = bytearray(flash.read_bytes()), region(a.board)
        data[start:start + size] = b'\0\0\1\xF8' + b'\xFF' * (size - 4)
        flash.write_bytes(data)
        phone, _ = sg_boot(a, name, flash)
        if not phone or not phone.wait_after(0, r'logs: EXIT [^\n]*, compacted,', 60):
            failures.append('a new phone: no "compacted" in the logs: EXIT line')
        emu_ok('stop', name)
        new = Exit(a.board, ROOT / 'build/run' / name / 'flash.bin')
        stock_safe(new, 'a new phone', failures)
        if new.records[0][1] != 1 or [r[2] for r in new.records] != [1, 2, 3]:
            failures.append(f'a new phone: records {[r[:4] for r in new.records]}')

        # EXIT's neighbours in its partition and the rest FW89 never writes.
        last, was = done_flash.read_bytes(), Path(base).read_bytes()
        for region_name, runs in boardgen.SGOLD_MAPS[boardgen.R65_MAPS[a.board][0]].items():
            for at, end in runs:
                if region_name in ('BCORE', 'EELITE', 'EEFULL') and last[at:end] != was[at:end]:
                    failures.append(f'{region_name} was written')
        restored = SG_OUT / f'flash-{name}-stock.bin'
        restored.unlink(missing_ok=True)
        package(a.board, Path(base).read_bytes(), SG_ELF.with_suffix('.img').read_bytes(), done_flash,
                restore=restored, after_run=True)
    finally:
        emu_ok('stop', name)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 's68', 'c81', *SGOLD])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: logs-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--spansion', action='store_true', help='S75, C81: with a Spansion flash')
    a = p.parse_args()
    if a.spansion and a.board not in ('s75', 'c81'):
        p.error('--spansion is the S75\'s and C81\'s')
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'SKIP {a.board}: logs: FW89_FULLFLASH_{a.board.upper()} is not set')
        sys.exit(77)
    test = check_sgold if a.board in SGOLD else check
    failures = test(a, str(Path(base).resolve()), a.name or f'logs-{a.board}')
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: logs')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
