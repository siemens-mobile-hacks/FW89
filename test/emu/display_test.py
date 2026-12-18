#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of the display (doc/tasks/T3.2-display.md) in the emulator.

For one board: builds FW89's debug image (tools/fw89.py build --debug), makes a flash from the
user's fullflash, boots it with the serial console and a PMIC and GPIO trace, sends
"fw89 display-test" and checks
  - the screen after the windowed drawing and again after the timed full-screen updates, each
    equal to test/emu/<board>/goldens/display-test.png (exactly);
  - the SIM PIN dialog (doc/ui/README.md, "SIM PIN"), shown with "fw89 ui-alert pin", equal to
    test/emu/<board>/goldens/pin-dialog.png (exactly);
  - the call screens (doc/ui/README.md, "Calls"): the dialler after the keys 8 9 1 6 on the idle
    screen, and the active, incoming and ended call screens set with "fw89 ui-status call=",
    equal to test/emu/<board>/goldens/call-{dial,active,incoming,ended}.png (exactly);
  - the panel line: id "ok" and detected "jbt6k71" on the EL71, whose strap the emulator reads
    as 0x00 (doc/emu-gaps/2026-12-14-el71-panel-strap.md), logged at start and shown by
    "fw89 display-info"; on the S75 the id isn't read (as in stock) and the panel
    strap says "unknown" in the emulator, which reads it as all low
    (doc/emu-gaps/2026-12-06-s75-panel-strap.md), so FW89 takes the SSD1286 as the stock does;
  - the full-screen update time, printed as "full-screen update: ...";
  - EL71: the backlight in the PMIC trace: LIGHT_CONTROL 0x3E (boost on), then LIGHT_PWM1 0 and
    LIGHT_CONTROL 0x3A (off), then 0x3E again; LED_FL_OFF (GPIO 43) driven low. The emulator
    doesn't model the light itself (doc/emu-gaps/2026-12-06-pmic-d1094xx.md);
  - S75 (D46): the emulator has no W2182, so it can't hold the flash LED off: the W2182 is
    powered up (MM_EN, GPIO 112, then DIF_RESET, 89, high) and down again (MM_EN low, DIF_BYPASS
    87 high, doc/hw/w2182.md facts 5, 9, 10), "backlight refused" twice, no LIGHT_CONTROL write
    with the boost at all, LED_FL_OFF driven low; the DIF draws as the stock does when its id
    read fails (on hardware the panel then stays dark);
  - EL71: the stock's VD loopback logged at start and in "fw89 display-info" as 00 (no frame
    sync; the emulator reads GPIO 108 low); "fw89 display-standby-test" runs its four steps;
  - EL71: the sleep and the wake-up in the LCD0 trace are the stock JBT6K71 sequences
    (doc/hw/display.md facts 70-72); the screen drawn again after the wake-up is the golden;
  - "display-test: done" and no "FAIL" line.
The instance is always stopped. Screenshots: build/run/<name>/display-test-{windows,full}.png.

  test/emu/display_test.py --board el71|s75|s68 [--name N] [--no-build] [--update-goldens]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from uidemo import close_low_battery, wait_registered  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')

PMIC_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[PMIC\] WRITE\[1\] ([0-9A-F]{2}): ([0-9A-F]{2})')
GPIO_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[GPIO\] WRITE\[4\] [0-9A-F]+: ([0-9A-F]{8}) '
                        r'\(GPIO_PIN(\d+)_')
GPIO_MANUAL, GPIO_HIGH, GPIO_OUT = 0x100, 0x200, 0x400
LIGHT_PWM1, LIGHT_CONTROL = '12', '14'
CONTROL_BOOST, CONTROL_IDLE = '3E', '3A'


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


def check_backlight(trace, failures):
    writes = [(m.group(2), m.group(3)) for m in map(PMIC_WRITE.match, trace) if m]
    seq = []
    for i, (reg, val) in enumerate(writes):
        if reg == LIGHT_CONTROL and val == CONTROL_BOOST:
            if not seq or seq[-1] != 'on':  # the UI's own "on" at start comes first
                seq.append('on')
        elif reg == LIGHT_CONTROL and val == CONTROL_IDLE and (LIGHT_PWM1, '00') in writes[:i]:
            if seq and seq[-1] == 'on':
                seq.append('off')
    print(f'backlight: {" ".join(seq) or "no PMIC light writes"}', flush=True)
    if seq[:3] != ['on', 'off', 'on']:
        failures.append('PMIC trace: no backlight on, off, on sequence')
    check_led_fl_off(trace, failures)


def check_led_fl_off(trace, failures):
    led_fl_off = [int(m.group(2), 16) for m in map(GPIO_WRITE.match, trace)
                  if m and m.group(3) == '43']
    if not any(v & (GPIO_MANUAL | GPIO_OUT | GPIO_HIGH) == GPIO_MANUAL | GPIO_OUT
               for v in led_fl_off):
        failures.append('GPIO trace: LED_FL_OFF (43) never driven low')


def check_no_boost(trace, failures):
    writes = [(m.group(1), m.group(2), m.group(3)) for m in map(PMIC_WRITE.match, trace) if m]
    boost = [t for t, reg, val in writes if reg == LIGHT_CONTROL and int(val, 16) & 0x04]
    print(f'backlight: {len(boost)} boost writes', flush=True)
    if boost:
        failures.append(f'S75: LIGHT_CONTROL enabled the boost at {boost[0]} s without the W2182')
    check_led_fl_off(trace, failures)


def check_w2182(trace, serial, failures):
    """S75 without a W2182 (the emulator): powered up, not held off, powered down, no boost."""
    steps = []
    for m in map(GPIO_WRITE.match, trace):
        if not m or m.group(3) not in ('112', '89', '87'):
            continue
        v = int(m.group(2), 16)
        if v & (GPIO_MANUAL | GPIO_OUT) != GPIO_MANUAL | GPIO_OUT:
            continue
        step = f'{m.group(3)} {"high" if v & GPIO_HIGH else "low"}'
        if not steps or steps[-1] != step:
            steps.append(step)
    want = ['112 high', '89 high', '87 high', '89 low', '89 high', '112 low', '89 low']
    print(f'W2182 steps: {", ".join(steps) or "none"}', flush=True)
    rest = iter(steps)
    if not all(step in rest for step in want):  # want in this order, other steps between
        failures.append('GPIO trace: no W2182 power-up (MM_EN, DIF_RESET high) and power-down '
                        f'(DIF_BYPASS high, reset pulse, MM_EN low) ({steps})')
    if not re.search(r'w2182: flash LED not held off \([^\r\n]*\): powered down, no backlight',
                     serial):
        failures.append('no "w2182: flash LED not held off ...: powered down" line')
    refused = len(re.findall(r'display-test: backlight refused', serial))
    print(f'backlight: refused {refused} times (no W2182 to hold the flash LED off)', flush=True)
    if refused != 2:
        failures.append(f'"display-test: backlight refused" {refused} times, expected 2')


def check_el71_strap(serial, failures):
    """The strap at start and in "fw89 display-info" (doc/hw/display.md facts 68-69). The
    emulator reads CS1 low in every step (doc/emu-gaps/2026-12-14-el71-panel-strap.md): no pin
    follows, so the stock table gives type 2 (JBT6K71), sub-variant 1."""
    m = re.search(r'display: panel strap (0x[0-9a-f]{2}) \(cd (\d\d) d0 (\d\d) d1 (\d\d)\): '
                  r'type (\d) (\S+), sub (\d)', serial)
    if not m:
        failures.append('no "display: panel strap ..." line')
        return
    print(f'panel: strap {m.group(1)} (cd {m.group(2)} d0 {m.group(3)} d1 {m.group(4)}): '
          f'type {m.group(5)} {m.group(6)}, sub {m.group(7)}', flush=True)
    if m.group(1) != '0x00' or m.group(6) != 'jbt6k71' or m.group(7) != '1':
        failures.append(f'panel strap {m.group(1)}: {m.group(6)} sub {m.group(7)}, expected the '
                        "emulator's 0x00: jbt6k71 sub 1")
    m = re.search(r'display: panel (\S+) (\d+x\d+) id \S+ \S+ strap (\S+) detected (\S+) '
                  r'recoveries (\d+)', serial)
    if not m:
        failures.append('no "display: panel ..." line from "fw89 display-info"')
    elif (m.group(1), m.group(3), m.group(4), m.group(5)) != ('jbt6k71', '0x00', 'jbt6k71', '0'):
        failures.append(f'display-info: {m.group(0)}')
    # The stock's VSYNC loopback (fact 73): the emulator reads GPIO 108 low both times.
    m = re.search(r'display: VD loopback \(VD 100 -> GPIO 108\) high (\d) low (\d): ([^\r\n]*)',
                  serial)
    v = re.search(r'display: panel [^\r\n]* recoveries \d+ vsync (\d\d \w+|none)', serial)
    if not m or not v:
        failures.append('no VD loopback line at start or no "vsync" in display-info')
    else:
        print(f'panel: VD loopback high {m.group(1)} low {m.group(2)}: {m.group(3)}; '
              f'display-info vsync {v.group(1)}', flush=True)
        if (m.group(1), m.group(2), v.group(1)) != ('0', '0', '00 absent'):
            failures.append(f'VD loopback {m.group(1)}{m.group(2)}, display-info {v.group(1)}: '
                            "expected the emulator's 00 absent")
    steps = re.findall(r'display-standby-test: (deep standby now|awake, nothing redrawn|'
                       r'redrawing|done|FAIL[^\r\n]*)', serial)
    print(f'panel: display-standby-test {", ".join(steps) or "no output"}', flush=True)
    if steps != ['deep standby now', 'awake, nothing redrawn', 'redrawing', 'done']:
        failures.append(f'display-standby-test: {steps}')


LCD_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[LCD0\] WRITE\[2\] ([0-9A-F]{4}): ([0-9A-F]{4})')
# doc/hw/display.md facts 70-72: the off ramp, deep standby, then the wake-up's re-init.
JBT_SLEEP = [('001E', '000A', 0), ('0100', 'F7EE', 0), ('0100', 'F012', 50), ('0100', 'E011', 50),
             ('0100', 'C011', 50), ('0100', '4010', 50), ('0100', '0010', 25), ('06FF', '0000', 0),
             ('0000', '0000', 0), ('0102', '00F6', 0), ('05FF', '0000', 10), ('001D', '0005', 0),
             ('0000', '0001', 1), ('0305', '0070', 0), ('0100', 'F7FE', 0)]


def check_jbt_sleep(trace, failures):
    """EL71: display-test's sleep in and out are the stock JBT6K71 sequences, in order, with
    at least the stock waits (by trace time) before the steps that have one."""
    writes = [(float(m.group(1)), m.group(2), m.group(3)) for m in map(LCD_WRITE.match, trace)
              if m]
    start = next((i for i, (_, reg, val) in enumerate(writes) if (reg, val) == ('001E', '000A')),
                 None)
    if start is None:
        failures.append('LCD0 trace: no sleep (001E = 000A)')
        return
    i, prev, found = start, None, []
    for reg, val, ms in JBT_SLEEP:
        while i < len(writes) and writes[i][1:] != (reg, val):
            i += 1
        if i == len(writes):
            failures.append(f'LCD0 trace: sleep/wake-up step {reg} = {val} missing after '
                            f'{" ".join(found)}')
            return
        t = writes[i][0]
        if prev is not None and t - prev < ms / 1000 * 0.95:
            failures.append(f'LCD0 trace: {reg} = {val} {(t - prev) * 1000:.1f} ms after the '
                            f'step before, stock waits {ms} ms')
        found.append(f'{reg}={val}')
        prev = t
        i += 1
    print(f'panel: sleep and wake-up as stock ({len(found)} steps, '
          f'{(prev - writes[start][0]) * 1000:.0f} ms)', flush=True)


def shot(name, out, golden, update, failures):
    # The UI's screens show the status bar: taken once the phone has registered (the
    # display-test patterns are drawn with the UI paused).
    if not out.name.startswith('display-test') and (err := wait_registered(name)):
        failures.append(f'{out.name}: {err}')
        return
    if update:
        if not emu_ok('shot', name, out):
            failures.append(f'screenshot {out.name} failed')
            return
        golden.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(out, golden)
        print(f'updated {golden.relative_to(ROOT)}', flush=True)
        return
    diff = out.with_name(out.stem + '-diff.png')
    if not emu_ok('shot', name, out, '--compare', golden, '--diff', diff):
        failures.append(f'{out.name} differs from {golden.relative_to(ROOT)} (diff: {diff})')


def check(a, base):
    failures = []
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    flashmap = out / 'gen/flashmap.json'
    flash = out / 'flash-test-display.bin'
    run([FW89IMG, 'build-flash', '--flashmap', flashmap, '--base', base,
         '--image', out / f'fw89-{a.board}.img', '--out', flash])
    name = a.name or f'display-test-{a.board}'
    rundir = ROOT / 'build/run' / name
    golden = ROOT / 'test/emu' / a.board / 'goldens/display-test.png'
    pin = ROOT / 'test/emu' / a.board / 'goldens/pin-dialog.png'

    def call(state):
        return ROOT / 'test/emu' / a.board / 'goldens' / f'call-{state}.png'
    trace_io = 'PMIC,GPIO,LCD0' if a.board == 'el71' else 'PMIC,GPIO'
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
               '--trace-io', trace_io, '--trace-time'])
    try:
        if not emu_ok('wait', name, '--serial', r'fw89_main: bus OK', '--timeout', 90):
            return failures + ['no "fw89_main: bus OK"']
        if not emu_ok('serial', name, '--send', r'fw89 display-test\r', '--expect',
                      r'display-test: (patterns drawn|FAIL[^\r\n]*)\r?\n', '--timeout', 60):
            return failures + ['no "display-test: patterns drawn"']
        shot(name, rundir / 'display-test-windows.png', golden, a.update_goldens, failures)
        if not emu_ok('serial', name, '--send', r'\r', '--expect',
                      r'display-test: (done|FAIL[^\r\n]*)\r?\n', '--timeout', 60):
            failures.append('no "display-test: done"')
        shot(name, rundir / 'display-test-full.png', golden, a.update_goldens, failures)
        if not emu_ok('serial', name, '--send', r'fw89 display-info\r', '--expect',
                      r'display: panel [^\r\n]*\r?\n', '--timeout', 20):
            failures.append('no answer to "fw89 display-info"')
        if a.board == 'el71' and not emu_ok(
                'serial', name, '--send', r'fw89 display-standby-test\r', '--expect',
                r'display-standby-test: (done|FAIL[^\r\n]*)\r?\n', '--timeout', 60):
            failures.append('no "display-standby-test: done"')
        # The SIM PIN dialog (doc/ui/README.md, "SIM PIN") over the idle screen: a fixed clock and
        # date for the golden (the S75's date line shows at the dialog's edge), the UI draws again
        # after "ui-resume", then the modal comes up by hand.
        # On the S75 and S68 the emulated battery reads low: its dialog is closed, and the battery
        # shows a normal level from then on (uidemo.close_low_battery).
        resumed = all([
            emu_ok('serial', name, '--send', r'fw89 test-cfg clock=10:08 date=2026-12-07\r',
                   '--expect', r'test-cfg: OK\r?\n', '--timeout', 20),
            emu_ok('serial', name, '--send', r'fw89 ui-resume\r', '--expect',
                   r'ui-resume: OK\r?\n', '--timeout', 20),
            emu_ok('wait', name, '--seconds', 3)])
        if resumed and not close_low_battery(name, a.board):
            failures.append('"Battery low" stayed up')
        if resumed and all([
                emu_ok('serial', name, '--send', r'fw89 ui-alert pin\r', '--expect',
                       r'ui-alert: OK\r?\n', '--timeout', 20),
                emu_ok('wait', name, '--seconds', 2)]):
            shot(name, rundir / 'pin-dialog.png', pin, a.update_goldens, failures)
            emu_ok('serial', name, '--send', r'fw89 ui-alert none\r', '--expect',
                   r'ui-alert: OK\r?\n', '--timeout', 20)
        else:
            failures.append('no "ui-alert: OK" for the PIN dialog')
        # The call screens (doc/ui/README.md, "Calls"): the dialler with a number typed on the
        # idle screen, then what services/telephony publishes, set by hand with a frozen time.
        if all([
                emu_ok('serial', name, '--send', r'fw89 ui-status locked=0\r', '--expect',
                       r'ui-status: OK\r?\n', '--timeout', 20),
                emu_ok('key', name, '8', '9', '1', '6'),
                emu_ok('wait', name, '--seconds', 2)]):
            shot(name, rundir / 'call-dial.png', call('dial'), a.update_goldens, failures)
            # Each screen from a cleared call: the status keys only change what they name.
            for state, keys in (('active', 'call=active number=+79161234567 callms=5000'),
                                ('incoming', 'call=incoming number=+79161234567'),
                                ('ended', 'call=active number=+79161234567 callms=12000 '
                                          'cause=17 call=ended')):
                ok = all([
                    emu_ok('serial', name, '--send', r'fw89 ui-status call=none\r', '--expect',
                           r'ui-status: OK\r?\n', '--timeout', 20),
                    emu_ok('serial', name, '--send', f'fw89 ui-status {keys}\r', '--expect',
                           r'ui-status: OK\r?\n', '--timeout', 20),
                    emu_ok('wait', name, '--seconds', 1)])
                if ok:
                    shot(name, rundir / f'call-{state}.png', call(state), a.update_goldens,
                         failures)
                else:
                    failures.append(f'no "ui-status: OK" for the {state} call screen')
            emu_ok('serial', name, '--send', r'fw89 ui-status call=none\r', '--expect',
                   r'ui-status: OK\r?\n', '--timeout', 20)
        else:
            failures.append('no dialler for the digits typed on the idle screen')
    finally:
        emu_ok('stop', name)

    serial = (rundir / 'serial.log').read_text(errors='replace')
    for line in serial.splitlines():
        if line.startswith('display-test: FAIL'):
            failures.append(line.strip())
    m = re.search(r'display-test: panel (\S+) (\d+x\d+) id (0x[0-9a-f]+) (ok|mismatch|unread) '
                  r'detected (\S+)', serial)
    if not m:
        failures.append('no panel line')
    else:
        print(f'panel: {m.group(1)} {m.group(2)} id {m.group(3)} {m.group(4)} '
              f'detected {m.group(5)}', flush=True)
        if a.board == 's75':
            if m.group(4) != 'unread':
                failures.append(f'S75 panel id read ({m.group(4)}); the stock never reads it')
            if m.group(5) != 'unknown':
                failures.append(f'S75 panel strap {m.group(5)}; the emulator reads it as unknown')
            else:
                print('panel: strap unknown in the emulator '
                      '(doc/emu-gaps/2026-12-06-s75-panel-strap.md)', flush=True)
        elif a.board == 's68':
            # The L2F50333T driver reads no id: the stock S68 never does (board-s68.md fact 10).
            if m.group(4) != 'unread' or m.group(5) != 'none':
                failures.append(f'S68 panel id {m.group(4)}, detected {m.group(5)}')
        elif m.group(4) != 'ok' or m.group(5) != 'jbt6k71':
            failures.append(f'panel id {m.group(3)} {m.group(4)}, detected {m.group(5)}')
    if a.board == 'el71':
        check_el71_strap(serial, failures)
    m = re.search(r'display-test: full-screen update avg (\d+) us min (\d+) max (\d+) runs (\d+)',
                  serial)
    if not m:
        failures.append('no full-screen update time')
    else:
        avg = int(m.group(1))
        print(f'full-screen update: {avg} us average over {m.group(4)} runs '
              f'({1e6 / avg:.1f} frames/s, emulated bus timing)', flush=True)

    trace = (rundir / 'trace.log').read_text(errors='replace').splitlines()
    if a.board == 's75':
        check_w2182(trace, serial, failures)
        check_no_boost(trace, failures)
    else:
        check_backlight(trace, failures)
    if a.board == 'el71':
        check_jbt_sleep(trace, failures)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 's68'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: display-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the screenshot to the golden instead of comparing')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'display_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: display-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
