#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Every hang and every crash leaves its report (doc/logs.md "Crash reports"), in the emulator, on
the flash image. For each way "fw89 hang" knows: the phone hangs or crashes, the PMIC switches
it off, and the next start has crash-<n>.log. Its content is checked: the kind, the thread, the
registers, calls that lead to the function that was made to fail (by the image's symbols), the table
of all threads, the log's last line, written less than 30 s before and in no dmesg.log, and a size
that only a full report has. Each way starts from the flash the one before left, and no record of
EXIT may be lost on the way. At the end Developer > Exit log has to show the newest report. A deep
sleep that doesn't end ("sleep") can write nothing: there the next start tells where the phone was. A
switch-off that hangs in its last steps ("off") writes nothing either: the PMIC ends it.

  test/emu/hang_test.py --board el71|s75|c81 --part hang|panic|flash|sleep|off [--name N] [--no-build]
      [--spansion] [--ways "loop ..."]
"""
import argparse
import bisect
import os
import re
import subprocess
import sys
import time
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402
import logs_test as logs  # noqa: E402
import uidemo  # noqa: E402
from power_test import emu_running, fw89  # noqa: E402

THREAD = r'\n *\d+ +\d+ \S+ +[0-9a-f]{8} [0-9a-f]{8} [0-9a-f]{8} +\d+/\d+ +'
# way: the report's kind, its task (None: any) and what else it says.
HANG = r'hang \(a thread stopped answering\)'
WAYS = {
    'loop': (HANG, 'hang-loop',
             [r'where: hang-loop missed its heartbeat for \d+ ms', r'hang-loop: ready']),
    'block': (HANG, 'hang-block',
              [r'hang-block waits for the lock at ', r'held by hang-holder pid \d+, sleep, pc ',
               THREAD.replace(r'\S+', r'lock:\d+') + 'hang-block\n']),
    'starve': (r'hang \(the watchdog thread did not run\)', 'hang-starve', [r'\nwatchdog: ready']),
    'masked': (r'hang \(interrupts masked\)', 'hang-masked', []),
    'abort': (r'panic', 'hang-abort', [r'Data abort', r'\nwhere: \S*arm_dataabort\.c:']),
    'assert': (r'panic', 'hang-assert', [r'\nwhere: \S*fw89_hang_test\.c:\d+ ']),
    'nested': (r'panic', 'hang-nested', [r'\[a fault in the threads: pc [0-9a-f]{8} ', r'\ndump:']),
    # The assertion ends only its task, until its report faults: then that is in EXIT, from its start on, and
    # each time the section faults it goes on with the next.
    'task': (r'assertion in a thread', 'hang-task',
             [r'\nwhere: \S*fw89_hang_test\.c:\d+ ', r'\[a fault in the stack: pc [0-9a-f]{8} [^\n]*\n(.*\n)*'
              r'kind: (.*\n)*\[a fault in the stack: pc ']),
    'overflow': (r'panic', 'stack-ovf', [r'\nwhere: stack overflow\n']),
    'badsp': (r'panic', 'hang-badsp', [r'sp dead0000 ', r'sp is on no stack']),
    'irq': (r'panic', None, [r', in an interrupt\n']),
    'busy': (r'panic', 'hang-busy', [THREAD + 'hang-writer\n']),
    'flash': (r'panic', 'hang-flash', [r'Data abort']),
    # The hang's report has no place in EXIT and returns: the crash after it stops everything again,
    # has its report, and until then nothing raised the charge gate. The watchdog's thread has ended
    # by then, and the PMIC cuts the dump's end off: the hang had the last lease.
    'noexit': (r'panic', 'hang-noexit', [r'hang: gate=0\n', r'crash: stopped radio=\d sim=\d charge=0']),
}
PARTS = {'hang': 'loop block starve masked noexit', 'panic': 'abort assert nested task overflow badsp irq',
         'flash': 'busy flash', 'sleep': 'sleep', 'off': 'off'}
# The least a whole report has, in bytes: a panic also has the log and NuttX's dump, unless the
# report itself faulted.
SIZE = {'nested': 3000, 'task': 3000, **{way: 4500 for way in PARTS['hang'].split()}, 'noexit': 3000}
SIZE_PANIC = 9000
OFF_MARK = 0xFE000000  # HAL_RTC_MARK(HAL_RTC_MARK_OFF, 0, 0), hal/rtc.h
FUNCTION = {'overflow': 'overflow_thread'}


def hang(phone, way, failures):
    """Until the phone is off."""
    start = phone.size()
    phone.send('fw89 stack overflow' if way == 'overflow' else f'fw89 hang {way}', r'.')
    for _ in range(80):
        if not emu_running(phone.name):
            break
        logs.emu_ok('wait', phone.name, '--seconds', 0.5)
    else:
        failures.append(f'{way}: the PMIC did not switch the phone off')
    text = phone.text(start)
    line = re.search(r'crash: [^\n]*', text)
    print(f'hang: {way}: {line.group(0) if line else "no crash line on the console"}', flush=True)


def saved(phone, n):
    """crash-<n>.log of the stopped phone, read through sieffs; '' without one."""
    m = re.search(r'data: /data sieffs, (\d+) blocks of (\d+) KiB at (0x[0-9a-f]+)', phone.text(0))
    if m:
        start, block, count = int(m[3], 16), int(m[2]) * 1024, int(m[1])
    else:  # the stock's volumes
        board = tomllib.loads((ROOT / f'boards/{phone.board}.toml').read_text())
        ffs = next(v for v in board['stock_ffs'] if v['name'] == 'FFS_0')
        start, block = ffs['start'], board['flash']['block']
        count = ffs['blocks']
    out = ROOT / 'build/run' / phone.name / 'crash.log'
    out.unlink(missing_ok=True)
    subprocess.run([fw89.build_mksieffs(), ROOT / 'build/run' / phone.name / 'flash.bin',
                    str(start - 0xA0000000), str(block), str(count), fw89.DATA_LAYOUT[phone.board].upper(),
                    'FFS_0', '2048', 'get', f'/fw89var/logs/crash-{n}.log', out],
                   env={**os.environ, 'SIEFFSIMG_RO': '1'}, capture_output=True)
    return out.read_text(errors='replace') if out.exists() else ''


def image(board):
    return ROOT / 'build' / board / f'fw89-{board}.elf'


def calls(board, text):
    """The functions pc, lr and the calls of a report lie in, by the image's symbols."""
    out = subprocess.run(['arm-none-eabi-nm', '-n', image(board)], check=True, capture_output=True,
                         text=True).stdout
    symbols = [(int(f[0], 16), f[2]) for f in map(str.split, out.splitlines())
               if len(f) == 3 and f[1] in 'tT' and not f[2].startswith('$')]
    at = [m for line in re.findall(r'\n(?:pc|calls:) [^\n]*(?:\n {7}[0-9a-f ]+)*', text)
          for m in re.findall(r'\b[0-9a-f]{8}\b', line)]
    starts = [a for a, _ in symbols]
    names = []
    for a in at:
        i = bisect.bisect_right(starts, int(a, 16)) - 1
        if i >= 0 and symbols[i][1] not in names:
            names.append(symbols[i][1])
    return names


def viewer(phone, text, failures):
    """Developer > Exit log, the newest entry is the crash. The screen has the report TEXT has."""
    ui = uidemo.Phone(phone.name, phone.board)
    if not uidemo.boot_screen_gone(phone.name):
        failures.append('viewer: the boot screen stayed up')
        return
    m = re.findall(r'ui-state: \S+ keys (\d+)', phone.output('fw89 ui-state') or '')
    ui.releases = int(m[-1]) if m else 0
    for step in (lambda: ui.command('test-cfg trace=1 noanim=1 lang=en') or
                 ui.command('ui-status batt=76 card=0 play=none charging=0 locked=0'),
                 *[lambda k=k: ui.key(k) for k in ('center', '2', '5', 'center')]):
        if why := step():
            failures.append(f'viewer: {why}')
            return
    if ui.path != 'developer/developer-exit':
        failures.append(f'viewer: the front is {ui.path}')
        return
    phone.send('fw89 ui-text', r'ui-text: OK')
    shown = phone.text(phone.text(0).rfind('ui-text: developer-exit'))
    lines = [m[0] for m in re.finditer(r'(?m)^(?:kind|task|where|pc|calls): ?.*$', text)]
    missing = [line for line in lines if line not in shown]
    if not lines or missing:
        failures.append(f'viewer: Exit log\'s crash does not show {missing or "a report"}')
    else:
        print(f'hang: viewer: Exit log shows the report, "{lines[0]}", "{lines[1]}"', flush=True)


def check_report(phone, way, n, failures):
    kind, task, wanted = WAYS[way]
    text = saved(phone, n)
    for what in [rf'\nkind: {kind}', rf'\ntask: {task or "[^ ]+"} pid -?\d+', r'\npc [0-9a-f]{8} lr ',
                 r'\nr0  [0-9a-f]{8}', r'\nlast lines:\n' + logs.STAMP, r'\nthreads:\n',
                 *([] if way in ('nested', 'noexit') else [THREAD + 'watchdog\n']),
                 *([] if way in ('badsp', 'task') else [r'\nstack [0-9a-f]{8}-[0-9a-f]{8}, \d+ words from sp']),
                 *([] if way in ('badsp', 'nested') else [r'\ncalls: [0-9a-f]{8}']), *wanted]:
        if not re.search(what, text):
            failures.append(f'{way}: crash-{n}.log has no "{what}"')
    if f'hang: mark-{way}' not in text:
        failures.append(f'{way}: the log\'s last line before it is not in crash-{n}.log')
    if len(text) < SIZE.get(way, SIZE_PANIC):
        failures.append(f'{way}: crash-{n}.log has only {len(text)} bytes')
    function, chain = FUNCTION.get(way, f'hang_{way}'), calls(phone.board, text)
    if function not in chain:
        failures.append(f'{way}: crash-{n}.log leads to {chain}, not to {function}()')
    print(f'hang: {way}: calls: {" < ".join(chain[:6])}', flush=True)
    print(f'hang: {way}: crash-{n}.log {len(text)} bytes: '
          + ', '.join(m.group(1) for m in re.finditer(r'\n((?:kind|task|where): [^\n]*)', text)),
          flush=True)
    keep = ROOT / 'tmp/hang' / f'{phone.name}-{way}.log'
    keep.parent.mkdir(parents=True, exist_ok=True)
    keep.write_text(text)
    return text


def make_flash(a, base, flash):
    if a.spansion:
        logs.installed(a, base, flash)
    else:
        logs.run(logs.FW89 + ['flash', '--board', a.board, '--base', base, '--out', flash])


def check(a, base, name, ways):
    out = ROOT / 'build' / a.board
    flash = out / f'flash-{name}.bin'
    if not a.no_build:
        logs.run(logs.FW89 + ['build', '--board', a.board])
    make_flash(a, base, flash)
    phone, failures, last, n, before = logs.Phone(name), [], None, 0, []
    phone.board = a.board
    try:
        for way in [*ways, None]:
            if not logs.boot(a, name, flash):
                return failures + [f'no "{logs.READY}" after {last}']
            copied = last and phone.wait_after(0, rf'logs: crash report \S+/crash-{n + 1}\.log from '
                                               r'EXIT seq \d+: ', 30)
            if last and not way and copied:
                phone.send('fw89 logs flush', r'logs: flush')
                # The phone still runs: the flash file can be between two writes of the volume.
                for _ in range(10):
                    if text := saved(phone, n + 1):
                        break
                    logs.emu_ok('wait', name, '--seconds', 1)
                viewer(phone, text, failures)
            if way:
                # The report holds the log's end only: the SIM's start-up would push the mark out.
                phone.wait_after(0, r'Done reading SIM card', 30)
                # platform_hang_test() logs "mark-<way>" after this: only the report can have it.
                phone.send('fw89 logs flush', r'logs: flush')
                hang(phone, way, failures)
            else:
                phone.send('fw89 logs flush', r'logs: flush')
            flash = logs.power_cycle(a, name, 1)
            exit_ = logs.Exit(a.board, flash)
            logs.stock_safe(exit_, way or 'the end', failures)
            # A record keeps its place and content; only its status changes.
            records = [(pos, kind, body) for pos, _, kind, _, body in exit_.records]
            compacted = re.search(r'logs: EXIT \d+ crash[^\n]*, compacted,', phone.text(0))
            if records[:len(before)] != before and not compacted:
                failures.append(f'{way or "the end"}: EXIT lost older records')
            before = records
            if copied:
                n += 1
                check_report(phone, last, n, failures)
            elif last:
                failures.append(f'{last}: no report at the next start')
            last = way
    finally:
        logs.emu_ok('stop', name)
        for f in out.glob(f'flash-{name}*.bin'):
            f.unlink()
    return failures


def reset_in_sleep(name, stuck):
    """Resets the phone once it stands at STUCK. False if it went off before: it is looked at while
    paused, so its clock doesn't run on a slow host."""
    deadline = emu.PhoneDeadline(name, 120)
    try:
        while emu_running(name) and not deadline.expired():
            emu.monitor(name, 'stop')
            pc = re.search(r'R15=([0-9a-f]{8})', emu.monitor(name, 'info registers') or '')
            if pc and pc[1] == stuck:
                emu.monitor(name, 'system_reset')
                emu.monitor(name, 'cont')
                return True
            emu.monitor(name, 'cont')
    except (OSError, emu.EmuError):
        pass  # it went off between two of these
    return False


def check_sleep(a, base, name):
    """A deep sleep that never ends writes no report: the RTC's mark says where it stopped, and the
    next start logs it. The emulator's RTC keeps its registers over a reset only, so the stuck phone is
    reset before its PMIC switches it off: no watchdog turn-off, whose record would have the mark."""
    flash = ROOT / 'build' / a.board / f'flash-{name}.bin'
    make_flash(a, base, flash)
    device = f'siemens-{a.board}' + ('+spansion-dyb' if a.spansion else '')
    words = r'in deep sleep \d+ of \d+ frames, GSM off: the PLL did not lock'
    phone, stuck = logs.Phone(name), stuck_pc(a.board)
    try:
        for _ in range(4):
            logs.run(logs.EMU + ['start', name, '--device', device, '--flash', flash, '--serial', '--rw',
                                 '--accessory', 'none'])
            if not logs.emu_ok('wait', name, '--serial', logs.READY, '--timeout', 180) or \
                    not phone.send('fw89 radio off', 'radio: off 0'):
                return ['sleep: no start with GSM off']
            phone.send('fw89 hang sleep', r'.')
            start = phone.size()
            if reset_in_sleep(name, stuck):
                break
            logs.emu_ok('stop', name)
        else:
            return ['sleep: the phone did not stop in its sleep, or was off before the reset']
        if not phone.wait_after(start, rf'logs: the phone went off {words}', 90):
            return ['sleep: the next start does not say where the phone was']
        print('hang: sleep: ' + re.search(r'logs: the phone went off[^\n]*', phone.text(start))[0], flush=True)
        phone.wait_after(start, r'logs: EXIT \d+ crash', 30)
        logs.emu_ok('stop', name)
        exit_ = logs.Exit(a.board, ROOT / 'build/run' / name / 'flash.bin')
        failures = []
        logs.stock_safe(exit_, 'sleep', failures)
        return failures
    finally:
        logs.emu_ok('stop', name)
        flash.unlink(missing_ok=True)


def check_off(a, base, name):
    """A switch-off whose PMIC lock never comes back: no request reaches the PMIC, its watchdog switches
    the phone off, and the mark of a switch-off as asked isn't set (doc/hw/pmic.md)."""
    flash = ROOT / 'build' / a.board / f'flash-{name}.bin'
    make_flash(a, base, flash)
    device = f'siemens-{a.board}' + ('+spansion-dyb' if a.spansion else '')
    phone, trace = logs.Phone(name), ROOT / 'build/run' / name / 'trace.log'
    try:
        logs.run(logs.EMU + ['start', name, '--device', device, '--flash', flash, '--serial', '--rw',
                             '--trace-io', 'PMIC,GPIO,RTC', '--trace-time'])
        if not logs.emu_ok('wait', name, '--serial', logs.READY, '--timeout', 180):
            return ['off: no start']
        phone.wait_after(0, r'Done reading SIM card', 30)
        before, start = trace.stat().st_size, phone.size()
        phone.send('fw89 hang off', r'.')
        if not phone.wait_after(start, r'power: off', 30):
            return ['off: no switch-off']
        limit = emu.PhoneDeadline(name, 5)
        try:
            while emu_running(name) and not limit.expired():
                time.sleep(0.2)
        except (OSError, emu.EmuError):
            pass  # it went off meanwhile
        if emu_running(name, 5):
            return ['off: still on 5 s after "power: off"']
        with trace.open(errors='replace') as f:
            f.seek(before)
            writes = re.findall(r'\[\s*([\d.]+)\] \[(\w+)\]\s+WRITE\[\d\] ([0-9A-F]+): ([0-9A-F]+)', f.read())
        toggles = [float(t) for t, _, reg, _ in writes if reg == 'F4300118']
        failures = []
        if any(ch == 'PMIC' and reg == '0E' for _, ch, reg, _ in writes):
            failures.append('off: a request reached the PMIC, so nothing hung')
        if f'{OFF_MARK:08X}' in [v for _, ch, _, v in writes if ch == 'RTC']:
            failures.append('off: marked as a switch-off as asked')
        print(f'hang: off: the PMIC switched off, {len(toggles)} toggles of PM_WADOG in the last run, no '
              'request, no mark', flush=True)
        return failures
    finally:
        logs.emu_ok('stop', name)
        flash.unlink(missing_ok=True)


def stuck_pc(board):
    """The "b ." a sleep that finds no end stops at (hal/src/sccu/sccu.c, step 90)."""
    elf = image(board)
    text = subprocess.run(['arm-none-eabi-objdump', '-d', '--no-show-raw-insn', '--disassemble=hal_sccu_sleep',
                           elf], check=True, capture_output=True, text=True).stdout
    text += subprocess.run(['arm-none-eabi-objdump', '-d', '--no-show-raw-insn', '--disassemble=sleep_routine',
                            elf], check=True, capture_output=True, text=True).stdout
    return next(f'{int(m[1], 16):08x}' for m in re.finditer(r'(?m)^\s*([0-9a-f]+):\s+b\s+([0-9a-f]+) ', text)
                if m[1] == m[2])


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: hang-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--spansion', action='store_true', help='S75, C81: a Spansion flash')
    p.add_argument('--part', choices=PARTS, help='which ways (default: all)')
    p.add_argument('--ways', help='only these ways')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'hang_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    base, name = str(Path(base).resolve()), a.name or f'hang-test-{a.board}'
    a.ways = a.ways or PARTS.get(a.part) or ' '.join(PARTS.values())
    ways, failures = a.ways.split(), []
    if reported := [w for w in ways if w not in ('sleep', 'off')]:
        failures += check(a, base, name, reported)
    if 'off' in ways:
        failures += check_off(a, base, name)
    if 'sleep' in ways:
        failures += check_sleep(a, base, name)
    for f in failures:
        print(f'FAIL {f}')
    if not failures:
        for f in (ROOT / 'tmp/hang').glob(f'{name}-*.log'):
            f.unlink()
        print(f'PASS hang ({a.board}{" Spansion" if a.spansion else ""}): {a.ways}')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
