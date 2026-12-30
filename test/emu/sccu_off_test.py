#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""SCCU sleep without layer 1, and return of the TPU to layer 1."""
import argparse
import os
import re
import sys
import time

from sccu_sleep_test import (Console, EMU, FW89, ROOT, SCCU_SCCTRL, SCCU_TDMINI, SCCU_TDMOUT,
                             WDOG_MAX_S, WDOG_MIN_S, emu, emu_ok, run, trace_lines, trace_now, wadog_gaps)


def sleeping(name):
    # SCCU_CLKSTA.CPUCLK drops during oscillator-off sleep. The trace can be
    # buffered, so sample the register directly just before sending the event.
    for _ in range(250):
        line = emu.monitor(name, 'xp /1wx 0xf4600040')
        value = re.search(r':\s*0x([0-9a-f]+)', line)
        if value and not int(value[1], 16) & 1:
            return True
        time.sleep(0.02)
    return False


def check(a):
    name = a.name or f'sccu-off-{a.board}'
    base = os.environ[f'FW89_FULLFLASH_{a.board.upper()}']
    flash = ROOT / 'build' / a.board / f'{name}.bin'
    if not a.no_build:
        run(FW89 + ['build', '--board', a.board])
    run(FW89 + ['flash', '--board', a.board, '--base', base, '--no-samples', '--out', flash])
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
               '--accessory', 'none', '--trace-io', 'SCCU,TPU,GPIO', '--trace-time'])
    c = Console(name)
    trace = c.log.parent / 'trace.log'
    try:
        if not emu_ok('wait', name, '--serial', 'fw89_main: ui 0', '--timeout', 120):
            return 'boot'
        if not c.send('fw89 radio off', 'radio: off 0'):
            return 'radio off'
        if not c.send('fw89 powerd set backlight 5', 'powerd: set'):
            return 'backlight'
        if not emu_ok('wait', name, '--serial', 'powerd: screen off', '--timeout', 120):
            return 'screen off'
        # To its last line: the rest of it would pass for the next command's answer.
        text = c.send('fw89 sleep', r'sleep: l1 [^\r\n]*\r?\n') or ''
        if not re.search(r'client=0 ref=valid .*timer=1 rtc_syncs=[1-9]', text):
            return 'fallback timer or RTC synchronization missing'
        before = c.sleep()
        t0 = c.time()
        mark = trace.stat().st_size
        # STM freezes with the oscillator. Use the emulator's virtual timestamps.
        since = trace_now(trace)
        for _ in range(240):
            if trace_now(trace) >= since + 12:
                break
            time.sleep(0.25)
        else:
            return 'trace clock stopped'
        records, _ = trace_lines(trace, mark)
        gaps = wadog_gaps(records)
        after = c.sleep()
        t1 = c.time()
        if not before or not after or after['sleeps'] <= before['sleeps'] or after['drx']:
            return 'no full sleep with GSM off'
        if not t0 or not t1 or t1[0] <= t0[0] or abs(t1[0] - t1[1]) > 1:
            return 'wall time diverged from RTC'
        if not gaps or min(gaps) < WDOG_MIN_S or max(gaps) > WDOG_MAX_S:
            return f'watchdog gaps {gaps}'
        asked = [v + 1 for _, _, rw, addr, v in records if rw == 'WRITE' and addr == SCCU_TDMINI]
        if not asked or min(asked) < 8 or max(asked) > 476:
            return f'frame budgets {asked}'
        for addr, rw, mask in [(SCCU_SCCTRL, 'WRITE', 1), (SCCU_SCCTRL, 'WRITE', 2),
                               (SCCU_TDMOUT, 'READ', None), ('F64000F8', 'READ', 0x2000)]:
            if not any(r == rw and reg == addr and (mask is None or v & mask)
                       for _, _, r, reg, v in records):
                return f'missing {rw} {addr} mask={mask}'
        print(f'off: sleeps={len(asked)} longest={max(asked)} watchdog={max(gaps):.3f}s')
        for event, pattern in [('key', b'powerd: screen on'), ('charger', b'powerd: charge state=')]:
            if not sleeping(name):
                return f'no sleep before {event}'
            mark = trace.stat().st_size
            start = c.log.stat().st_size
            if event == 'key':
                emu.key(name, 'up')
            else:
                emu.monitor(name, 'qom-set /machine/peripheral/PMIC charger true')
            if not emu_ok('wait', name, '--serial', pattern.decode(), '--timeout', 30) or \
                    pattern not in c.log.read_bytes()[start:]:
                return f'{event} wake'
            # The serial line can reach the host before QEMU flushes the matching trace.
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                events, mark = trace_lines(trace, mark)
                if any(r == 'WRITE' and addr == 'F460001C' and val & 8
                       for _, _, r, addr, val in events):
                    break
                time.sleep(0.05)
            else:
                return f'{event} did not interrupt sleep'
            print(f'off: {event} wake, SLPSTP=1')
            if event == 'key':
                for _ in range(120):
                    if b'powerd: screen off' in c.log.read_bytes()[start:]:
                        break
                    time.sleep(0.25)
                if b'powerd: screen off' not in c.log.read_bytes()[start:]:
                    return 'screen stayed on before charger'

        emu_ok('mon', name, 'qom-set /machine/peripheral/PMIC charger false')
        if not c.send('fw89 radio on', 'radio: on 0'):
            return 'radio on'
        for _ in range(60):
            state = c.sleep()
            if state and state['drx']:
                if not c.send('fw89 sleep', r'client=1 .*timer=0'):
                    return 'TPU ownership'
                return None
            emu.phone_sleep(name, 1)
        return 'no DRX after radio on'
    finally:
        emu_ok('stop', name)
        flash.unlink(missing_ok=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', required=True)
    parser.add_argument('--name')
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    failure = check(args)
    print(f'FAIL {args.board}: {failure}' if failure else f'PASS {args.board}: GSM-off sleep')
    sys.exit(bool(failure))
