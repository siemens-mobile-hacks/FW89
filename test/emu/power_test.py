#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of the RTC, battery ADC, PMIC core, charger set-up, watchdog policy and
power-off (doc/hw/pmic.md, "Switching off").

For one board: builds FW89's image, makes a flash from the user's fullflash and boots it
with the serial console and the PMIC, GPIO and RTC I/O traces. One instance, four starts:
  1. "fw89 power-info": the PMIC identification is supported, the start-up record (boot reason)
     is logged, the battery reads emu.py's BATTERY_MV within 2 % with the phone's own
     calibration, the RTC is running and CLOCK_REALTIME is its time (the emulator seeds it with
     the host's clock). "fw89 time set" moves CLOCK_REALTIME and the RTC counter together.
     The charger set-up at start copies the stock's (doc/hw/charging.md, "FW89"): PM_CHARGE_UC
     driven low and never high, the IRQ masks 0x0A/0x40, CHARGE_CONTROL bit 3 cleared by one
     read-modify-write and no other write of CHARGE_CONTROL; no charger (the emulator has none)
     and the start reason "key" (the emulator holds END at power-on).
     The boot screen is up from right after powerd's start ("ui: shown home+boot" before
     "fw89_main: dsp") until the start is done (the idle screen after "fw89_main: mediad").
  2. After a system reset: CLOCK_REALTIME is the RTC's counter again, still the time set before
     the reset (the emulator keeps the RTC's registers across resets since pmb887x-emu
     2f6ddc8e2e), and FW89 never wrote the counter at start. Then the UI's switch-off during playback
     (a generated test track playing): END on the idle screen opens its menu and the centre key
     chooses Switch off (doc/ui/README.md, "power-menu"), the shutdown screen's steps "Stopping audio" (the UI stops audiod) and "Saving files", the UI's request
     to powerd, "powerd: sync" and "power: off" on the console, no assertion, on the EL71 the
     JBT6K71's stock off ramp (DISPLAY_CONTROL F7EE..0010 with its waits) and its reset held low
     (doc/hw/display.md fact 71, LCD0 trace), the PMIC's POWER register written with POWEROFF, then PM_WADOG toggled every 112.5 ms (the
     stock watchdog switch-off).
  3. After another reset: the hang test. "fw89 wdt-hang 1000" registers a client that never
     beats; the console names it, PM_WADOG stops toggling within the lease and the PMIC's
     watchdog switches the phone off.
  4. Switched on again: the hang's report is copied from the EXIT log to /data and names the
     client, and dmesg.log names the report.
All PM_WADOG intervals while FW89 serves it stay inside the PMIC's window. Trace times are the
guest's virtual time, which runs slower than the host's clock; the checks use them, not waits.
The instance is stopped. Screenshots of the boot screen and the shutdown screen go to
tmp/power-shots/<board>-*.png.

  test/emu/power_test.py --board el71|s75 [--name N] [--no-build] [--shots DIR]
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
from key_log import QEMU_KEYS, qemu_keys  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools'))
import fw89  # noqa: E402
from emu import BATTERY_MV  # noqa: E402

EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')

TRACE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[(\w+)\]\s+(READ|WRITE)\[\d\]\s+([0-9A-Fa-f]+):\s+'
                   r'([0-9A-Fa-f]+)')
PM_WADOG_REG = 0xF4300118
JBT_DISPLAY_CONTROL = 0x100
JBT_OFF_RAMP = [(0xF7EE, 50), (0xF012, 50), (0xE011, 50), (0xC011, 50), (0x4010, 25), (0x0010, 0)]
DISP_RESET1_REG = 0xF430008C
GPIO_LEVEL_MASK, GPIO_OUT_LOW = 0x700, 0x500
GPIO_DATA = 1 << 9
RTC_CNT = 0xF470001C
PMIC_POWER, POWEROFF = 0x0E, 0x04
PMIC_SUPPLY_ENABLE_1, SWITCH_OFF_SUPPLIES = 0x06, 0x0D  # doc/hw/pmic.md facts 13-14
PMIC_IRQ_MASK = {0x03: 0x0A, 0x04: 0x40}  # doc/hw/charging.md fact 5
PMIC_CHARGE_CONTROL, CHARGE_BIT3 = 0x10, 0x08  # doc/hw/charging.md facts 1, 10-12
PM_CHARGE_UC_REG, PM_CHARGE_UC_LOW = 0xF43000D0, 0x500  # GPIO 44, charging.md fact 18
WINDOW_S = (0.45, 2.2)  # hal/include/hal/wdt.h
LEASE_S = 5.0  # platform/include/platform/watchdog.h
CHECK_S = 2.2
FORCE_OFF_S = 0.1125  # hal/include/hal/wdt.h, HAL_PMIC_WDT_FORCE_OFF_US
SHORT_MS = 120
BOOTED = re.compile(rb'fw89_main: dsp -?\d+\r?\n')
COPIED = re.compile(rb'logs: crash report /data/fw89var/logs/(crash-\d+\.log) from EXIT seq \d+')
# Two generated fixtures, about 13 s each: still playing when the switch-off comes.
SONG, NEXT = '/data/music/samples/03-spring-sea.flac', '/data/music/samples/01-morning-waltz.mp3'
CRASH = re.compile(rb'up_assert|PANIC|ui: FAIL|Assertion failed')


def run(cmd):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=ROOT, check=True)


def emu_ok(*args):
    return subprocess.run(EMU + [str(a) for a in args], cwd=ROOT).returncode == 0


def emu_running(name, wait_s=0):
    """Whether the instance's emulator still runs, waiting up to WAIT_S for it to stop."""
    pid_file = ROOT / 'build/run' / name / 'pid'
    deadline = time.monotonic() + wait_s
    while True:
        try:
            os.kill(int(pid_file.read_text()), 0)
        except (FileNotFoundError, ValueError, ProcessLookupError):
            return False
        except PermissionError:
            return True
        if time.monotonic() >= deadline:
            return True
        time.sleep(0.5)


class Phone:
    def __init__(self, name, board, shots=None):
        self.name, self.board, self.shots = name, board, shots
        self.dir = ROOT / 'build/run' / name
        roles = tomllib.loads((ROOT / f'boards/{board}.toml').read_text())['keys']
        self.keys = qemu_keys(board, roles)
        self.keys.update({'star': QEMU_KEYS['STAR'], 'hash': QEMU_KEYS['HASH']})
        self.off_start, self.off_at = None, None
        self.switched_off = False

    def log(self):
        p = self.dir / 'serial.log'
        return p.read_bytes() if p.exists() else b''

    def wait(self, pattern, start, timeout=30):
        """PATTERN in the console from START within TIMEOUT seconds of the phone's time."""
        deadline = emu.PhoneDeadline(self.name, timeout)
        while not deadline.expired():
            m = re.compile(pattern).search(self.log(), start)
            if m:
                return m
            time.sleep(0.1)
        return None

    def command(self, text, answer, timeout=20):
        """Sends "fw89 TEXT"; returns the decoded output from the command on, once ANSWER came."""
        start = len(self.log())
        emu_ok('serial', self.name, '--send', f'fw89 {text}\\r')
        m = self.wait(answer, start, timeout)
        return self.log()[start:m.end()].decode(errors='replace') if m else None

    def key(self, role, hold):
        return emu_ok('key', self.name, f'{self.keys[role]}:{hold}')

    def shot(self, what):
        if not self.shots:
            return
        self.shots.mkdir(parents=True, exist_ok=True)
        out = self.shots / f'{self.board}-{what}.png'
        if emu_ok('shot', self.name, out):
            print(f'shot: {out}', flush=True)

    def trace(self):
        """Starts (lists of (time, channel, op, address, value)), split at ARM CPU resets.
        Trace times are the guest's virtual time, which runs slower than the host's clock."""
        p = self.dir / 'trace.log'
        starts = [[]]
        for line in p.read_text(errors='replace').splitlines() if p.exists() else []:
            # The DSP can reset during shutdown while the ARM and RTC keep running.
            if line == 'CPU Reset (CPU 0)' and starts[-1]:
                starts.append([])
            m = TRACE.match(line)
            if m:
                starts[-1].append((float(m.group(1)), m.group(2), m.group(3),
                                   int(m.group(4), 16), int(m.group(5), 16)))
        return starts

    def toggles(self, start):
        """Trace times at which PM_WADOG changed level in one start."""
        level, out = None, []
        for t, ch, op, addr, val in start:
            if ch != 'GPIO' or op != 'WRITE' or addr != PM_WADOG_REG:
                continue
            high = bool(val & GPIO_DATA)
            if level is not None and high != level:
                out.append(t)
            level = high
        return out

    def release_end(self, since):
        """ONLINE releases END automatically. A synthetic press can race that release
        and open the power menu before the test sends its intended key."""
        if b'input: END held at start' not in self.log()[since:]:
            return True
        return self.wait(rb'input: END released', since, 20) is not None


def field(text, key):
    m = re.search(rf'\b{key}=(\S+)', text or '')
    return m.group(1) if m else None


def check_info(phone, expected_mv, failures):
    text = phone.command('power-info', rb'power-info: rtc [^\r\n]*\r?\n')
    if text is None:
        failures.append('power-info: no answer')
        return
    for line in text.splitlines():
        if line.startswith('power-info:'):
            print(line.strip(), flush=True)
    pmic = re.search(r'power-info: pmic [^\r\n]*', text).group(0)
    if field(pmic, 'known') != '1':
        failures.append(f'power-info: PMIC not supported: {pmic}')
    # The emulator's 0x85 is the stock's type 2 (doc/hw/pmic.md fact 16).
    if field(pmic, 'type') != '2':
        failures.append(f'power-info: PMIC type is not 2: {pmic}')
    bat = re.search(r'power-info: battery [^\r\n]*', text).group(0)
    mv = field(bat, 'mv')
    if mv is None or abs(int(mv) - expected_mv) > expected_mv * 0.02:
        failures.append(f'battery: {mv} mV, expected {expected_mv} mV +-2 %')
    if field(bat, 'calibrated') != '1':
        failures.append('battery: no EELITE calibration used')
    rtc = re.search(r'power-info: rtc [^\r\n]*', text).group(0)
    if field(rtc, 'state') != 'ok':
        failures.append(f'rtc: {rtc}')
    charger = re.search(r'power-info: charger[^\r\n]*', text)
    charger = charger.group(0) if charger else ''
    if (field(charger, 'charger'), field(charger, 'state'), field(charger, 'start')) != \
            ('absent', 'none', 'key'):
        failures.append(f'power-info: expected charger=absent state=none start=key: {charger!r}')


def check_charger_setup(phone, failures):
    """The first start's charger set-up (doc/hw/charging.md, "FW89")."""
    first = phone.trace()[0]
    pmic = [(t, op, reg, val) for t, ch, op, reg, val in first if ch == 'PMIC']
    for reg, value in PMIC_IRQ_MASK.items():
        w = [val for _, op, r, val in pmic if op == 'WRITE' and r == reg]
        if w != [value]:
            failures.append(f'charger: IRQ_MASK 0x{reg:02X} written {w}, expected [0x{value:02X}]')
    cc = [(op, val) for _, op, reg, val in pmic if reg == PMIC_CHARGE_CONTROL]
    writes = [i for i, (op, _) in enumerate(cc) if op == 'WRITE']
    print(f'charger: CHARGE_CONTROL accesses {cc}', flush=True)
    if len(writes) != 1 or writes[0] == 0 or cc[writes[0] - 1][0] != 'READ':
        failures.append(f'charger: CHARGE_CONTROL not one read-modify-write: {cc}')
    else:
        before, after = cc[writes[0] - 1][1], cc[writes[0]][1]
        if after != before & ~CHARGE_BIT3:
            failures.append(f'charger: CHARGE_CONTROL 0x{before:02X} -> 0x{after:02X}, expected '
                            'bit 3 cleared and nothing else')
    uc = [val for start in phone.trace() for _, ch, op, reg, val in start
          if ch == 'GPIO' and op == 'WRITE' and reg == PM_CHARGE_UC_REG]
    if PM_CHARGE_UC_LOW not in uc or any(v & GPIO_DATA for v in uc):
        failures.append(f'charger: PM_CHARGE_UC writes {[hex(v) for v in uc]}, expected low only')


def check_time(phone, expect, label, failures, tolerance=10):
    """EXPECT is a time or a (first, last) range of times, TOLERANCE seconds either side."""
    text = phone.command('time', rb'time: now=[^\r\n]*\r?\n')
    if text is None:
        failures.append(f'{label}: no answer to "fw89 time"')
        return None
    now, rtc = int(field(text, 'now')), int(field(text, 'rtc'))
    lo, hi = expect if isinstance(expect, tuple) else (expect, expect)
    shown = f'{lo}..{hi}' if lo != hi else f'{lo}'
    print(f'{label}: CLOCK_REALTIME {now}, RTC {rtc}, expected {shown}, state '
          f'{field(text, "state")}', flush=True)
    if not lo - tolerance <= now <= hi + tolerance:
        failures.append(f'{label}: CLOCK_REALTIME {now}, expected {shown} +-{tolerance} s')
    if abs(now - rtc) > 2:
        failures.append(f'{label}: CLOCK_REALTIME {now} and RTC {rtc} differ')
    return now


def reset(phone, failures, label):
    """Returns the serial log offset of the new start, or None."""
    start = len(phone.log())
    emu_ok('mon', phone.name, 'system_reset')
    if not phone.wait(BOOTED, start, 120):
        failures.append(f'{label}: FW89 did not start again after the reset')
        return None
    return start


def check_window(phone, failures):
    """Every interval between PM_WADOG toggles while FW89 serves it, in every start."""
    intervals = []
    for i, start in enumerate(phone.trace()):
        t = [x for x in phone.toggles(start) if i != phone.off_start or x <= phone.off_at]
        # The take-over at each start writes low, then high, within microseconds (fact 14 of
        # doc/hw/watchdog.md); that pair is not a service.
        intervals += [b - a for a, b in zip(t, t[1:]) if b - a > 0.001]
    if not intervals:
        failures.append('PM_WADOG: fewer than two toggles in the trace')
        return
    lo, hi = min(intervals), max(intervals)
    print(f'PM_WADOG: {len(intervals)} intervals, {lo * 1000:.1f}..{hi * 1000:.1f} ms',
          flush=True)
    if lo < WINDOW_S[0] or hi > WINDOW_S[1]:
        failures.append(f'PM_WADOG interval outside {WINDOW_S[0]}-{WINDOW_S[1]} s')


def check_boot(phone, failures):
    """The first start: the boot screen from right after powerd until the start is done."""
    idle = phone.wait(rb'ui: shown home keys', 0, 30)
    log = phone.log()
    at = {k: log.find(k) for k in (b'home+boot keys', b'fw89_main: powerd',
                                   b'fw89_main: dsp', b'fw89_main: mediad')}
    print(f'boot: offsets in the log {dict((k.decode(), v) for k, v in at.items())}, idle at '
          f'{idle.start() if idle else None}', flush=True)
    if not 0 <= at[b'fw89_main: powerd'] < at[b'home+boot keys'] < at[b'fw89_main: dsp']:
        failures.append('boot: the boot screen did not come between powerd and the DSP')
    if not idle or idle.start() < at[b'fw89_main: mediad']:
        failures.append('boot: the idle screen came before the start was done (or never)')


def check_display_off(last, at, failures):
    """EL71: the JBT6K71's stock off sequence before POWEROFF (doc/hw/display.md fact 71)."""
    ramp = [(t, val) for t, ch, op, reg, val in last
            if ch == 'LCD0' and op == 'WRITE' and reg == JBT_DISPLAY_CONTROL and t < at]
    ramp = ramp[-len(JBT_OFF_RAMP):]
    resets = [t for t, ch, op, reg, val in last if ch == 'GPIO' and op == 'WRITE'
              and reg == DISP_RESET1_REG and val & GPIO_LEVEL_MASK == GPIO_OUT_LOW and t < at]
    print('poweroff: display off ' + ', '.join(f'{v:04X} at {t:.3f}' for t, v in ramp) +
          (f', reset low at {resets[-1]:.3f} s' if resets else ', no reset'), flush=True)
    if [v for _, v in ramp] != [v for v, _ in JBT_OFF_RAMP]:
        failures.append('poweroff: DISPLAY_CONTROL not F7EE, F012, E011, C011, 4010, 0010')
        return
    if any(b[0] - a[0] < ms / 1000 * 0.95 for a, b, (_, ms) in zip(ramp, ramp[1:], JBT_OFF_RAMP)):
        failures.append('poweroff: display off steps closer than 50, 50, 50, 50, 25 ms')
    if not resets or resets[-1] < ramp[-1][0]:
        failures.append('poweroff: the panel reset (DISP_RESET1) not held low after the off ramp')


def check_poweroff(phone, since, failures):
    if not phone.wait(rb'fw89_main: ui -?\d+\r?\n', since, 60):
        failures.append('poweroff: the start did not finish after the reset')
        return
    if not phone.command('test-cfg trace=1 noanim=1', rb'test-cfg: (OK|FAIL)[^\r\n]*\r?\n'):
        failures.append('poweroff: no answer to test-cfg')
        return
    if not phone.release_end(since):
        failures.append('poweroff: END was not released after reset')
        return
    # The switch-off during playback (after a hardware crash: PCM stopped while audiod wrote).
    play = phone.command(f'audio play {SONG}', rb'audio: play -?\d+\r?\n')
    phone.command(f'audio next {NEXT}', rb'audio: next -?\d+\r?\n')
    status = phone.command('audio status', rb'audio: status 0\r?\n')
    if not play or 'audio: play 0' not in play or not status or 'state=playing' not in status:
        failures.append(f'poweroff: {SONG} is not playing: {status!r}')
    start = len(phone.log())
    phone.key('end', SHORT_MS)
    if not phone.wait(rb'ui: shown home\+sheet', start, 20):
        failures.append('poweroff: END on the idle screen did not open its menu')
        return
    phone.key('center', SHORT_MS)  # Switch off, the first row
    at = start
    for pattern, what in ((rb'ui: shutdown step audio\r?\n', 'no "Stopping audio" step'),
                          (rb'ui: shown \S*\+shutdown', 'no shutdown screen'),
                          (rb'ui: audio stopped 0\r?\n', 'the UI did not stop audiod'),
                          (rb'ui: shutdown step files\r?\n', 'no "Saving files" step after it'),
                          (rb'powerd: shutdown request\r?\n',
                           'the UI did not ask powerd to switch off after the steps'),
                          (rb'powerd: sync\r?\n', 'no "powerd: sync" after the request'),
                          (rb'power: off\r?\n', 'no "power: off" after the sync')):
        m = phone.wait(pattern, at, 20)
        if not m:
            failures.append(f'poweroff: {what}')
            return
        at = m.end()
        if b'shutdown request' in pattern:
            phone.shot('shutdown')  # the UI drew its last frame before asking
    emu.phone_sleep(phone.name, 3)
    crash = CRASH.search(phone.log(), start)
    if crash:
        failures.append(f'poweroff: {crash.group(0).decode()} during the switch-off')
    last = phone.trace()[-1]
    off = [t for t, ch, op, reg, val in last
           if ch == 'PMIC' and op == 'WRITE' and reg == PMIC_SUPPLY_ENABLE_1
           and val == SWITCH_OFF_SUPPLIES]
    uc = [t for t, ch, op, reg, val in last
          if ch == 'GPIO' and op == 'WRITE' and reg == PM_CHARGE_UC_REG and val == PM_CHARGE_UC_LOW]
    writes = [(t, val) for t, ch, op, reg, val in last
              if ch == 'PMIC' and op == 'WRITE' and reg == PMIC_POWER and val & POWEROFF]
    if not writes:
        failures.append('poweroff: no PMIC write of POWER with POWEROFF')
        return
    at, value = writes[-1]
    print(f'poweroff: SUPPLY_ENABLE_1 = 0x0D at {off[-1] if off else None}, PM_CHARGE_UC low at '
          f'{uc[-1] if uc else None}, POWER = 0x{value:02X} at {at:.3f} s (trace time)',
          flush=True)
    if not off or not uc or not off[-1] < uc[-1] < at:
        failures.append('poweroff: not SUPPLY_ENABLE_1 = 0x0D, PM_CHARGE_UC low, POWEROFF in order')
    if phone.board == 'el71':
        check_display_off(last, at, failures)
    phone.off_start, phone.off_at = len(phone.trace()) - 1, at
    # The last steps run unserved (power_last_steps()): within the stock's longest gap.
    served = max((t for t in phone.toggles(last) if t <= at), default=0)
    print(f'poweroff: last PM_WADOG toggle {at - served:.3f} s before the request', flush=True)
    if at - served > WINDOW_S[1]:
        failures.append(f'poweroff: PM_WADOG left alone for {at - served:.3f} s before the request')
    late = [t for t in phone.toggles(last) if t > at]
    # The emulator's PMIC acts on POWEROFF since pmb887x-emu ef6e5d9226: the phone is off, as on
    # the hardware. Older ones ignore it, and FW89's fallback toggles PM_WADOG until cut off.
    if not late and not emu_running(phone.name, 10):
        print('poweroff: the emulator switched off at the POWEROFF write', flush=True)
        phone.switched_off = True
        return
    gaps = [b - a for a, b in zip(late, late[1:])]
    print(f'poweroff: {len(late)} PM_WADOG toggles after the POWEROFF write' +
          (f', {min(gaps) * 1000:.1f}..{max(gaps) * 1000:.1f} ms apart' if gaps else ''),
          flush=True)
    if len(gaps) < 3 or min(gaps) < FORCE_OFF_S * 0.95 or max(gaps) > FORCE_OFF_S * 1.1:
        failures.append(f'poweroff: no PM_WADOG toggles every {FORCE_OFF_S * 1000} ms after the '
                        'POWEROFF write')


def saved_log(phone, file):
    """A file of /data's logs of the stopped phone, '' without it. Read through sieffs, which keeps a
    short append in pieces of 16 bytes."""
    m = re.search(rb'data: /data sieffs, (\d+) blocks of (\d+) KiB at (0x[0-9a-f]+)', phone.log())
    out = ROOT / 'build/run' / phone.name / file
    out.unlink(missing_ok=True)
    subprocess.run([fw89.build_mksieffs(), ROOT / 'build/run' / phone.name / 'flash.bin',
                    str(int(m[3], 16) - 0xA0000000), str(int(m[2]) * 1024), m[1].decode(),
                    fw89.DATA_LAYOUT[phone.board].upper(), 'FFS_0', '2048', 'get',
                    f'/fw89var/logs/{file}', out],
                   env={**os.environ, 'SIEFFSIMG_RO': '1'})
    return out.read_text(errors='replace') if out.exists() else ''


def check_hang(phone, failures):
    """The trace's time is the guest's: RTC reads by "fw89 time" mark it."""
    if not phone.command('time', rb'time: now=[^\r\n]*\r?\n'):
        failures.append('hang: no answer to "fw89 time"')
        return
    t0 = max(t for t, *_ in phone.trace()[-1])
    start = len(phone.log())
    if not phone.command('wdt-hang 1000', rb'wdt-hang: registered [^\r\n]*\r?\n'):
        failures.append('hang: no answer to wdt-hang')
        return
    m = phone.wait(rb'wdt: wdt-hang missed its heartbeat[^\r\n]*', start, 30)
    if not m:
        failures.append('hang: the console does not name the client that missed its heartbeat')
        return
    print(f'hang: {m.group(0).decode().strip()}', flush=True)
    toggles = phone.toggles(phone.trace()[-1])
    last = max(toggles) if toggles else t0
    deadline = emu.PhoneDeadline(phone.name, 120)
    now = t0
    off = False
    while now < last + WINDOW_S[1] + 1 and not deadline.expired():
        if not emu_running(phone.name):
            off = True
            break
        phone.command('time', rb'time: now=[^\r\n]*\r?\n')
        now = max(t for t, *_ in phone.trace()[-1])
        time.sleep(1)
    toggles = phone.toggles(phone.trace()[-1])
    after = [t for t in toggles if t > t0]
    print(f'hang: registered at about {t0:.3f} s, last toggle at {max(toggles):.3f} s, '
          f'trace runs to {now:.3f} s (trace time)', flush=True)
    if not off and now < max(toggles) + WINDOW_S[1]:
        failures.append('hang: the guest time did not run on long enough to see the stop')
    elif max(toggles) > t0 + 1.0 + CHECK_S + LEASE_S + 1.0 + 0.2:
        failures.append(f'hang: PM_WADOG kept toggling ({len(after)} toggles after the hang)')
    else:
        print(f'hang: {len(after)} PM_WADOG toggles after the hang began, then none', flush=True)
        if emu_running(phone.name, 10):
            failures.append('hang: the PMIC did not switch the phone off')
        else:
            print('hang: the PMIC switched the phone off', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance name (default: power-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--shots', default=str(ROOT / 'tmp/power-shots'), help='screenshot folder')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'power_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / a.board
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board])
    # The generated fixtures (fw89.py flash's default) and UI traces from the start.
    data = out / 'power-test-data'
    shutil.rmtree(data, ignore_errors=True)
    data.mkdir()
    (data / 'fw89var').mkdir()
    (data / 'fw89var' / 'fw89-test.cfg').write_text('trace=1\n')
    flash = out / 'flash-test-power.bin'
    audio_dir = data
    tracks = audio_dir / 'music/samples'
    run([sys.executable, ROOT / 'tools/samples/gen.py', '--out', tracks])
    (tracks / 'PROVENANCE').unlink()
    run([sys.executable, str(ROOT / 'tools/fw89.py'), 'flash', '--board', a.board,
         '--base', str(Path(base).resolve()), '--data-dir', data, '--out', flash])
    name = a.name or f'power-test-{a.board}'
    phone = Phone(name, a.board, Path(a.shots))
    failures = []
    start = EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--rw', '--serial',
                   '--trace-io', 'PMIC,GPIO,RTC,LCD0', '--trace-time']
    started = int(time.time())
    run(start)
    try:
        if phone.wait(rb'ui: shown home\+boot', 0, 120):
            phone.shot('boot')
        if not phone.wait(BOOTED, 0, 120):
            failures.append('FW89 did not start')
            raise StopIteration
        check_boot(phone, failures)
        boot = re.search(rb'pmic: id [^\r\n]*', phone.log())
        if boot:
            print(f'boot: {boot.group(0).decode().strip()}', flush=True)
        else:
            failures.append('boot: no "pmic: id ... last turn-off" line')
        check_info(phone, BATTERY_MV, failures)
        check_charger_setup(phone, failures)
        # The emulator seeds the RTC with the host's clock when it starts, then counts the
        # guest's virtual time, which falls behind the host's under load: any time from the
        # start to now is right.
        check_time(phone, (started, int(time.time())), 'start', failures, 3)
        target = int(time.time()) + 30 * 86400
        if phone.command(f'time set {target}', rb'time: set \d+ 0\r?\n') is None:
            failures.append('time set: failed')
        check_time(phone, target, 'set', failures, 3)
        set_at = time.time()
        since = reset(phone, failures, 'reset')
        if since is None:
            raise StopIteration
        # The RTC counts the guest's virtual time, slower than the host's: up to the host's
        # elapsed time from the set time, far from the host's own clock (30 days earlier).
        elapsed = int(time.time() - set_at)
        check_time(phone, target + elapsed // 2, 'after reset', failures, elapsed // 2 + 10)
        cnt = [t for start in phone.trace() for t, ch, op, addr, _ in start
               if ch == 'RTC' and op == 'WRITE' and addr == RTC_CNT]
        print(f'rtc: {len(cnt)} writes of CNT in two starts', flush=True)
        if len(cnt) != 1:
            failures.append(f'rtc: CNT written {len(cnt)} times, expected once (time set)')
        check_poweroff(phone, since, failures)
        if phone.switched_off:
            # Switched on again: a new start of the same flash.
            emu_ok('stop', name)
            run(start)
            if not phone.wait(BOOTED, 0, 120):
                failures.append('second start: FW89 did not start again after the switch-off')
                raise StopIteration
        elif reset(phone, failures, 'second reset') is None:
            raise StopIteration
        check_hang(phone, failures)
        check_window(phone, failures)
        # The report is in the EXIT log: the next start copies it to /data and names it in the log.
        emu_ok('stop', name)
        kept = phone.dir.with_name(f'{name}-kept.bin')
        shutil.copyfile(phone.dir / 'flash.bin', kept)
        run([kept if x == flash else x for x in start])
        kept.unlink()
        if not phone.wait(BOOTED, 0, 120) or not phone.wait(COPIED, 0, 60):
            failures.append('hang: the next start did not copy the report')
            raise StopIteration
        if phone.command('logs flush', rb'logs: flush[^\r\n]*\r?\n') is None:
            failures.append('hang: no answer to "fw89 logs flush"')
        emu_ok('stop', name)
        copied = COPIED.search(phone.log())
        if copied.group(0) not in saved_log(phone, 'dmesg.log').encode():
            failures.append('hang: dmesg.log does not name the crash report')
        if 'wdt-hang missed its heartbeat' not in saved_log(phone, copied.group(1).decode()):
            failures.append('hang: the crash report does not name the client')
        else:
            print(f'hang: the reason is in {copied.group(1).decode()}', flush=True)
    except StopIteration:
        pass
    finally:
        emu_ok('stop', name)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: power-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
