#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""powerd in the emulator (doc/powerd.md), for one board.

The emulator's charger delivers no current and its battery doesn't respond to it
(doc/emu-gaps/2026-12-14-charging-supervision.md), so the battery levels and the charger are
faked through powerd's debug requests ("fw89 powerd fake-mv / fake-charger"); the gauge itself
is tested on simulated discharges by test/host/powerd. Each instance's battery is
tools/emu/emu.py's BATTERY_MV, above every board's low alert. Three instances run in sequence:

  normal: FW89 on the user's fullflash, with the PMIC trace.
    1. The start: "powerd: start mode=normal reason=key", the gauge's percentage for the emulated
       voltage as boards/<board>.toml's curve gives it with the empty voltage powerd says it uses, the
       one the dump's stock firmware learned (doc/hw/battery.md facts 15-18, 51), the UI's
       "ui: battery N", powerd's status (brightness 5, backlight 30 s, keypad lock never).
    2. Sleep: backlight 5 s and keypad lock 12 s set over the bus; dimmed to level 1 5 s after
       the last key, off 5 s later (LIGHT_PWM1 in the PMIC trace), the DSP asked to idle (its
       clock gated, or "busy" while the telephony stack's layer 1 is camped on it), then
       the keypad lock in powerd and the UI. A key while dark only lights the screen
       ("ui: key woke the screen", no unlock hint); the next key shows the unlock hint.
       Screenshot: locked. Unlocked and in the menu, powerd's next keypad lock leaves the UI
       unlocked: the automatic lock is only for the idle screen.
       Wake: at brightness 1 (the owner's S75, 2026-12-11) locking the keypad turns the
       screen off and a key lights it at level 1: LIGHT_ENABLE, LIGHT_PWM1 and LIGHT_CONTROL in
       the trace are those of the lit screen before (on the S75 without a W2182 the boost stays
       refused, D46, so only the level, and the dimmed screen goes off without fading). "fw89 backlight-stress 5000": no backlight write fails
       while a thread above powerd spins 30 ms at a time (hal/i2c's waits, 2026-12-11).
    3. The settings are kept over a reset (backlight 60 s, keypad lock never).
    4. A charger (faked): "ui: battery N charging", the charging toast. Screenshot.
    5. Low battery (faked voltage): "powerd: alert low", the dialog. Screenshot. OK closes it;
       back above 10 % and low again while the boot screen is up ("ui-alert boot"): the dialog
       waits for the boot screen to close. Then empty (the idle cut-off, held for 30 s of
       the phone's time): "powerd: alert empty", the countdown dialog (screenshot), the UI's switch-off after it,
       "powerd: shutdown request", "powerd: sync", "power: off", and in the trace
       SUPPLY_ENABLE_1 = 0x0D, the backlight off, then POWER = POWEROFF.
  charge: the same flash with /data/fw89var/powerd-test.cfg "start=charger" (the start reason
    the emulator can't give) and /data/fw89var/fw89-test.cfg "trace=1".
    6. "powerd: start mode=charge reason=charger", the UI before the DSP, the charging screen
       (screenshot) with its pulse, no "fw89_main: dsp" until END is held. The backlight times
       out (5 s set over the bus), the pulse stops while dark, and a key only lights the screen
       again. END held: "powerd: switch on", the boot screen until the DSP, audiod and
       mediad have started, then the home screen.
    7. After a reset (charge-only again): the charger taken out ("fake-charger none") switches
       the phone off: "powerd: shutdown charger-removed", "power: off".
  unplugged: a charger start with removal before the first powerd sample.
    8. Expect a PMIC switch-off request without starting the UI.
Screenshots go to tmp/powerd-shots/<board>-*.png (not goldens: the emulator draws the frame
buffer whatever the backlight). Instances are stopped at the end.

  test/emu/powerd_test.py --board el71|e71|s75|s68|c81 [--name PREFIX] [--no-build] [--shots DIR]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import data_image  # noqa: E402
from key_log import QEMU_KEYS  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')

TRACE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[(\w+)\]\s+(READ|WRITE)\[\d\]\s+([0-9A-Fa-f]+):\s+'
                   r'([0-9A-Fa-f]+)')
LIGHT_PWM1 = 0x12  # doc/hw/display.md
LIGHT_PWM2 = 0x13
LIGHT_REGS = {'LIGHT_ENABLE': 0x0C, 'LIGHT_PWM1': LIGHT_PWM1, 'LIGHT_CONTROL': 0x14}
PWM = [0, 8, 16, 28, 40, 64]  # backlight levels 0-5 (platform/display)
PMIC_POWER, POWEROFF = 0x0E, 0x04
PMIC_SUPPLY_ENABLE_1, SWITCH_OFF_SUPPLIES = 0x06, 0x0D
SUPPLIES_SIM = 0x1D
LONG_MS = 1500
NL = rb'\r?\n'


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


class Gauge:
    """services/powerd/src/gauge.c for one reading (the filter then equals the reading)."""

    def __init__(self, board):
        bat = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['battery']
        self.curve = [tuple(p) for p in bat['curve']]
        self.cutoff = bat['cutoff_mv']

    def used(self, mv):
        c = self.curve
        if mv <= c[0][0]:
            return c[0][1]
        for (x0, y0), (x1, y1) in zip(c, c[1:]):
            if mv <= x1:
                return y0 - (y0 - y1) * (mv - x0) // (x1 - x0)
        return c[-1][1]

    def percent(self, mv):
        part = self.used(mv) * 100 // self.used(self.cutoff)
        cap = 0 if part >= 100 else 100 - part
        if cap <= 0:
            return 0
        if cap >= 100:
            return 100
        m = [(0, 0), (50, 960), (80, 1440), (100, 1600)]
        i = 1
        while cap > m[i][0]:
            i += 1
        return (m[i - 1][1] + (m[i][1] - m[i - 1][1]) * (cap - m[i - 1][0]) //
                (m[i][0] - m[i - 1][0])) // 16

    def mv_for(self, lo, hi):
        """The highest whole 10 mV with a percentage in lo..hi."""
        return max(mv for mv in range(3300, 4200, 10) if lo <= self.percent(mv) <= hi)


class Phone:
    def __init__(self, name, board, shots):
        self.name, self.board, self.shots = name, board, shots
        self.dir = ROOT / 'build/run' / name
        roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
        self.keys = {role: QEMU_KEYS[key] for role, key in roles.items()}
        self.keys['hash'] = QEMU_KEYS['HASH']

    def log(self):
        p = self.dir / 'serial.log'
        return p.read_bytes() if p.exists() else b''

    def wait(self, pattern, start, timeout=30):
        deadline = emu.PhoneDeadline(self.name, timeout)
        rx = re.compile(pattern)
        while not deadline.expired():
            m = rx.search(self.log(), start)
            if m:
                return m
            time.sleep(0.1)
        return None

    def command(self, text, answer, timeout=20):
        """Sends "fw89 TEXT"; returns the output from the command on, once ANSWER came."""
        start = len(self.log())
        emu_ok('serial', self.name, '--send', f'fw89 {text}\\r')
        m = self.wait(answer, start, timeout)
        return self.log()[start:m.end()].decode(errors='replace') if m else None

    def key(self, role, hold):
        return emu_ok('key', self.name, f'{self.keys[role]}:{hold}')

    def press(self, role, hold=120):
        """A key the interface took ("ui: shown ... keys N" with trace=1). Under load the emulator can end
        the hold before the phone's debounce has seen it: then nothing was counted, and it is pressed again."""
        def count(since=0):
            seen = re.findall(rb'ui: shown \S+ keys (\d+)\r?\n', self.log()[since:])
            return int(seen[-1]) if seen else -1
        before = count()
        for _ in range(3):
            self.key(role, hold)
            deadline = emu.PhoneDeadline(self.name, 10)
            while not deadline.expired():
                if count() > before:
                    return True
                time.sleep(0.1)
        return False

    def shot(self, what):
        self.shots.mkdir(parents=True, exist_ok=True)
        out = self.shots / f'{self.board}-{what}.png'
        if emu_ok('shot', self.name, out):
            print(f'shot: {out.relative_to(ROOT)}', flush=True)

    def release_end(self, since):
        log = self.log()[since:]
        if b'END held at start' in log and b'END released' not in log:
            start = len(self.log())
            self.key('end', 120)
            self.wait(rb'input: END released', start, 20)

    def pmic_writes(self):
        """(trace time, register, value) of every PMIC write of the last ARM boot."""
        p = self.dir / 'trace.log'
        starts = [[]]
        for line in p.read_text(errors='replace').splitlines() if p.exists() else []:
            # The DSP can reset during the shutdown sequence within one ARM boot.
            if line == 'CPU Reset (CPU 0)' and starts[-1]:
                starts.append([])
            m = TRACE.match(line)
            if m and m.group(2) == 'PMIC' and m.group(3) == 'WRITE':
                starts[-1].append((float(m.group(1)), int(m.group(4), 16), int(m.group(5), 16)))
        return starts[-1]


def field(text, key):
    m = re.search(rf'\b{key}=(\S+)', text or '')
    return m.group(1) if m else None


def status(phone, failures, label):
    text = phone.command('powerd status', rb'powerd: status [^\r\n]*' + NL)
    if text is None:
        failures.append(f'{label}: no answer to "fw89 powerd status"')
        return ''
    line = re.search(r'powerd: status [^\r\n]*', text).group(0)
    print(f'{label}: {line}', flush=True)
    return line


def expect(phone, pattern, start, failures, what, timeout=30):
    m = phone.wait(pattern, start, timeout)
    if not m:
        failures.append(what)
    return m


def boot(phone, flash, failures, *options):
    run(EMU + ['start', phone.name, '--device', f'siemens-{phone.board}', '--flash', flash,
               '--serial', '--trace-io', 'PMIC', '--trace-time', *options])
    if not phone.wait(rb'fw89_main: ui -?\d+' + NL, 0, 120):
        failures.append('FW89 did not start')
        return False
    return True


def check_start(phone, gauge, failures):
    log = phone.log().decode(errors='replace')
    start = re.search(r'powerd: start [^\r\n]*', log)
    bat = re.search(r'powerd: battery [^\r\n]*', log)
    print(f'start: {start.group(0) if start else None}', flush=True)
    print(f'start: {bat.group(0) if bat else None}', flush=True)
    if not start or (field(start.group(0), 'mode'), field(start.group(0), 'reason')) != \
            ('normal', 'key'):
        failures.append('start: no "powerd: start mode=normal reason=key"')
    if not bat:
        failures.append('start: no "powerd: battery" line')
        return
    raw = int(field(bat.group(0), 'raw'))
    empty = re.search(r'powerd: empty voltage idle=(\d+) loaded=(\d+) from ([^\r\n]*)', log)
    if empty:
        print(empty[0], flush=True)
        gauge.cutoff = int(empty[1])
    else:
        failures.append('start: no "powerd: empty voltage" line')
    want = gauge.percent(raw)
    got = int(field(bat.group(0), 'percent'))
    print(f'gauge: {raw} mV -> {got} % (expected {want} % from boards/{phone.board}.toml)',
          flush=True)
    if got != want:
        failures.append(f'gauge: {raw} mV shows {got} %, expected {want} %')
    if field(bat.group(0), 'charger') != 'none':
        failures.append('start: a charger in the emulator')
    if not phone.command('test-cfg trace=1', rb'test-cfg: (OK|FAIL)[^\r\n]*' + NL):
        failures.append('test-cfg: no answer')
    line = status(phone, failures, 'status')
    want_fields = {'mode': 'normal', 'start': 'key', 'percent': str(want), 'screen': 'on',
                   'level': '5', 'brightness': '5', 'backlight': '30', 'autolock': '0',
                   'inhibit': '0'}
    bad = {k: field(line, k) for k, v in want_fields.items() if field(line, k) != v}
    if bad:
        failures.append(f'status: {bad}, expected {want_fields}')


def check_sleep(phone, failures):
    start = len(phone.log())
    if not phone.command('powerd set autolock 12', rb'powerd: set -?\d+' + NL) or \
            'powerd: set 0' not in phone.log()[start:].decode(errors='replace'):
        failures.append('sleep: "powerd set autolock 12" failed')
        return
    t_set = phone.pmic_writes()[-1][0] if phone.pmic_writes() else 0
    start = len(phone.log())
    if not phone.command('powerd set backlight 5', rb'powerd: set -?\d+' + NL):
        failures.append('sleep: "powerd set backlight 5" failed')
        return
    for pattern, what in ((rb'powerd: screen dim level=1', 'no dimming'),
                          (rb'powerd: screen off level=0', 'no backlight off'),
                          # The telephony stack's camped layer 1 keeps the DSP (D66): busy.
                          (rb'powerd: dsp (gated 0|busy -16)', 'the DSP not asked to idle with the screen off'),
                          (rb'powerd: autolock', 'no keypad lock in powerd'),
                          (rb'ui: autolock', 'the UI did not lock the keypad')):
        if not expect(phone, pattern, start, failures, f'sleep: {what}', 40):
            return
    writes = phone.pmic_writes()
    pwm = [(t, v) for t, reg, v in writes if reg == LIGHT_PWM1 and t >= t_set]
    on = [t for t, v in pwm if v == PWM[5]]
    dim = [t for t, v in pwm if v == PWM[1]]
    off = [t for t, v in pwm if v == PWM[0]]
    if not on or not dim or not off:
        failures.append(f'sleep: LIGHT_PWM1 writes {pwm}, expected 64, 8, 0')
    else:
        t_on = max(t for t in on if t < dim[0])
        # A late tick can skip a step. Both outputs must see the same descending levels.
        fade = [[v for t, reg, v in writes if t >= dim[0] and reg == channel]
                for channel in (LIGHT_PWM1, LIGHT_PWM2)]
        for levels in fade:
            if 0 in levels:
                del levels[levels.index(0) + 1:]
        display, keypad = fade
        if (display != keypad or len(display) < 3 or display[-1] != 0
                or any(a <= b for a, b in zip(display, display[1:]))):
            failures.append(f'sleep: expected matching fades, got {display=} {keypad=}')
        print(f'sleep: PWM fade {display=} {keypad=}', flush=True)
        print(f'sleep: LIGHT_PWM1 64 at {t_on:.3f}, 8 at {dim[0]:.3f} (+{dim[0] - t_on:.2f} s), '
              f'0 at {off[0]:.3f} (+{off[0] - dim[0]:.2f} s) (trace time)', flush=True)
        if abs(dim[0] - t_on - 5) > 0.6 or abs(off[0] - dim[0] - 5) > 0.6:
            failures.append('sleep: not dimmed after 5 s and off 5 s later')
    log = phone.log()[start:].decode(errors='replace')
    order = [log.find(s) for s in ('powerd: screen off', 'powerd: autolock')]
    if order[0] > order[1]:
        failures.append('sleep: the keypad locked before the backlight went off (12 s > 10 s)')
    if 'powerd: dsp busy -16' in log:
        check_dsp_retry(phone, failures)

    start = len(phone.log())
    phone.key('down', 120)
    if expect(phone, rb'ui: key woke the screen', start, failures, 'wake: no "key woke"', 20):
        expect(phone, rb'powerd: screen on level=5', start, failures, 'wake: screen not lit')
        m = expect(phone, rb'ui: shown (\S*) keys \d+' + NL, start, failures,
                   'wake: no "ui: shown" after the key', 10)
        if m and b'+lock' in m.group(1):
            failures.append('wake: the key that woke the screen reached the UI (lock hint)')
    # With the screen lit, the same key reaches the locked UI: the unlock hint.
    start = len(phone.log())
    phone.key('down', 120)
    if expect(phone, rb'ui: shown \S*\+lock', start, failures,
              'wake: a key on the lit, locked screen shows no lock hint', 10):
        phone.shot('locked')
    check_no_lock_in_menu(phone, failures)
    for cmd in ('powerd set backlight 60', 'powerd set autolock 0'):
        start = len(phone.log())
        if not phone.command(cmd, rb'powerd: set -?\d+' + NL) or \
                b'powerd: set 0' not in phone.log()[start:]:
            failures.append(f'settings: "{cmd}" failed')


def check_dsp_retry(phone, failures):
    """E71 hardware run 3 (2026-12-14): a DSP user that ended after the screen went off left the
    DSP running. Layer 1 holds it ("dsp busy" at screen off); with the screen still off, the
    radio off releases it and powerd's retry idles it, with "busy" logged only once."""
    start = len(phone.log())
    if not phone.command('radio off', rb'radio: \S+ -?\d+' + NL):
        failures.append('dsp retry: "radio off" failed')
        return
    expect(phone, rb'powerd: dsp gated 0', start, failures,
           'dsp retry: the DSP not idled after layer 1 released it with the screen off', 15)
    if phone.log()[start:].count(b'powerd: dsp busy') > 0:
        failures.append('dsp retry: "dsp busy" logged again at a retry')
    if not phone.command('radio on', rb'radio: \S+ -?\d+' + NL):
        failures.append('dsp retry: "radio on" failed')


def light_state(writes, until=float('inf')):
    """The light registers as the PMIC writes up to trace time UNTIL left them."""
    st = {}
    for t, reg, v in writes:
        if t <= until and reg in LIGHT_REGS.values():
            st[reg] = v
    return {name: st.get(reg) for name, reg in LIGHT_REGS.items()}


def trace_until(phone, done, timeout=10):
    """The PMIC writes once DONE(writes) is true, or after TIMEOUT seconds."""
    deadline = emu.PhoneDeadline(phone.name, timeout)
    while True:
        writes = phone.pmic_writes()
        if done(writes) or deadline.expired():
            return writes
        time.sleep(0.2)


def check_wake(phone, failures):
    """The owner's S75 (2026-12-11): at brightness 1 a key after "screen off" logged "screen on
    level=1" and the backlight stayed dark. The light registers after off and a key must be those
    of the lit screen before; then a thread above powerd spinning 30 ms at a time must not make a
    backlight write fail (fw89 backlight-stress)."""
    start = len(phone.log())
    if not phone.command('powerd set brightness 1', rb'powerd: set -?\d+' + NL) or \
            b'powerd: set 0' not in phone.log()[start:]:
        failures.append('wake: "powerd set brightness 1" failed')
        return
    if not expect(phone, rb'powerd: screen on level=1', start, failures, 'wake: not at level 1'):
        return
    start = len(phone.log())
    if 'app_switcher' not in phone.keys:  # END opens the switcher first
        phone.key('end', 120)
        expect(phone, rb'ui: shown switcher', start, failures, 'wake: END opened no switcher', 10)
    phone.key('end', 120)
    expect(phone, rb'ui: shown home', start, failures, 'wake: END did not go home', 10)
    # The emulator writes trace.log behind the serial output.
    writes = trace_until(phone, lambda w: light_state(w)['LIGHT_PWM1'] == PWM[1])
    t_lit = writes[-1][0] if writes else 0
    lit = light_state(writes)
    start = len(phone.log())
    phone.key('hash', LONG_MS)
    if not expect(phone, rb'powerd: screen off level=0', start, failures,
                  'wake: locking the keypad did not turn the screen off', 10):
        return
    writes = trace_until(phone, lambda w: any(
        t > t_lit and reg == LIGHT_PWM1 and v == 0 for t, reg, v in w))
    offs = [t for t, reg, v in writes if t > t_lit and reg == LIGHT_PWM1 and v == 0]
    if not offs:
        failures.append('wake: no LIGHT_PWM1 = 0 for the screen off')
        return
    start = len(phone.log())
    phone.key('down', 120)
    if not expect(phone, rb'powerd: screen on level=1', start, failures, 'wake: no screen on'):
        return
    after = light_state(trace_until(phone, lambda w: light_state(w) == lit))
    print(f'wake: lit {lit}, off at {offs[0]:.3f}, after the key {after} (trace time)',
          flush=True)
    if lit['LIGHT_PWM1'] != PWM[1] or after != lit:
        failures.append(f'wake: light registers {after} after off and a key, lit {lit}')
    if b'powerd: backlight level' in phone.log()[start:]:
        failures.append('wake: a backlight write failed')
    phone.key('hash', LONG_MS)

    text = phone.command('backlight-stress 5000', rb'backlight-stress: [^\r\n]*' + NL, 120)
    line = re.search(r'backlight-stress: [^\r\n]*', text or '')
    print(f'stress: {line.group(0) if line else None}', flush=True)
    if not line or field(line.group(0), 'failed') != '0' or field(line.group(0), 'hog') == '0':
        failures.append('stress: backlight writes failed with a thread above powerd')
    start = len(phone.log())
    if not phone.command('powerd set brightness 5', rb'powerd: set -?\d+' + NL) or \
            b'powerd: set 0' not in phone.log()[start:]:
        failures.append('wake: "powerd set brightness 5" failed')


def check_no_lock_in_menu(phone, failures):
    """The automatic lock is only for the idle screen: in the menu powerd's event changes nothing."""
    if not phone.command('ui-status locked=0', rb'ui-status: (OK|FAIL)[^\r\n]*' + NL):
        failures.append('menu: "ui-status locked=0" failed')
        return
    start = len(phone.log())
    phone.key('center', 120)
    if not expect(phone, rb'ui: shown menu\S* keys', start, failures, 'menu: not opened', 10):
        return
    start = len(phone.log())
    if not expect(phone, rb'powerd: autolock', start, failures, 'menu: no keypad lock in powerd',
                  40):
        return
    state = phone.command('ui-state', rb'ui-state: [^\r\n]*' + NL)
    keys = len(phone.log())
    for _ in range(2):  # the first key may only light the screen
        phone.key('down', 120)
    m = expect(phone, rb'ui: shown (\S*) keys \d+' + NL, keys, failures,
               'menu: no "ui: shown" after the keys', 10)
    if b'ui: autolock' in phone.log()[start:]:
        failures.append('menu: the UI locked the keypad outside the idle screen')
    elif m and b'+lock' in m.group(1):
        failures.append(f'menu: a key showed the unlock hint ({m.group(1)!r})')
    else:
        front = re.search(r'ui-state: [^\r\n]*', state or '')
        print(f'menu: powerd: autolock, the UI stays unlocked '
              f'({front.group(0) if front else "no ui-state"})', flush=True)


def check_settings_kept(phone, failures):
    start = len(phone.log())
    emu_ok('mon', phone.name, 'system_reset')
    if not phone.wait(rb'fw89_main: ui -?\d+' + NL, start, 120):
        failures.append('reset: FW89 did not start again')
        return False
    line = status(phone, failures, 'after reset')
    if (field(line, 'backlight'), field(line, 'autolock')) != ('60', '0'):
        failures.append('settings: backlight 60 s and keypad lock never not kept over a reset')
    if not phone.command('test-cfg trace=1', rb'test-cfg: (OK|FAIL)[^\r\n]*' + NL):
        failures.append('test-cfg: no answer after the reset')
    return True


def check_charger(phone, failures):
    start = len(phone.log())
    phone.command('powerd fake-charger charger', rb'powerd: fake-charger -?\d+' + NL)
    if expect(phone, rb'powerd: battery [^\r\n]*charger=charger', start, failures,
              'charger: powerd did not publish the charger') and \
            expect(phone, rb'ui: battery \d+ charging', start, failures,
                   'charger: the UI did not show charging'):
        phone.wait(rb'ui: shown \S*\+toast', start, 5)
        phone.shot('charger')
    start = len(phone.log())
    phone.command('powerd fake-charger off', rb'powerd: fake-charger -?\d+' + NL)
    expect(phone, rb'ui: battery \d+' + NL, start, failures, 'charger: no update when removed')


def check_low_empty(phone, gauge, failures):
    low_mv = gauge.mv_for(4, 10)
    # Empty is the cut-off, not a level (doc/hw/battery.md facts 19-21): at the idle cut-off the
    # estimate and the level are at empty with the screen lit or dark (doc/powerd.md step 6),
    # after GAUGE_EMPTY_HOLD_MS of the phone's time.
    empty_mv = gauge.cutoff
    print(f'low: {low_mv} mV = {gauge.percent(low_mv)} %, empty: {empty_mv} mV = '
          f'{gauge.percent(empty_mv)} %', flush=True)
    phone.release_end(0)
    start = len(phone.log())
    phone.command(f'powerd fake-mv {low_mv}', rb'powerd: fake-mv -?\d+' + NL)
    if expect(phone, rb'powerd: alert low percent=%d' % gauge.percent(low_mv), start, failures,
              'low: no "powerd: alert low"') and \
            expect(phone, rb'ui: shown \S*\+lowbattery', start, failures,
                   'low: no low-battery dialog'):
        phone.shot('low-battery')
    check_low_during_boot(phone, gauge, low_mv, failures)
    start = len(phone.log())
    phone.command(f'powerd fake-mv {empty_mv}', rb'powerd: fake-mv -?\d+' + NL)
    if not expect(phone, rb'powerd: alert empty', start, failures, 'empty: no alert', 120) or \
            not expect(phone, rb'ui: shown \S*\+batteryempty', start, failures,
                       'empty: no battery-empty dialog'):
        return
    phone.shot('battery-empty')
    steps = [(rb'ui: switch off', 'the countdown did not switch off'),
             (rb'ui: shown \S*\+shutdown', 'no shutdown screen'),
             (rb'powerd: shutdown request', 'the UI did not ask powerd'),
             (rb'powerd: sync', 'no sync'),
             (rb'power: off', 'no "power: off"')]
    for pattern, what in steps:
        if not expect(phone, pattern, start, failures, f'empty: {what}', 120):
            return
    emu.phone_sleep(phone.name, 2)  # the trace file is written behind the console
    w = phone.pmic_writes()
    sup = [t for t, reg, v in w if reg == PMIC_SUPPLY_ENABLE_1 and v == SWITCH_OFF_SUPPLIES]
    dark = [t for t, reg, v in w if reg == LIGHT_PWM1 and v == 0]
    off = [t for t, reg, v in w if reg == PMIC_POWER and v & POWEROFF]
    print(f'empty: SUPPLY_ENABLE_1 = 0x0D at {sup[-1] if sup else None}, backlight 0 at '
          f'{dark[-1] if dark else None}, POWEROFF at {off[-1] if off else None} (trace time)',
          flush=True)
    if not sup or not dark or not off or not sup[-1] <= dark[-1] <= off[-1]:
        failures.append('empty: not SUPPLY_ENABLE_1 = 0x0D, backlight off, POWEROFF in order')


def check_low_during_boot(phone, gauge, low_mv, failures):
    """An alert that comes while the boot screen is up is shown once it has closed."""
    start = len(phone.log())
    phone.key('soft_left', 120)
    if not expect(phone, rb'ui: shown home keys', start, failures, 'low: OK did not close it', 10):
        return
    ok_mv = gauge.mv_for(30, 60)
    phone.command(f'powerd fake-mv {ok_mv}', rb'powerd: fake-mv -?\d+' + NL)
    # With hold=1 the boot screen stays until a key closes it, as its time would.
    phone.command('test-cfg hold=1', rb'test-cfg: \S+' + NL)
    phone.command('ui-alert boot', rb'ui-alert: \S+' + NL)
    start = len(phone.log())
    phone.command(f'powerd fake-mv {low_mv}', rb'powerd: fake-mv -?\d+' + NL)
    alert = expect(phone, rb'powerd: alert low', start, failures, 'boot: no second low alert')
    if alert:
        emu.phone_sleep(phone.name, 2)
        if b'+lowbattery' in phone.log()[start:]:
            failures.append('boot: the low-battery dialog came over the boot screen')
    phone.key('down', 120)
    low = expect(phone, rb'ui: shown \S*\+lowbattery', start, failures,
                 'boot: no low-battery dialog after the boot screen', 15)
    phone.command('test-cfg hold=0', rb'test-cfg: \S+' + NL)
    if not alert or not low:
        return
    shown = re.findall(rb'ui: shown (\S+)', phone.log()[alert.end():low.start()])
    print(f'boot: after the alert {[s.decode() for s in shown]}, then the dialog', flush=True)
    if not shown or any(not s.endswith(b'+boot') for s in shown):
        failures.append(f'boot: the alert did not wait for the boot screen: {shown}')
    phone.key('soft_left', 120)


def check_charge_dark(phone, failures):
    """The charging screen: the backlight times out, the pulse stops, a key lights it again."""
    if not phone.wait(rb'ui: charge pulse on', 0, 10):
        failures.append('charge: the level does not pulse')
    start = len(phone.log())
    if not phone.command('powerd set backlight 5', rb'powerd: set -?\d+' + NL):
        failures.append('charge: "powerd set backlight 5" failed')
        return
    for pattern, what in ((rb'powerd: screen off level=0', 'the backlight did not time out'),
                          (rb'ui: charge pulse off', 'the pulse went on with the screen dark')):
        if not expect(phone, pattern, start, failures, f'charge: {what}', 40):
            return
    start = len(phone.log())
    phone.key('down', 120)
    for pattern, what in ((rb'ui: key woke the screen', 'a key did not wake the screen'),
                          (rb'powerd: screen on level=5', 'the screen was not lit'),
                          (rb'ui: charge pulse on', 'the pulse did not start again')):
        if not expect(phone, pattern, start, failures, f'charge: {what}', 20):
            return
    state = phone.command('ui-state', rb'ui-state: [^\r\n]*' + NL)
    if not state or '+charging' not in state:
        failures.append(f'charge: not on the charging screen after the key: {state!r}')
    phone.command('powerd set backlight 30', rb'powerd: set -?\d+' + NL)


def check_charge_mode(phone, failures):
    log = phone.log().decode(errors='replace')
    start = re.search(r'powerd: start [^\r\n]*', log)
    print(f'charge: {start.group(0) if start else None}', flush=True)
    if not start or (field(start.group(0), 'mode'), field(start.group(0), 'reason')) != \
            ('charge', 'charger'):
        failures.append('charge: no "powerd: start mode=charge reason=charger"')
        return
    # The timer IRQ can print in the middle of fw89_main's UART write.
    log = re.sub(r'tick: 100 ticks in \d+ GPTU0 interrupts\r?\n', '', log)
    if 'fw89_main: powerd 1' not in log:
        failures.append('charge: fw89_main did not get the charge mode')
    phone.release_end(0)
    if not phone.wait(rb'ui: shown \S*\+charging', 0, 20):
        failures.append('charge: no charging screen')
    phone.shot('charging')
    line = status(phone, failures, 'charge')
    if (field(line, 'mode'), field(line, 'charger')) != ('charge', 'charger'):
        failures.append('charge: status is not mode=charge charger=charger')
    check_charge_power(phone, failures)
    check_charge_log(phone, failures)
    check_charge_dark(phone, failures)
    if b'fw89_main: dsp' in phone.log():
        failures.append('charge: the DSP started in charge-only mode')
        return
    start = len(phone.log())
    phone.key('end', LONG_MS)
    # The boot screen comes with END held; its trace line may follow the DSP's.
    if expect(phone, rb'ui: shown home\+boot', start, failures,
              'switch on: no boot screen after END held', 60):
        phone.shot('boot')
    at = start
    for pattern, what in ((rb'powerd: switch on', 'END held did not switch on'),
                          (rb'fw89_main: dsp 0', 'no DSP after switching on'),
                          (rb'fw89_main: audiod 0', 'no audiod after the DSP'),
                          (rb'fw89_main: mediad 0', 'no mediad after audiod'),
                          (rb'ui: shown home keys', 'no home screen after the start')):
        m = expect(phone, pattern, at, failures, f'switch on: {what}', 60)
        if not m:
            return
        at = m.end()
    phone.shot('switched-on')
    emu.phone_sleep(phone.name, 2)  # the trace file is written behind the console
    sup = [v for t, reg, v in phone.pmic_writes() if reg == PMIC_SUPPLY_ENABLE_1]
    if SUPPLIES_SIM not in sup or sup.index(SUPPLIES_SIM) < sup.index(SWITCH_OFF_SUPPLIES):
        failures.append(f'switch on: SUPPLY_ENABLE_1 not 0x1D after 0x0D: {sup}')


def check_charge_power(phone, failures):
    """Charge-only mode's power state: SUPPLY_ENABLE_1 = 0x0D, the unbooted DSP's clock gated."""
    m = expect(phone, rb'power: charge-only supplies (-?\d+) dsp (-?\d+)', 0, failures,
               'charge: no "power: charge-only" line', 10)
    if m and (m.group(1), m.group(2)) != (b'0', b'0'):
        failures.append(f'charge: {m.group(0).decode()}')
    emu.phone_sleep(phone.name, 2)  # the trace file is written behind the console
    sup = [v for t, reg, v in phone.pmic_writes() if reg == PMIC_SUPPLY_ENABLE_1]
    print(f'charge: SUPPLY_ENABLE_1 writes {[hex(v) for v in sup]}', flush=True)
    # Twice on the S75, whose USB start repeats the stock's supply write (hal_pmic_usb_boot()).
    if set(sup) != {SWITCH_OFF_SUPPLIES}:
        failures.append(f'charge: SUPPLY_ENABLE_1 writes {sup}, expected only 0x0D')


def check_charge_log(phone, failures):
    """The charging log: the start line and the first minute's line, read back over the console."""
    text = phone.command('powerd charge-log', rb'powerd: charge-log -?\d+' + NL)
    lines = re.findall(r'powerd: charge-log (\S+(?: \S+)? up=[^\r\n]*)', text or '')
    for line in lines:
        print(f'charge log: {line}', flush=True)
    if not text or not any('start mode=charge reason=charger' in x for x in lines):
        failures.append('charge log: no start line')
    if not any(re.search(r'mode=charge charger=charger mv=\d+ raw=\d+ percent=\d+ screen=\w+ '
                         r'playing=0 cpu=\S+ charge=[a-z]+ reason=[a-z-]+ temp=-?\d+ fake$', x) for x in lines):
        failures.append('charge log: no minute line')


def check_removed_at_boot(phone, flash, failures):
    """S68: the PMIC latched a charger start but unplugged before powerd ran."""
    run(EMU + ['start', phone.name, '--device', f'siemens-{phone.board}', '--flash', flash,
               '--serial', '--trace-io', 'PMIC', '--trace-time'])
    if not phone.wait(rb'powerd: sync|fw89_main: ui ', 0, 60):
        failures.append('early removal: no power-off')
        return
    # IRQs can be masked before the last UART line drains. Check the PMIC itself.
    deadline = emu.PhoneDeadline(phone.name, 5)
    while not any(reg == PMIC_POWER and val & POWEROFF for _, reg, val in phone.pmic_writes()):
        if deadline.expired():
            failures.append('early removal: missing PMIC power-off request')
            break
        time.sleep(0.1)
    log = phone.log()
    for expected in (b'powerd: start mode=off reason=charger mv=3789',
                     b'powerd: shutdown charger-removed', b'powerd: sync'):
        if expected not in log:
            failures.append(f'early removal: missing {expected!r}')
    if b'fw89_main: ui ' in log or b'power: charge-only' in log:
        failures.append('early removal: started UI or charge-only supplies')


def check_restart_normal(phone, failures):
    """Restart in the Phone menu with the charger in (after the switch-on from charge-only mode): normal
    mode again, though the start reason is the charger's. The next reset gives charge-only mode
    (check_charger_removed): the mark works once."""
    start = len(phone.log())
    phone.press('end' if 'app_switcher' in phone.keys else 'soft_right')
    if not expect(phone, rb'ui: shown home\+sheet', start, failures, 'restart: no Phone menu', 20):
        return
    if not phone.press('down'):
        failures.append('restart: the Phone menu did not take the down key')
        return
    phone.key('center', 120)
    at = start
    for pattern, what in ((rb'powerd: restart request', 'powerd was not asked'),
                          # The reset can cut off the line that announces it: the console's rest has 500 ms.
                          (rb'FW89 \S+ board=\S+ hwid=', 'no reset'),
                          (rb'powerd: restarted, not started by charger', 'no mark found'),
                          (rb'powerd: start mode=normal reason=key', 'not normal mode'),
                          (rb'fw89_main: ui -?\d+' + NL, 'no UI')):
        m = expect(phone, pattern, at, failures, f'restart: {what}', 120)
        if not m:
            return
        at = m.end()
    phone.release_end(start)


def check_charger_removed(phone, failures):
    start = len(phone.log())
    emu_ok('mon', phone.name, 'system_reset')
    if not phone.wait(rb'fw89_main: ui -?\d+' + NL, start, 120):
        failures.append('removed: FW89 did not start again')
        return
    if not phone.wait(rb'powerd: start mode=charge', start, 5):
        failures.append('removed: not charge-only mode after the reset')
        return
    phone.release_end(start)
    phone.wait(rb'ui: shown \S*\+charging', start, 20)
    start = len(phone.log())
    emu_ok('serial', phone.name, '--send', 'fw89 powerd fake-charger none\\r')
    for pattern, what in ((rb'powerd: shutdown charger-removed', 'no switch-off'),
                          (rb'ui: shown \S*\+shutdown', 'no shutdown screen'),
                          (rb'powerd: sync', 'no sync')):
        if not expect(phone, pattern, start, failures, f'removed: {what}', 20):
            return
    deadline = emu.PhoneDeadline(phone.name, 5)
    while not any(reg == PMIC_POWER and val & POWEROFF for _, reg, val in phone.pmic_writes()):
        if deadline.expired():
            failures.append('removed: missing PMIC power-off request')
            break
        time.sleep(0.1)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='instance name prefix (default: powerd-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--shots', default=str(ROOT / 'tmp/powerd-shots'), help='screenshot folder')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'powerd_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    base = Path(base).resolve()
    out = ROOT / 'build' / a.board
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board])
    work = out / 'powerd-test'
    work.mkdir(exist_ok=True)
    flash = work / 'flash.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base', base,
         '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.args(a.board, out / 'gen/flashmap.json'))
    data = work / 'data'
    shutil.rmtree(data, ignore_errors=True)
    data.mkdir()
    (data / 'fw89var').mkdir()
    (data / 'fw89var' / 'powerd-test.cfg').write_text('start=charger\n')
    (data / 'fw89var' / 'fw89-test.cfg').write_text('trace=1\n')
    charge = work / 'flash-charge.bin'
    run([sys.executable, str(ROOT / 'tools/fw89.py'), 'flash', '--board', a.board,
         '--base', base, '--data-dir', data, '--out', charge])

    (data / 'fw89var' / 'powerd-test.cfg').write_text('start=charger-removed\nmv=3789\n')
    unplugged = work / 'flash-unplugged.bin'
    run([sys.executable, str(ROOT / 'tools/fw89.py'), 'flash', '--board', a.board,
         '--base', base, '--data-dir', data, '--out', unplugged])

    gauge = Gauge(a.board)
    prefix = a.name or f'powerd-test-{a.board}'
    shots = Path(a.shots)
    failures = []
    phone = Phone(f'{prefix}-unplugged', a.board, shots)
    try:
        check_removed_at_boot(phone, unplugged, failures)
    finally:
        emu_ok('stop', phone.name)
    phone = Phone(f'{prefix}-normal', a.board, shots)
    try:
        if boot(phone, flash, failures):
            phone.release_end(0)
            check_start(phone, gauge, failures)
            check_sleep(phone, failures)
            check_wake(phone, failures)
            if check_settings_kept(phone, failures):
                check_charger(phone, failures)
                check_low_empty(phone, gauge, failures)
    finally:
        emu_ok('stop', phone.name)
    phone = Phone(f'{prefix}-charge', a.board, shots)
    try:
        if boot(phone, charge, failures):
            check_charge_mode(phone, failures)
            check_restart_normal(phone, failures)
            check_charger_removed(phone, failures)
    finally:
        emu_ok('stop', phone.name)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: powerd-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
