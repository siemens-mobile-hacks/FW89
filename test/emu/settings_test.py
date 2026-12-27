#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Settings and About in the emulator (doc/ui/README.md, "Settings").

One instance per board, FW89's debug image on the user's fullflash, with the serial console, the
PMIC trace and the audio captured as WAV:
  1. `fw89 sys` gives every phone setting at its default.
  2. test/ui/settings.walk: every Settings and About screen against
     test/emu/<board>/goldens/settings-*.png; it ends with Reset settings.
  3. Persistence: a key script changes every setting through the screens; `fw89 sys` reads them
     back; the emulator restarts (monitor system_reset, which keeps the flash) and they hold.
  4. Effects: the brightness is LIGHT_PWM1 in the PMIC trace (after the change and after the
     restart); the language is the screenshot settings-restart-ru after the restart; the volume
     is the RMS of confirm beeps (`fw89 audio beep 1`, its 1320 Hz part, inside the S75 stock
     graph's passband) in the WAV: lower after the change, the same after the restart. The S75's
     capture doesn't follow the loudspeaker gain
     (doc/emu-gaps/2026-12-07-s75-loudspeaker-gain-not-captured.md): its levels, and the S68's,
     are printed, not judged.
  5. `fw89 sys reset`: every setting but the time zone back at its default, the beep level and LIGHT_PWM1 as at
     the start; after another restart still so.
The instance is always stopped. Screenshots: build/run/<name>/settings-*.png.

  test/emu/settings_test.py --board el71|s75|s68 [--name N] [--no-build] [--update-goldens]
"""
import argparse
import os
import re
import sys
import time
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import data_image  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import audio  # noqa: E402
from uidemo import (EMU, FW89IMG, ROOT, Phone, boot_screen_gone, emu_ok, run,  # noqa: E402
                    wait_registered, walk)
import emu  # noqa: E402

TRACE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[(\w+)\]\s+(READ|WRITE)\[\d\]\s+([0-9A-Fa-f]+):\s+'
                   r'([0-9A-Fa-f]+)')
LIGHT_PWM1 = 0x12  # doc/hw/display.md
PWM = [0, 8, 16, 28, 40, 64]  # backlight levels 0-5 (platform/display)
BOOTED = re.compile(rb'fw89_main: bus OK\r?\n')
CFG = 'test-cfg noanim=1 hold=1 clock=14:41 date=2026-12-06 theme=dark build=fixed'
STATUS = 'ui-status batt=76 card=1 play=none charging=0 locked=0'

DEFAULTS = {'language': '0', 'time_region': '0', 'clock_24h': '1', 'timezone_min': '0', 'volume': '9',
            'key_tones': '8', 'eq': '0', 'pause_on_unplug': '1', 'brightness': '5',
            'backlight_s': '30', 'autolock_s': '0', 'legacy_cp1251': '0', 'key_clicks': '0',
            'slider_lock': '1', 'cpu_widget': '0', 'cpu_max_mhz': '208', 'ram_widget': '0', 'menu_3x3': '0',
            'battery_percent': '2',
            't9': '0', 't9_learn': '1', 'slider_sounds': '0'}
CHANGED = {'language': '1', 'clock_24h': '0', 'timezone_min': '180', 'volume': '4',
           'key_tones': '10', 'eq': '1', 'pause_on_unplug': '0', 'brightness': '3',
           'backlight_s': '120', 'autolock_s': '120', 'legacy_cp1251': '1', 'key_clicks': '1',
           'slider_lock': '2', 'cpu_widget': '0', 'cpu_max_mhz': '104', 'ram_widget': '1', 'menu_3x3': '1',
           'battery_percent': '1',
           't9': '1', 't9_learn': '0', 'slider_sounds': '1'}

# The bottom right tile opens Settings.
OPEN_SETTINGS = ['center', 'hash']
# From the home screen to every change of CHANGED, through the screens (rows as in
# apps/settings; Up and Down skip section rows). Settings comes back on the screen the walk left it
# on (D20 amended 2026-12-11). The main menu keeps Settings selected.
SCRIPT_OPEN_SOUND = ['center', 'center', '1']  # Menu remembers Settings, 1 selects Sound.
SCRIPT_SOUND = ['down'] * 5 + [  # past Profile, the tones and their vibration
                'left', 'left', 'left', 'left', 'left',  # Media 9 -> 4
                'down', 'right', 'right',  # Tones 8 -> 10
                'down', 'center',  # Key clicks on
                'down', 'center', 'down', 'center', 'soft_right',  # Equalizer: Bass
                'down', 'center',  # Pause on unplug off
                'soft_right']
SCRIPT_DISPLAY = ['down', 'center', 'left', 'left', 'down', 'center', 'down', 'down', 'center',
                  'soft_right', 'down', 'down', 'center',  # Status bar
                  'down', 'center',  # Free RAM
                  'down', 'center', 'up', 'center', 'soft_right',  # Battery %: beside the icon
                  'soft_right', 'down', 'center', 'soft_right']  # 3×3 menu
TOGGLE_RAM = ['down', 'center', 'down', 'down', 'down', 'center', 'down', 'center',
              'soft_right', 'soft_right', 'up']
SCRIPT_TIME = ['down', 'center', 'down', 'down', 'down', 'center', 'down'] + \
    ['right'] * 6 + ['soft_right']
SCRIPT_KEYPAD = ['down', 'down', 'center', 'down', 'down', 'down', 'center']  # Never -> 2 min
SCRIPT_SLIDER = ['down'] * 4 + ['center', 'down', 'center']  # Always lock, the sounds on
SCRIPT_CPU = ['soft_right', 'down', 'down', 'down', 'down', 'center', 'down', 'center']  # 208 -> 104 MHz
# Language last, from Processor: Windows-1251, then Русский (every screen is built again).
SCRIPT_LANGUAGE = ['soft_right', 'up', 'up', 'up', 'up', 'up', 'center', 'down', 'down', 'down',
                   'center', 'down', 'center', 'down', 'center',  # T9 on, learning off
                   'up', 'up', 'up', 'up', 'center', 'soft_right', 'soft_right']


def sys_values(phone, failures, label):
    """`fw89 sys`: {name: value} ("-" for none), or None."""
    start = phone.size()
    if not emu_ok('serial', phone.name, '--send', r'fw89 sys\r', '--expect',
                  r'sys: (OK|FAIL)[^\r\n]*\r?\n', '--timeout', 30):
        failures.append(f'{label}: no answer to "fw89 sys"')
        return None
    text = phone.log.read_bytes()[start:].decode(errors='replace')
    m = re.search(r'sys:((?: \w+=-?[\d-]+)+)\r?\n', text)
    if not m:
        failures.append(f'{label}: no values from "fw89 sys"')
        return None
    values = dict(kv.split('=') for kv in m.group(1).split())
    print(f'{label}: {m.group(0).strip()}', flush=True)
    return values


def check_values(phone, want, failures, label, slider):
    got = sys_values(phone, failures, label)
    if got is None:
        return
    want = dict(want, switcher_list=str(int(phone.board != 'el71')))
    if not slider:
        want['slider_lock'] = want['slider_sounds'] = '-'
    for k, v in want.items():
        if got.get(k) != v:
            failures.append(f'{label}: {k}={got.get(k)}, expected {v}')


def pwm_writes(rundir):
    """LIGHT_PWM1 values written in the trace, per start (CPU Reset splits them)."""
    p = rundir / 'trace.log'
    starts = [[]]
    for line in p.read_text(errors='replace').splitlines() if p.exists() else []:
        if line.startswith('CPU Reset') and starts[-1]:
            starts.append([])
        m = TRACE.match(line)
        if m and m.group(2) == 'PMIC' and m.group(3) == 'WRITE' and \
                int(m.group(4), 16) == LIGHT_PWM1:
            starts[-1].append(int(m.group(5), 16))
    return starts


def check_pwm(rundir, level, failures, label):
    starts = pwm_writes(rundir)
    last = starts[-1][-1] if starts[-1] else None
    print(f'{label}: LIGHT_PWM1 last {last} (brightness {level}: {PWM[level]}), '
          f'{len(starts)} start(s)', flush=True)
    if last != PWM[level]:
        failures.append(f'{label}: LIGHT_PWM1 {last}, expected {PWM[level]} (brightness {level})')


def wav_size(wav):
    return wav.stat().st_size if wav.exists() else 0


def beep_db(phone, rundir, failures, label):
    """The level of three confirm beeps: the loudest 20 ms of their 1320 Hz part, in dBFS."""
    wav = rundir / 'audio.wav'
    # The emulator appends only while playing. The previous sample can be the
    # loudest part of the last test even if the phone has been quiet for minutes.
    first = len(audio.read_wav(wav)[1]) if wav_size(wav) > 44 else 0
    for _ in range(3):
        if phone.console(['audio', 'beep', '1']):
            failures.append(f'{label}: "fw89 audio beep 1" failed')
            return None
        time.sleep(0.4)
    # The capture grows only while the DSP plays: wait until it stops growing.
    size, still = wav_size(wav), emu.PhoneClock(phone.name)
    deadline = emu.PhoneDeadline(phone.name, 30)
    while not deadline.expired() and still.elapsed() < 2:
        time.sleep(0.2)
        if wav_size(wav) != size:
            size, still = wav_size(wav), emu.PhoneClock(phone.name)
    rate, x = audio.read_wav(wav)
    y = audio.mono(x)[first:]
    if len(y) < rate // 10:
        failures.append(f'{label}: no audio in the capture after the beeps')
        return None
    spec = np.fft.rfft(y)
    f = np.fft.rfftfreq(len(y), 1 / rate)
    spec[(f < 1200) | (f > 1440)] = 0
    band = np.fft.irfft(spec, len(y))
    n = rate // 50
    w = band[:len(band) // n * n].reshape(-1, n)
    db = audio.to_db(np.sqrt(np.mean(np.square(w), axis=1)).max())
    print(f'{label}: confirm beep {db:.1f} dBFS', flush=True)
    return db


def keys(phone, specs, failures, label):
    for k in specs:
        err = phone.key(k)
        if err:
            failures.append(f'{label}: {err}')
            return False
    return True


def setup_ui(phone, failures, label):
    phone.traced = False
    for cmd in (CFG.replace('test-cfg ', 'test-cfg trace=1 '), STATUS):
        err = phone.command(cmd)
        if err:
            failures.append(f'{label}: {err}')
            return False
    phone.traced = True
    return True


def restart(phone, failures, label):
    start = phone.size()
    emu_ok('mon', phone.name, 'system_reset')
    if not phone.wait(BOOTED, start, 120):
        failures.append(f'{label}: FW89 did not start again')
        return False
    log = phone.log.read_bytes()[start:]
    if b'input: END held at start' in log and not phone.wait(
            re.compile(rb'input: END released\r?\n'), start, timeout=60):
        failures.append(f'{label}: no "input: END released"')
        return False
    phone.releases = 0
    phone.path = None
    if not boot_screen_gone(phone.name):
        failures.append(f'{label}: the boot screen stayed up, or "Battery low" came up')
        return False
    return setup_ui(phone, failures, label)


def shot(phone, a, rundir, name, failures):
    out = rundir / f'settings-{name}.png'
    golden = ROOT / 'test/emu' / a.board / 'goldens' / out.name
    if err := wait_registered(phone.name):
        failures.append(f'{out.name}: {err}')
    elif a.update_goldens:
        if emu_ok('shot', phone.name, out):
            golden.write_bytes(out.read_bytes())
        else:
            failures.append(f'screenshot {out.name} failed')
    elif not emu_ok('shot', phone.name, out, '--compare', golden,
                    '--diff', out.with_name(out.stem + '-diff.png')):
        failures.append(f'{out.name} differs from {golden.relative_to(ROOT)}')


def check(a, base):
    failures = []
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    flash = out / 'flash-test-settings.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base', base,
         '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.settled_args(a.board, out / 'gen/flashmap.json', out / 'data-test-settings.img'))
    data_image.install_default_packages(a.board, flash, out / 'gen/flashmap.json')
    name = a.name or f'settings-{a.board}'
    rundir = ROOT / 'build/run' / name
    slider = a.board == 'el71'
    # doc/emu-gaps/2026-12-07-s75-loudspeaker-gain-not-captured.md
    levels_judged = a.board not in ('s75', 's68')
    # About shows the IMEI: the emulator's default test identity, never a sidecar's.
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
               '--wav', '--trace-io', 'PMIC', '--trace-time',
               '--siemens-imei', '490154203237518', '--siemens-esn', '12345678'])
    try:
        phone = Phone(name, a.board)
        if not phone.wait(BOOTED, 0, 90):
            return ['no "fw89_main: bus OK"']
        if b'input: END held at start' in phone.log.read_bytes() and not phone.wait(
                re.compile(rb'input: END released\r?\n'), 0, timeout=60):
            return ['no "input: END released"']
        if not boot_screen_gone(name):
            return ['the boot screen stayed up, or "Battery low" came up']
        check_values(phone, DEFAULTS, failures, 'defaults', slider)
        walk(phone, a, rundir, failures, ROOT / 'test/ui/settings.walk')
        check_values(phone, DEFAULTS, failures, 'after the walk', slider)
        level_default = beep_db(phone, rundir, failures, 'default volume')

        if not setup_ui(phone, failures, 'script') or not keys(
                phone, SCRIPT_OPEN_SOUND, failures, 'script'):
            return failures
        if phone.path != 'settings/sound':
            failures.append(f'script: front is {phone.path}, expected settings/sound')
            return failures
        if not keys(phone, SCRIPT_SOUND + SCRIPT_DISPLAY, failures, 'script'):
            return failures
        check_pwm(rundir, 3, failures, 'brightness 3')
        script = SCRIPT_TIME + SCRIPT_KEYPAD + (SCRIPT_SLIDER if slider else []) + \
            SCRIPT_CPU + SCRIPT_LANGUAGE
        if not keys(phone, script, failures, 'script'):
            return failures
        check_values(phone, CHANGED, failures, 'changed', slider)
        level_changed = beep_db(phone, rundir, failures, 'volume 4')

        if restart(phone, failures, 'restart'):
            check_values(phone, CHANGED, failures, 'after restart', slider)
            check_pwm(rundir, 3, failures, 'after restart')
            level_kept = beep_db(phone, rundir, failures, 'volume 4 after restart')
            if keys(phone, OPEN_SETTINGS, failures, 'restart') and phone.path != \
                    'settings/settings':
                failures.append(f'restart: front is {phone.path}, expected settings/settings')
            # Hide the live heap value for the fixed screenshot, then test reset from on.
            keys(phone, TOGGLE_RAM, failures, 'hide RAM')
            check_values(phone, dict(CHANGED, ram_widget='0'), failures, 'RAM hidden', slider)
            shot(phone, a, rundir, 'restart-ru', failures)
            keys(phone, TOGGLE_RAM, failures, 'restore RAM')
            check_values(phone, CHANGED, failures, 'RAM restored', slider)
            keys(phone, ['end'], failures, 'restart')
            if levels_judged and None not in (level_default, level_changed, level_kept):
                if level_changed > level_default - 6:
                    failures.append(f'volume: {level_changed:.1f} dBFS at 4 vs '
                                    f'{level_default:.1f} at 9, want at least 6 dB lower')
                if abs(level_kept - level_changed) > 1.5:
                    failures.append(f'volume: {level_kept:.1f} dBFS after the restart vs '
                                    f'{level_changed:.1f} before (+-1.5 dB)')

        start = phone.size()
        if not emu_ok('serial', name, '--send', r'fw89 sys reset\r', '--expect',
                      r'sys: (OK|FAIL)[^\r\n]*\r?\n', '--timeout', 30) or \
                b'sys: OK' not in phone.log.read_bytes()[start:]:
            failures.append('reset: "fw89 sys reset" failed')
        after = dict(DEFAULTS, timezone_min=CHANGED['timezone_min'])  # the time stays
        check_values(phone, after, failures, 'reset', slider)
        check_pwm(rundir, 5, failures, 'reset')
        level_reset = beep_db(phone, rundir, failures, 'volume after reset')
        if levels_judged and None not in (level_default, level_reset) and \
                abs(level_reset - level_default) > 1.5:
            failures.append(f'reset: beep {level_reset:.1f} dBFS vs {level_default:.1f} '
                            'at the start (+-1.5 dB)')
        if restart(phone, failures, 'restart after reset'):
            check_values(phone, after, failures, 'reset after restart', slider)
            check_pwm(rundir, 5, failures, 'reset after restart')
    finally:
        emu_ok('stop', name)
    for line in phone.log.read_text(errors='replace').splitlines():
        if line.startswith('ui: FAIL') or line.startswith('fw89_main: ui -'):
            failures.append(line.strip())
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 's68'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: settings-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the screenshots to the goldens instead of comparing')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'settings_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: settings')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
