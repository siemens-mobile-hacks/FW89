#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""powerd's charging in the emulator against the stock EL71v45's writes (doc/powerd.md,
"Charging supervision"; doc/hw/charging.md facts 15-17, 37, 44, 48; D98), one board.

The expected writes are the documented stock ones, not a stock trace. The supply, the board
temperature and the PMIC's events are faked in powerd, not by the emulator's own charger ("fw89
powerd fake-charger / fake-temp / fake-events"); the fake supply reaches platform/power too, so its
CHARGE_CONTROL writes and PM_CHARGE_UC (GPIO 44) are the real ones, read from the emulator's PMIC
and GPIO traces.

Every phone (EL71, S75, S68; their stocks' charging is decoded, charging.md facts 28-66):
  1. A wall charger at 25 C on the board (fake-temp 2980): "state=active path=pulsed", then
     code 5: CHARGE_CONTROL bits 7 and 4 cleared, nothing set (two writes, the clear and the
     empty set), and GPIO 44 pulsing in ticks of 60/13 ms (D107): high for 21 ticks (96.9 ms),
     low for the duty's whole ticks (fact 55); each check's L and H from an AMC cycle with
     samples outside the pulses.
  2. 42 C on the board (fake-temp 3150, the board correction non-zero): "path=stepped", code 4:
     bits 0-1 and 4 cleared, then bit 7 and current 3 set (CHARGE_CONTROL & 0x93 = 0x83), GPIO 44
     high and staying high.
  3. Too hot (fake-temp 3300): "state=inhibited reason=temperature", GPIO 44 low, no write.
  4. The PMIC's overvoltage (fake-events 0x40): ignored as the stock does (D107): logged,
     "state=active" stays and GPIO 44 goes on pulsing.
  5. The charge's end (D208) at a calibrated 3950 mV: no pulses, "path=steady" with code 2
     twice and a check without current between, then code 4 (CHARGE_CONTROL & 0x93 = 0x81, 0x83),
     GPIO 44 high and staying high; at 4255 mV codes 3 and
     2, then full with GPIO 44 low; at 4150 mV "ended full", the status full and 100 %; at 3950 mV no
     new start after so short a charge ("starts again below"), at 3800 mV one, the status unchanged.
  5b. A USB supply (fake-charger usb): "reason=unsupported", GPIO 44 never high.
  6. The diagnostics: the dialler's *#2427# opens them (screenshot "charge-diag").
  7. Charge-only mode: the charging screen's centre key opens the diagnostics (screenshot
     "charge-diag-charging"), the right softkey goes back to the charging screen.
The EL71's stock clears, then sets (two writes); the S75's and S68's writes its shadow's value
once (charging.md fact 66). Both end with the same bits and the same GPIO 44 sequence.

  test/emu/charge_test.py --board el71|e71|s75|s68|c81 [--name PREFIX] [--no-build] [--shots DIR]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import data_image  # noqa: E402
from gauge_follow_test import BATTERY, mon  # noqa: E402
from powerd_test import (EMU, FW89IMG, NL, ROOT, TRACE, Phone, emu_ok, field, run,  # noqa: E402
                         status)
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

CHARGE = rb'powerd: charge state=([a-z]+) reason=([a-z-]+) path=([a-z-]+) code=(\d)[^\r\n]*' + NL
CHARGE_CONTROL = 0x10
UC = re.compile(r'^\[\s*([0-9.]+)\]\s+\[GPIO\]\s+WRITE\[\d\]\s+\S+\s+\S+\s+\(GPIO_PIN44_\w*\):'
                r'.*DATA\((HIGH|LOW)\)')
TICK_S = 60 / 13 / 1000  # the stock's OS tick (charging.md fact 55)
SLIP_TICKS = 0.002 / TICK_S


def trace(phone):
    emu.phone_sleep(phone.name, 1)  # the emulator writes its trace in blocks
    p = phone.dir / 'trace.log'
    return p.read_text(errors='replace').splitlines() if p.exists() else []


def push_trace(phone):
    """While no pulse is traced the emulator can hold a few lines back for minutes: the audit's reads
    of the PMIC push them into the file."""
    for _ in range(2):
        phone.command('power audit', rb'(?s)(?:power-audit: battery .*?){5}' + NL)


def marks(phone):
    """The trace's length now: later writes are after this point."""
    return len(trace(phone))


def control_writes(phone, since):
    out = []
    for line in trace(phone)[since:]:
        m = TRACE.match(line)
        if m and m.group(2) == 'PMIC' and m.group(3) == 'WRITE' and \
                int(m.group(4), 16) == CHARGE_CONTROL:
            out.append(int(m.group(5), 16))
    return out


def uc_levels(phone, since):
    return [m.group(2) for m in (UC.match(line) for line in trace(phone)[since:]) if m]


def uc_edges(phone, since):
    """GPIO 44's level changes from SINCE: (time in s, level)."""
    out = []
    for m in (UC.match(line) for line in trace(phone)[since:]):
        if m and (not out or out[-1][1] != m.group(2)):
            out.append((float(m.group(1)), m.group(2)))
    return out


def check_pulse_timing(phone, since, failures, what):
    """High phases of 21 ticks, low phases of whole ticks (the phone's trace times)."""
    e = uc_edges(phone, since)
    highs = [b[0] - a[0] for a, b in zip(e, e[1:]) if a[1] == 'HIGH']
    lows = [b[0] - a[0] for a, b in zip(e, e[1:]) if a[1] == 'LOW']
    if len(highs) < 3 or len(lows) < 3:
        failures.append(f'{what}: {len(highs)} pulses traced, expected several')
        return
    hi = sorted(highs)[len(highs) // 2]
    off = [d / TICK_S for d in lows]
    print(f'{what}: pulse {hi * 1000:.1f} ms ({hi / TICK_S:.2f} ticks), off '
          f'{sorted(off)[len(off) // 2]:.2f} ticks (median of {len(lows)})', flush=True)
    if abs(hi / TICK_S - 21) > 0.3:
        failures.append(f'{what}: pulse {hi * 1000:.1f} ms, expected 21 ticks (96.9 ms)')
    odd = [t for t in off[1:] if abs(t - round(t)) > 0.3 or round(t) < 1]
    # A battery sample in a transmit burst (the phone registers meanwhile) shortens one tick
    # (hal/src/pmic/pmic_charge_tick.c, SLIP_US).
    slips = [t for t in odd if t > 1 and abs(round(t + SLIP_TICKS) - t - SLIP_TICKS) < 0.06]
    if len(odd) > len(slips) or len(slips) > 3:
        failures.append(f'{what}: off periods {[round(t, 2) for t in off]} ticks, expected whole')


def charge_line(phone, start, failures, what, state, reason=None, path=None, code=None,
                timeout=30):
    """The first charge line from START that matches; returns the match or None."""
    deadline = emu.PhoneDeadline(phone.name, timeout)
    at = start
    while not deadline.expired():
        m = phone.wait(CHARGE, at, max(1.0, timeout - deadline.clock.elapsed()))
        if not m:
            break
        g = [x.decode() for x in m.groups()]
        if g[0] == state and (reason is None or g[1] == reason) and \
                (path is None or g[2] == path) and (code is None or g[3] == str(code)):
            print(f'{what}: {m.group(0).decode().strip()}', flush=True)
            return m
        at = m.end()
    failures.append(f'{what}: no "powerd: charge state={state}'
                    f'{" reason=" + reason if reason else ""}{" path=" + path if path else ""}'
                    f'{" code=" + str(code) if code is not None else ""}"')
    return None


def send(phone, text, failures):
    if phone.command(text, rb'powerd: [a-z-]+ -?\d+' + NL) is None:
        failures.append(f'no answer to "fw89 {text}"')


def press(phone, *keys):
    for k in keys:
        emu_ok('key', phone.name, f'{k}:100')
        time.sleep(0.3)


def check_charge(phone, failures):
    steps = 1 if phone.board in ('s75', 's68', 'c81') else 2
    if not phone.command('test-cfg trace=1', rb'test-cfg: (OK|FAIL)[^\r\n]*' + NL):
        failures.append('test-cfg: no answer')
    # 1. pulsed, code 5
    send(phone, 'powerd fake-temp 2980', failures)
    start, t0 = len(phone.log()), marks(phone)
    send(phone, 'powerd fake-charger charger', failures)
    charge_line(phone, start, failures, 'plug', 'active', path='pulsed')
    if charge_line(phone, start, failures, 'pulsed', 'active', path='pulsed', code=5):
        emu.phone_sleep(phone.name, 3)
        w = control_writes(phone, t0)
        print(f'pulsed: CHARGE_CONTROL writes {[hex(v) for v in w]}', flush=True)
        # The EL71: the clear and the empty set, two read-modify-writes; the S75, S68 and C81:
        # their shadow's value once (charging.md fact 66)
        if len(w) != steps or any(v & 0x90 for v in w):
            failures.append(f'pulsed: CHARGE_CONTROL {w}, expected {steps} write(s) '
                            'with bits 7 and 4 clear (code 5)')
        lv = uc_levels(phone, t0)
        if 'HIGH' not in lv or lv.count('LOW') < 2:
            failures.append(f'pulsed: GPIO 44 {lv[-6:]}, expected pulses')
        check_pulse_timing(phone, t0, failures, 'pulsed')
        check_steps(phone, start, failures, 'pulsed', 3)

    # 2. stepped, code 4
    start, t0 = len(phone.log()), marks(phone)
    send(phone, 'powerd fake-temp 3150', failures)
    if charge_line(phone, start, failures, 'stepped', 'active', path='stepped', code=4):
        push_trace(phone)
        w = control_writes(phone, t0)
        print(f'stepped: CHARGE_CONTROL writes {[hex(v) for v in w]}', flush=True)
        if len(w) != steps or (w[-1] & 0x93) != 0x83:
            failures.append(f'stepped: CHARGE_CONTROL {w}, expected {steps} write(s) ending '
                            'with & 0x93 = 0x83 (code 4)')
        t1 = marks(phone)
        emu.phone_sleep(phone.name, 3)
        lv = uc_levels(phone, t0)
        if not lv or lv[-1] != 'HIGH' or 'LOW' in uc_levels(phone, t1):
            failures.append(f'stepped: GPIO 44 {lv[-4:]}, expected high and steady')

    # 3. too hot
    push_trace(phone)
    start, t0 = len(phone.log()), marks(phone)
    send(phone, 'powerd fake-temp 3300', failures)
    if charge_line(phone, start, failures, 'hot', 'inhibited', reason='temperature'):
        push_trace(phone)
        lv = uc_levels(phone, t0)
        if not lv or lv[-1] != 'LOW' or control_writes(phone, t0):
            failures.append(f'hot: GPIO 44 {lv[-3:]}, writes {control_writes(phone, t0)}')
    send(phone, 'powerd fake-temp 2980', failures)
    charge_line(phone, len(phone.log()), failures, 'cool', 'active')

    # 4. the PMIC's battery overvoltage: ignored, as the stock does (D107)
    start, t0 = len(phone.log()), marks(phone)
    send(phone, 'powerd fake-events 0x40', failures)
    if not phone.wait(rb'powerd: charge pmic events 0x40, charging goes on' + NL, start, 10):
        failures.append('overvoltage: no "charge pmic events 0x40, charging goes on"')
    else:
        print('overvoltage: logged, charging goes on', flush=True)
    emu.phone_sleep(phone.name, 6)
    if re.search(rb'powerd: charge state=fault', phone.log()[start:]):
        failures.append('overvoltage: a fault after the PMIC event')
    lv = uc_levels(phone, t0)
    # At a duty of 100 the pulses follow each other without a low phase.
    full = re.findall(rb'powerd: charge state=active [^\r\n]*duty=(\d+)', phone.log())[-1:] == [b'100']
    if 'HIGH' not in lv or ('LOW' not in lv and not full):
        failures.append(f'overvoltage: GPIO 44 {lv[-3:]}, expected pulses on')
    line = status(phone, failures, 'overvoltage status')
    if field(line, 'charge') != 'active':
        failures.append(f'overvoltage status: {line}')

    check_end(phone, failures, steps)

    # 5b. USB: refused
    send(phone, 'powerd fake-charger none', failures)
    start, t0 = len(phone.log()), marks(phone)
    send(phone, 'powerd fake-charger usb', failures)
    charge_line(phone, start, failures, 'usb', 'inhibited', reason='unsupported')
    emu.phone_sleep(phone.name, 6)
    if 'HIGH' in uc_levels(phone, t0):
        failures.append('usb: GPIO 44 driven high')

    # 6. the diagnostics from the dialler, with a charger in
    send(phone, 'powerd fake-charger charger', failures)
    charge_line(phone, len(phone.log()), failures, 'diag plug', 'active')
    start = len(phone.log())
    press(phone, 'kp_multiply', 'kp_divide', '2', '4', '2', '7', 'kp_divide')
    if not phone.wait(rb'ui: charge diag state=2 path=\d code=\d' + NL, start, 20):
        failures.append('diag: no "ui: charge diag state=2" after *#2427#')
    else:
        emu.phone_sleep(phone.name, 1)
        phone.shot('charge-diag')
    start = len(phone.log())
    press(phone, 'f2')
    if not phone.wait(rb'ui: sysmodal 7 closed' + NL, start, 10):
        failures.append('diag: the right softkey did not close it')
    send(phone, 'powerd fake-charger off', failures)


def battery(phone, mv, failures):
    err = mon(phone.name, f'qom-set {BATTERY} voltage {mv}')
    if err:
        failures.append(f'end: battery {mv}: {err}')


def said(phone, pattern, start, timeout, failures, what):
    m = phone.wait(pattern, start, timeout)
    if m:
        print(f'{what}: {m.group(0).decode().strip()}', flush=True)
    else:
        failures.append(f'{what}: no {pattern.decode()!r}')
    return m


def check_end(phone, failures, steps):
    """5: the steady path, the verdict at rest and the next start."""
    send(phone, 'powerd fake-charger none', failures)
    # Base the voltage steps on the phone's calibration. On an S68, 3800 mV can read as 3716.
    first = re.search(rb'powerd: first reading 1 mv=(\d+)', phone.log())
    if not first:
        failures.append('end: no initial battery reading')
        return
    correction = emu.BATTERY_MV - int(first.group(1))
    battery(phone, 3950 + correction, failures)
    emu.phone_sleep(phone.name, 3)
    push_trace(phone)
    start, t0 = len(phone.log()), marks(phone)
    send(phone, 'powerd fake-charger charger', failures)
    for code in (2, 4):
        charge_line(phone, start, failures, 'end', 'active', path='steady', code=code)
    said(phone, rb'powerd: charge steady current limited rest=\d+ code2=\d+ code4=\d+' + NL, start, 30,
         failures, 'end')
    push_trace(phone)
    w = [v & 0x93 for v in control_writes(phone, t0)]
    if len(w) != 2 * steps or w[steps - 1::steps] != [0x81, 0x83]:
        failures.append(f'end: CHARGE_CONTROL & 0x93 {[hex(v) for v in w]}, expected codes 2 and 4')
    if [lv for _, lv in uc_edges(phone, t0)][-1:] != ['HIGH'] or \
            [lv for _, lv in uc_edges(phone, t0)].count('HIGH') != 2:
        failures.append(f'end: GPIO 44 {uc_edges(phone, t0)}, expected high twice, no pulses')

    start = len(phone.log())
    battery(phone, 4255 + correction, failures)
    for code in (3, 2):
        charge_line(phone, start, failures, 'end', 'active', path='steady', code=code)
    charge_line(phone, start, failures, 'end', 'full')
    battery(phone, 4150 + correction, failures)  # within the 10 s before a reading counts as rested
    push_trace(phone)
    if uc_levels(phone, t0)[-1:] != ['LOW']:
        failures.append('end: GPIO 44 high after full')
    m = said(phone, rb'powerd: charge ended full rest=(\d+)' + NL, start, 90, failures, 'end')
    # 105 mV lower, by the phone's own calibration
    loaded = re.findall(rb'powerd: charge state=full .* low=(\d+)', phone.log()[start:])
    if m and loaded and int(loaded[0]) - int(m.group(1)) < 80:
        failures.append(f'end: verdict at {m.group(1).decode()} mV, before the battery rested')
    if m:
        line = status(phone, failures, 'end status')
        if (field(line, 'charge'), field(line, 'percent')) != ('full', '100'):
            failures.append(f'end status: {line}')
    # A short charge's end: not again at once, however late the voltage falls (up to 30 minutes).
    start = len(phone.log())
    battery(phone, 3950 + correction, failures)
    if said(phone, rb'powerd: charge starts again below \d+' + NL, start, 90, failures, 'short'):
        at = len(phone.log())
        emu.phone_sleep(phone.name, 12)
        if re.search(rb'powerd: charge state=(wait|active)', phone.log()[at:]):
            failures.append('short: a new start at once')
    start = len(phone.log())
    battery(phone, 3800 + correction, failures)
    charge_line(phone, start, failures, 'restart', 'active', path='pulsed', timeout=90)
    line = status(phone, failures, 'restart status')
    if (field(line, 'charge'), field(line, 'percent')) != ('full', '100'):
        failures.append(f'restart status: {line}')


STEP = rb'powerd: charge step q=(\d+) target=(-?\d+) e=(-?\d+) duty=(-?\d+)>(-?\d+) ' \
       rb'samples=(\d+) in-pulse=(\d+) bursts=\d+ rest=(-?\d+) low-rest=(-?\d+)'


def check_steps(phone, start, failures, what, checks=5):
    """Checks of the pulsed path: a cycle with samples at every check, some outside the pulses, and
    no FULL with the emulator's battery far below the target (the hardware report of 2026-12-14)."""
    at, judged = start, 0
    while judged < checks:
        m = phone.wait(STEP, at, 15)
        if not m:
            failures.append(f'{what}: no "powerd: charge step" line')
            return
        at = m.end()
        samples, in_pulse = int(m.group(6)), int(m.group(7))
        if samples == 0:
            continue  # a change between checks (the plug), not a check
        judged += 1
        print(f'{what} step: {m.group(0).decode()}', flush=True)
        # D107: the cycle's samples end their ticks; below duty 96 some fall in off ticks and
        # one of those gives L; from 96 on the current stays on (charging.md fact 55)
        continuous = int(m.group(4)) >= 96
        if not continuous and in_pulse >= samples:
            failures.append(f'{what}: no sample outside the pulses: {m.group(0).decode()}')
    if re.search(rb'powerd: charge state=full', phone.log()[start:at]):
        failures.append(f'{what}: FULL with the battery far below the target')


def check_charge_mode(phone, failures):
    if not phone.wait(rb'powerd: start mode=charge', 0, 30):
        failures.append('charge-only: no "powerd: start mode=charge"')
        return
    send(phone, 'powerd fake-temp 2980', failures)
    m = charge_line(phone, 0, failures, 'charge-only', 'active')
    if m:
        check_steps(phone, m.end(), failures, 'charge-only')
    start = len(phone.log())
    press(phone, 'kp_enter')
    if not phone.wait(rb'ui: charge diag state=2 [^\r\n]*' + NL, start, 5):
        press(phone, 'kp_enter')  # the first key only lit the screen
    if not phone.wait(rb'ui: charge diag state=2 [^\r\n]*' + NL, start, 20):
        failures.append('charge-only: no diagnostics after the centre key')
        return
    emu.phone_sleep(phone.name, 1)
    phone.shot('charge-diag-charging')
    start = len(phone.log())
    press(phone, 'f2')
    if not phone.wait(rb'ui: sysmodal 6 over 7' + NL, start, 10):
        failures.append('charge-only: the right softkey did not go back to the charging screen')


def check_shutdown_charging(phone, failures):
    if not phone.wait(rb'ui: shown home keys ', 0, 30):
        failures.append('offline: home screen did not appear')
        return
    start = len(phone.log())
    phone.key('end', 120)
    if not phone.wait(rb'ui: shown home\+sheet', start, 20):
        failures.append('offline: power menu did not open')
        return
    phone.key('center', 120)
    if not phone.wait(rb'powerd: shutdown request', start, 20):
        failures.append('offline: switch-off request missing')
    if not phone.wait(rb'powerd: start mode=charge reason=charger', start, 120):
        failures.append('offline: no charge-only restart')
    elif not phone.wait(rb'ui: shown \S*\+charging', start, 30):
        failures.append('offline: no charging screen after switch-off')
    else:
        phone.shot('offline-after-shutdown')


def boot(phone, flash, failures):
    # powerd_test's battery: at the emulator's own 3700 mV some S75 calibrations read under 3.7 V,
    # where the regulator charges at full duty and never pulses.
    run(EMU + ['start', phone.name, '--device', f'siemens-{phone.board}', '--flash', flash,
               '--serial', '--trace-io', 'PMIC,GPIO', '--trace-time'])
    if phone.wait(rb'fw89_main: ui -?\d+' + NL, 0, 120):
        return True
    failures.append(f'{phone.name}: FW89 did not start')
    return False


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='instance name (default: charge-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--shots', default=str(ROOT / 'tmp/charge-shots'), help='screenshot folder')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'charge_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / a.board
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board])
    name = a.name or f'charge-test-{a.board}'
    work = out / name
    work.mkdir(exist_ok=True)
    flash = work / 'flash.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base',
         Path(base).resolve(), '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.args(a.board, out / 'gen/flashmap.json'))
    runs = [('normal', flash, check_charge)]
    if a.board == 'el71':
        data = work / 'data'
        shutil.rmtree(data, ignore_errors=True)
        data.mkdir()
        (data / 'fw89var').mkdir()
        (data / 'fw89var' / 'powerd-test.cfg').write_text('start=charger\n')
        (data / 'fw89var' / 'fw89-test.cfg').write_text('trace=1\n')
        charge = work / 'flash-charge.bin'
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'flash', '--board', a.board,
             '--base', Path(base).resolve(), '--data-dir', data, '--out', charge])
        runs.append(('charge', charge, check_charge_mode))
        # Keep the simulated charger attached across reset without forcing a boot mode.
        (data / 'fw89var' / 'powerd-test.cfg').write_text('charger=charger\nmv=3900\n')
        offline = work / 'flash-offline.bin'
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'flash', '--board', a.board,
             '--base', Path(base).resolve(), '--data-dir', data, '--out', offline])
        runs.append(('offline', offline, check_shutdown_charging))

    failures = []
    shots = Path(a.shots).resolve()
    for suffix, image, steps in runs:
        phone = Phone(f'{name}-{suffix}', a.board, shots)
        try:
            if boot(phone, image, failures):
                phone.release_end(0)
                steps(phone, failures)
        except subprocess.CalledProcessError as e:
            failures.append(f'emulator: {e}')
        finally:
            emu_ok('stop', phone.name)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: charge-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
