#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Restart in the emulator, on one board (doc/hw/watchdog.md facts 24-34, D20).

  ram:   the RAM-boot payload loaded over the cable (FW89_RAM_LOADER). Restart
         from the idle screen's Phone menu (EL71, S68; the S75's RAM boot has no display, so
         `fw89 restart` there). Afterwards the stock firmware starts from the flash: the boot ROM
         runs again (SCU_BOOT_FLAG = 1) and the stock takes PM_WADOG over (0x0D00, 0x0F00).
         On EL71 and S68, require the stock to keep servicing the watchdog for six guest
         seconds. Reject a PMIC switch-off request, rapid shutdown loop or second reset.
         The S75 check ends at takeover. --sdcard keeps the card attached across reset.
         Watchdog activity alone cannot prove that the SD hook or the UI ran.
  flash: the flash image; `fw89 restart`, then FW89 starts again ("fw89_main: start") and doesn't
         record the turn-off before the restart a second time (watchdog.md fact 35).

Both modes wait for an active virtual SIM and check the SIM deactivation and rail
readback before the reset. The PMIC model restores its reset defaults on SCU reset,
so a successful second boot alone cannot detect an active handoff.

In both, before the reset: the line "power: restart: SCU reset as the stock's (...)" reached the
console whole (the console is drained before the reset), and the trace shows the stock's restart
sequence: PM_WADOG low with its last edge at least 450 ms (trace time) before SCU_RST_CON = 0;
RF_CLK parked (0x100, 0x500, 0x2100, 0x100); EBU_BUSCON0/2 = 0x80520600 and BUSAP0/2 the board's
restart timing; CGU_CON1-3 = 0; SCU_BOOT_FLAG = 0, then SCU_RST_CON = 0. The RAM mode also prints
the first SRAM slot at 0x80000 before requesting restart (watchdog.md fact 31). EL71 and
S68 RAM: two `fw89 powerd set brightness` (a settings file written on powerd's thread) before the
menu's restart, and debug builds log powerd's stack high-water mark after its sync; the test
prints it and fails if less than 2 KiB stays free. The menu's restart must switch the radio off first. END is released before the menu restart. The emulator
doesn't model the physical PMIC window (doc/emu-gaps/2026-12-11-restart-hides-pmic-window.md). Every
instance is stopped. On EL71 check the final VBOOST shutdown and readback before the reset.

  test/emu/restart_test.py --board el71|s75|s68|c81 [--mode ram|flash] [--name N] [--no-build]
"""
import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from power_test import EMU, PMIC_POWER, POWEROFF, ROOT, Phone, emu_ok, run  # noqa: E402
from ramboot_test import SPEED, UI_UP, boot  # noqa: E402
import emu  # noqa: E402  (tools/emu, on the path through power_test)

SHORT_MS = 120
IDLE = rb'ui: shown home keys'
SHEET = rb'ui: shown home\+sheet'
METHOD = rb'power: restart: SCU reset as the stock\'s \([^\r\n]*\)\r?\n'
STACK = re.compile(rb'powerd: stack (\d+) of (\d+) before the restart')
STACK_FREE_MIN = 2048
CRASH = re.compile(rb'up_assert|PANIC|ui: FAIL|Assertion failed|stack overflow')

PM_WADOG, GPIO_DATA = 0xF4300118, 1 << 9
RF_CLK = 0xF430010C
RF_CLK_SEQ = [0x100, 0x500, 0x2100, 0x100]
EBU_BUSCON0, EBU_BUSCON2, EBU_BUSAP0, EBU_BUSAP2 = 0xF00000C0, 0xF00000D0, 0xF0000100, 0xF0000110
RESET_BUSCON = 0x80520600
RESET_BUSAP = {'el71': 0xFFFFFFFF, 's68': 0xFFFFFFFF, 'c81': 0xFFFFFFFF, 's75': 0x88F21000}
CGU_CON = (0xF45000A8, 0xF45000AC, 0xF45000B4)
SCU_RST_CON, SCU_BOOT_FLAG = 0xF4400014, 0xF4400078
WADOG_MIN = 0.45
WADOG_MAX = 3.0  # stock PMIC setting, watchdog.md fact 21
SERVICE_SECONDS = 6.0  # three stock periods of about 2.2 s
STOCK_TAKE_OVER = [0x0D00, 0x0F00]


class Failed(Exception):
    pass


def need(phone, pattern, start, what, timeout=60):
    m = phone.wait(pattern, start, timeout)
    if not m:
        raise Failed(what)
    return m


def split_at_reset(phone):
    """The trace before SCU_RST_CON = 0 and after it (QEMU's reset line isn't needed)."""
    events = [e for start in phone.trace() for e in start]
    for i, (_, ch, op, addr, val) in enumerate(events):
        if ch == 'SCU' and op == 'WRITE' and addr == SCU_RST_CON:
            return events[:i + 1], events[i + 1:]
    return events, []


def check_sim(before, failures):
    """Check actual line transitions and VSIM bit 4, including late audio writes."""
    sim_con, sim_clc = 0xF1300020, 0xF1300000
    active = 0x242c  # UART, reset, clock, I/O, enable
    clock_high = 0x1000
    transitions = []
    for _, channel, op, addr, value in before:
        if channel == 'SIM' and op == 'WRITE' and addr == sim_con:
            transitions.append(('con', value & (active | clock_high)))
        elif channel == 'SIM' and op == 'WRITE' and addr == sim_clc:
            transitions.append(('disable', value & 1))
        elif channel == 'PMIC' and addr == 6:
            transitions.append((op, value & 0x10))
    active_at = next((i for i in reversed(range(len(transitions)))
                      if transitions[i][0] == 'con' and transitions[i][1] & active == active), -1)
    if active_at < 0:
        failures.append('SIM never active before restart')
        return
    # Other PMIC clients can read the rail. Flash also reads before updating 06.
    tail = transitions[active_at + 1:]
    steps = [t for t in tail if t[0] != 'READ']
    # An idle card can stop its clock at either level. The module's clock comes back first.
    high = transitions[active_at][1] & clock_high
    idle_stop = [('con', 0x202c | high), ('disable', 1)]
    stopped = steps[:2] == idle_stop
    clock = 0 if stopped else 0x400
    expected = (idle_stop if stopped else []) + [
        ('disable', 0), ('con', 0x2c | clock | high), ('con', 0x0c | clock | high),
        ('con', 0x0c | clock), ('con', 0x0c), ('con', 8), ('WRITE', 0), ('con', 0), ('disable', 1)]
    if steps != expected or tail[-1:] != [('READ', 0)]:
        failures.append(f'incomplete SIM shutdown before reset: {tail[-12:]}')
    else:
        print('sequence: SIM UART, reset, clock, I/O and supply off, rail read back off')


def check_sequence(board, before, failures):
    check_sim(before, failures)
    known = len(failures)
    writes = [(t, addr, val) for t, ch, op, addr, val in before if op == 'WRITE']
    if not writes or writes[-1][1] != SCU_RST_CON:
        failures.append('no SCU_RST_CON write')
        return
    if board == 'el71':
        # Check the final light operations. Startup also runs the boost-off sequence.
        lights = [(op, a, v) for _, ch, op, a, v in before
                  if ch == 'PMIC' and a in (0x12, 0x13, 0x14)]
        off = [('WRITE', 0x14, 0x3A), ('WRITE', 0x12, 0), ('WRITE', 0x13, 0),
               ('READ', 0x14, 0x3A)]
        if lights[-4:] != off:
            failures.append(f'EL71 boost shutdown or readback missing: {lights[-4:]}')
        else:
            print('sequence: EL71 boost disabled, PWM1 and PWM2 zero, LED2 read back off')
    t_reset = writes[-1][0]
    wadog = [(t, v) for t, a, v in writes if a == PM_WADOG]
    edges = [t for (t, v), (_, p) in zip(wadog[1:], wadog) if (v ^ p) & GPIO_DATA]
    if not wadog or wadog[-1][1] & GPIO_DATA:
        failures.append('PM_WADOG not low at the reset')
    elif edges and t_reset - edges[-1] < WADOG_MIN:
        failures.append(f'PM_WADOG last edge {t_reset - edges[-1]:.3f} s before the reset '
                        f'(< {WADOG_MIN} s)')
    else:
        gap = t_reset - edges[-1] if edges else None
        print(f'sequence: PM_WADOG low, last edge {gap:.3f} s before the reset' if gap else
              'sequence: PM_WADOG low', flush=True)
    # The last steps run unserved (power_last_steps()): within the stock's longest gap.
    longest = max((b - a for a, b in zip(edges[-4:], edges[-3:])), default=0)
    if longest > 2.2:
        failures.append(f'PM_WADOG left alone for {longest:.3f} s before the reset')
    # The hand-over writes PM_WADOG only when the pin is high or its last edge is 450 ms old
    # (fact 28), so the writes since the last PM_WADOG write can include flash writes made before
    # the restart began (the S75's CS2 write protection, lifted per word). The restart's own steps
    # begin with fact 29's RF_CLK park.
    rf = [i for i, (t, a, v) in enumerate(writes) if a == RF_CLK]
    first = rf[-len(RF_CLK_SEQ)] if len(rf) >= len(RF_CLK_SEQ) else 0
    tail = [(a, v) for t, a, v in writes[first:]]
    if [v for a, v in tail if a == RF_CLK] != RF_CLK_SEQ:
        failures.append(f'RF_CLK writes {[hex(v) for a, v in tail if a == RF_CLK]}, not the '
                        f'stock\'s {[hex(v) for v in RF_CLK_SEQ]}')
    if any(a == PM_WADOG for a, v in tail):
        failures.append('PM_WADOG written after the RF_CLK park')
    for reg, want in ((EBU_BUSCON0, RESET_BUSCON), (EBU_BUSCON2, RESET_BUSCON),
                      (EBU_BUSAP0, RESET_BUSAP[board]), (EBU_BUSAP2, RESET_BUSAP[board])):
        got = [v for a, v in tail if a == reg]
        if got != [want]:
            failures.append(f'0x{reg:08X} written {[hex(v) for v in got]}, not [0x{want:08X}]')
    for reg in CGU_CON:
        if [v for a, v in tail if a == reg][-1:] != [0]:
            failures.append(f'CGU 0x{reg:08X} not set to 0 before the reset')
    if (SCU_BOOT_FLAG, 0) not in tail:
        failures.append('SCU_BOOT_FLAG not cleared before the reset')
    if len(failures) == known:
        print('sequence: RF_CLK parked, CS0/CS2 async, CGU_CON1-3 0, BOOT_FLAG 0, RST_CON 0',
              flush=True)


def check_service(after, wadog):
    """Count real edges after stock drives low then high. Ignore repeated level writes."""
    for _, ch, op, addr, val in after:
        if op == 'WRITE' and ch == 'PMIC' and addr == PMIC_POWER and val & POWEROFF:
            raise Failed(f'stock requested power-off after reset (POWER=0x{val:02x})')
        if op == 'WRITE' and ch == 'SCU' and addr == SCU_RST_CON:
            raise Failed('second SCU reset during startup')
    start, prev = wadog[1]
    last = start
    for t, val in wadog[2:]:
        if (val ^ prev) & GPIO_DATA:
            gap = t - last
            if not WADOG_MIN <= gap <= WADOG_MAX:
                raise Failed(f'PM_WADOG interval {gap:.4f} s after reset '
                             '(stock shutdown loop or missed service)')
            last, prev = t, val
    return last - start


def check_stock_started(phone, failures, timeout=60):
    """Require boot ROM, stock takeover and (EL71 and S68) continuing service."""
    deadline = emu.PhoneDeadline(phone.name, timeout)
    progress = None
    while not deadline.expired():
        _, after = split_at_reset(phone)
        boot_rom = any(ch == 'SCU' and op == 'WRITE' and a == SCU_BOOT_FLAG and v == 1
                       for _, ch, op, a, v in after)
        wadog = [(t, v) for t, ch, op, a, v in after if ch == 'GPIO' and op == 'WRITE'
                 and a == PM_WADOG]
        if boot_rom and [v for _, v in wadog[:2]] == STOCK_TAKE_OVER:
            if phone.board == 's75':
                emu.phone_sleep(phone.name, 10)
                _, after = split_at_reset(phone)
                count = sum(ch == 'GPIO' and op == 'WRITE' and addr == PM_WADOG
                            for _, ch, op, addr, _ in after)
                print(f'stock: boot ROM ran, PM_WADOG taken over at {wadog[0][0]:.3f} s, '
                      f'{count - 2} toggles after (trace time {after[-1][0]:.1f} s)', flush=True)
                return
            if progress is None:
                deadline = emu.PhoneDeadline(phone.name, timeout)
            progress = check_service(after, wadog)
            if progress >= SERVICE_SECONDS:
                print(f'stock: boot ROM ran, PM_WADOG serviced for {progress:.3f} s '
                      'after takeover', flush=True)
                return
        time.sleep(2)
    if progress is None:
        failures.append('no boot ROM pass and stock PM_WADOG take-over after the restart')
    else:
        failures.append(f'PM_WADOG serviced for only {progress:.3f} s after takeover')


def check_radio(phone, start, failures):
    """Layer 1 stopped before anything else took time (watchdog.md fact 36)."""
    log = phone.log()
    if not re.search(rb'telephony: l1 start 0\r?\n', log):
        print('radio: not on, not checked', flush=True)
        return
    m = re.search(rb'powerd: radio off (-?\d+) in (\d+) ms\r?\n(?=.*powerd: sync)', log[start:], re.S)
    if not m or int(m[1]):
        failures.append('the restart left the radio on')
    else:
        print(f'radio: off in {int(m[2])} ms before the restart', flush=True)


def check_stack(phone, failures):
    m = STACK.search(phone.log())
    if not m:
        failures.append('no "powerd: stack ... before the restart" line')
        return
    used, size = int(m.group(1)), int(m.group(2))
    print(f'powerd stack: {used} of {size} bytes before the restart', flush=True)
    if size - used < STACK_FREE_MIN:
        failures.append(f'powerd stack: only {size - used} bytes left before the restart')


def show_record(phone):
    """Page table bytes before restart preparation, not the record sent at reset."""
    out = subprocess.run(EMU + ['mon', phone.name, 'xp /7bx 0x80000'], cwd=ROOT,
                         capture_output=True, text=True).stdout
    b = [int(x, 16) for x in re.findall(r'0x([0-9a-f]{2})\b', out)][:7]
    if len(b) == 7:
        print(f'SRAM 0x80000 before restart request: {bytes(b).hex(" ")}', flush=True)


def restart_menu(phone):
    start = len(phone.log())
    phone.key('end', SHORT_MS)
    need(phone, SHEET, start, 'END on the idle screen did not open its menu', 20)
    phone.key('down', SHORT_MS)
    phone.key('center', SHORT_MS)
    need(phone, rb'powerd: restart request\r?\n', start, 'powerd was not asked to restart')
    return start


def restart_console(phone):
    start = len(phone.log())
    emu_ok('serial', phone.name, '--send', 'fw89 restart\\r')
    need(phone, rb'restart: sync\r?\n', start, '"fw89 restart" did not answer')
    return start


def ram(a, base, failures):
    name = f'{a.name}-ram'
    payload = ROOT / f'build/{a.board}-ram/fw89-{a.board}.bin'
    if not payload.exists():
        raise Failed(f'{payload.relative_to(ROOT)} does not exist (build it, or drop --no-build)')
    phone = Phone(name, a.board)
    card = ['--sdcard', a.sdcard] if a.sdcard else []
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', base, '--rw',
               '--serial', '--wait-serial', *card, '--trace-io', 'SCU,CGU,EBU,GPIO,PMIC,SIM', '--trace-time'])
    try:
        boot(name, payload, SPEED['fw89'], UI_UP, 240, failures)
        if failures:
            return
        need(phone, rb'sim: up, ATR ', 0, 'virtual SIM not active', 60)
        show_record(phone)
        if a.board == 's75':
            start = restart_console(phone)
        else:
            cfg = len(phone.log())
            if not phone.command('test-cfg trace=1', rb'test-cfg: OK\r?\n'):
                raise Failed('"fw89 test-cfg trace=1" did not answer')
            phone.release_end(0)
            need(phone, IDLE, cfg, 'no idle screen', 120)
            for level in (2, 1):
                if not phone.command(f'powerd set brightness {level}', rb'powerd: set 0\r?\n'):
                    raise Failed(f'"fw89 powerd set brightness {level}" did not answer 0')
            start = restart_menu(phone)
        need(phone, METHOD, start, 'the method line did not reach the console whole', 30)
        print('ram: restart line on the console', flush=True)
        check_stock_started(phone, failures)
        before, _ = split_at_reset(phone)
        check_sequence(a.board, before, failures)
        if a.board != 's75':
            check_radio(phone, start, failures)
            check_stack(phone, failures)
        if a.shots:
            emu_ok('shot', name, Path(a.shots) / f'{a.board}-ram-after-restart.png')
    finally:
        emu_ok('stop', name)
        crash = CRASH.search(phone.log())
        if crash:
            failures.append(f'{crash.group(0).decode()} on the console')


def flash(a, base, failures):
    name = f'{a.name}-flash'
    out = ROOT / 'build' / a.board
    image = out / f'flash-{name}.bin'
    run([sys.executable, str(ROOT / 'tools/fw89.py'), 'flash', '--board', a.board,
         '--base', str(Path(base).resolve()), '--out', image])
    phone = Phone(name, a.board)
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', image, '--serial',
               '--trace-io', 'SCU,CGU,EBU,GPIO,PMIC,SIM', '--trace-time'])
    try:
        need(phone, rb'fw89_main: ui ', 0, 'FW89 did not come up', 180)
        need(phone, rb'sim: up, ATR ', 0, 'virtual SIM not active', 60)
        start = restart_console(phone)
        at = need(phone, METHOD, start, 'the method line did not reach the console whole', 30).end()
        need(phone, rb'fw89_main: start ', at, 'FW89 did not start again', 180)
        print('flash: FW89 started again', flush=True)
        # The emulator's PMIC forgets the reason in the reset; the text tells that FW89 knows of the restart.
        turnoff = [need(phone, rb'logs: EXIT [^\r\n]*turn-off ([^\r\n]*?) \(-?\d+\), firmware', since,
                        'no EXIT line', 60).group(1).decode() for since in (0, at)]
        print(f'flash: turn-off: {turnoff[0]}; after the restart: {turnoff[1]}', flush=True)
        if [t.endswith('not recorded after a restart') for t in turnoff] != [False, True]:
            failures.append(f'turn-off reason before and after the restart: {turnoff}')
        before, _ = split_at_reset(phone)
        check_sequence(a.board, before, failures)
    finally:
        emu_ok('stop', name)
        crash = CRASH.search(phone.log())
        if crash:
            failures.append(f'{crash.group(0).decode()} on the console')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--sdcard', help='card directory or image for the cable RAM boot and reset')
    p.add_argument('--mode', choices=['ram', 'flash'], action='append')
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='instance name prefix (default: restart-<board>)')
    p.add_argument('--shots', help='screenshot folder (stock screens: keep them out of the repo)')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'SKIP {a.board}: restart (FW89_FULLFLASH_{a.board.upper()} unset)')
        sys.exit(77)
    a.name = a.name or f'restart-{a.board}'
    modes = a.mode or ['ram', 'flash']
    if not a.no_build:
        if 'ram' in modes:
            run([sys.executable, 'tools/fw89.py', 'build', '--board', a.board, '--ram'])
        if 'flash' in modes:
            run([sys.executable, 'tools/fw89.py', 'build', '--board', a.board])
    result = 0
    for mode in modes:
        failures = []
        try:
            (ram if mode == 'ram' else flash)(a, base, failures)
        except Failed as e:
            failures.append(str(e))
        for f in failures:
            print(f'FAIL {a.board} {mode}: {f}')
        print(f'{"PASS" if not failures else "FAIL"} {a.board}: restart {mode}', flush=True)
        result |= bool(failures)
    sys.exit(result)


if __name__ == '__main__':
    main()
