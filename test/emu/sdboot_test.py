#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Memory-card boot (S75, EL71): FW89 started from a running stock must find VBOOST off before it
touches the pins that VBOOST's other loads hang on (S75: doc/hw/w2182.md fact 50; EL71:
doc/hw/board-el71.md fact 63).

The flash is a stock S75 v47 or EL71 v45 with the card-boot patch applied (FW89-hw vkp/NOTES.md);
the card holds the RAM-boot payload as fw89.img. The patch runs when the stock creates its startup
CSM, just after the stock has lit the backlight (boost on), then hands over to FW89. Over the PMIC
and GPIO trace:

- the boost was on before the hand-over (otherwise the order isn't exercised); S75: the stock
  powered the W2182 and released its reset before it first enabled the boost;
- no write to a guarded pin while the boost is on. S75: the W2182's power pins DIF_RESET (GPIO 89),
  MM_EN (112) and CIF_PD (113). EL71: the switches of the other loads on VBOOST, LIGHT_PWM3 (17),
  LED_FL_EN (63) and LED_FL_TRIG (112); none of these is ever driven high;
- every such write after the first boost-on comes after a LIGHT_CONTROL read with EXTBOOST_EN
  clear, made after the last LIGHT_CONTROL write;
- FW89 started (its banner and `fw89_main: ui`). S75: it never enabled the boost (no W2182 here).
  EL71: it enabled the boost (its backlight) only after it had written every guarded pin;
- FW89's console runs at 115200 baud from its banner's first byte: the rate computed from the
  traced CGU (FPI1) and USART0 dividers at that byte, and autobaud detection, which the stock
  leaves on and the emulator doesn't model (on the phone it garbled the console until the host
  happened to send "at", FW89-hw s75-card.log), switched off before it;
- the patch itself switched the boost off while the stock still ran: LIGHT_CONTROL written with
  EXTBOOST_EN clear at least 20 ms (VBOOST's drain, as FW89 waits) before the patch's first clock
  change (a CGU write from the patch's code), the backlight and keypad light (LIGHT_PWM1, PWM2)
  last written 0 before that change, and the boost never enabled again before FW89's banner. The
  jump to FW89 comes after that clock change, so the lights are off at the jump too.

`--card sdhc` puts fw89.img on a 4 GiB FAT32 card image instead of the directory card, which the
emulator presents as SDHC: with Evgr's patch 10541 in the flash this is the owner's card, where
reads of more than 127 blocks went wrong (doc/hw/boot-handover.md fact 36), and both image checks
must pass.

With `--card nofile` (a card without fw89.img) or `--card none` the stock must start as usual:
no CGU write from the patch's code, the stock's backlight on, its own time-out later, and a key
press (`1`, which only the idle screen answers, with the dialler) lighting it again. The last
screenshot is kept as build/run/NAME/fallback.png.

Usage: sdboot_test.py [--board s75|el71] --flash PATCHED [--payload BIN] [--name NAME]
                      [--card fw89|sdhc|nofile|none]
(--board defaults to s75; --flash to $FW89_FULLFLASH_S75_SDBOOT or $FW89_FULLFLASH_EL71_SDBOOT; the
payload to build/BOARD-ram-debug/fw89-BOARD.bin, built by `ramboot_test.py --board BOARD --payload
fw89`.)
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]

PMIC = re.compile(r'^\[\s*([0-9.]+)\]\s+\[PMIC\] +(WRITE|READ)\[1\] ([0-9A-F]{2}): ([0-9A-F]{2})')
GPIO_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[GPIO\] WRITE\[4\] [0-9A-F]+: ([0-9A-F]+) '
                        r'\(GPIO_PIN(\d+)_')
IO_PC = re.compile(r'^\[\s*([0-9.]+)\]\s+\[(\w+)\] +(WRITE|READ)\[\d\] .*\(PC: ([0-9A-F]+),')
LIGHT_CONTROL, LIGHT_PWM1, LIGHT_PWM2, LED2 = 0x14, 0x12, 0x13, 0x04
PIN_DATA_HIGH = 0x200
# Where the card-boot patch runs (FW89-hw vkp/NOTES.md): its code in flash, WORK at the top of
# SDRAM, stage3 in SRAM. FW89 later runs code in SRAM too, but only after stage3's clock writes.
PATCH_RAM = ((0xA8FF0000, 0xA9000000), (0x00080000, 0x00098000))
BOARDS = {
    's75': {
        'device': 'siemens-s75', 'patch_code': (0xA1500000, 0xA1600000),
        'pins': {89: 'DIF_RESET', 112: 'MM_EN', 113: 'CIF_PD'},
        'w2182': True,
    },
    'el71': {
        'device': 'siemens-el71', 'patch_code': (0xA1400000, 0xA1500000),
        'pins': {17: 'LIGHT_PWM3', 63: 'LED_FL_EN', 112: 'LED_FL_TRIG'},
        'w2182': False,
    },
}
DRAIN_S = 0.020
IO_WRITE = re.compile(r'^\[\s*([0-9.]+)\]\s+\[(CGU|USART0)\] WRITE\[4\] [0-9A-F]+: ([0-9A-F]+) '
                      r'\((\w+)\)')
CONSOLE_BAUD = 115200
OSC_HZ = 26000000
TIMEOUT_S = 240
FALLBACK_TIMEOUT_S = 120
FALLBACK_KEY = '1'


def in_ranges(pc, ranges):
    return any(lo <= pc < hi for lo, hi in ranges)


def pwm_writes(lines):
    """(time, register, value) of every LIGHT_PWM1/PWM2 write."""
    out = []
    for line in lines:
        m = PMIC.match(line)
        if m and m.group(2) == 'WRITE' and int(m.group(3), 16) in (LIGHT_PWM1, LIGHT_PWM2):
            out.append((m.group(1), int(m.group(3), 16), int(m.group(4), 16)))
    return out


def check_patch_order(control_writes, pwms, first_clock, banner):
    """The patch's own light-off: the last LIGHT_CONTROL write before its first clock change has
    the boost off, the last PWM1 and PWM2 writes before it are 0, and no boost-on follows until
    FW89's banner (banner None: never)."""
    if first_clock is None:
        return ['no CGU write from the patch\'s code: the hand-over isn\'t traced'], []
    before = [(t, v) for t, v in control_writes if float(t) < float(first_clock)]
    if not before or before[-1][1] & LED2:
        return [f'the boost is on at the patch\'s first clock change ({first_clock} s)'], []
    off_t = before[-1][0]
    problems = []
    gap = float(first_clock) - float(off_t)
    if gap < DRAIN_S:
        problems.append(f'boost off at {off_t} s, only {gap * 1000:.1f} ms before the patch\'s '
                        f'first clock change ({first_clock} s)')
    for t, v in control_writes:
        if float(t) > float(off_t) and v & LED2 and (banner is None or float(t) < banner):
            problems.append(f'boost enabled again at {t} s after the patch switched it off')
    last = {}
    for t, reg, v in pwms:
        if float(t) < float(first_clock):
            last[reg] = (t, v)
    for reg, name in ((LIGHT_PWM1, 'PWM1 (backlight)'), (LIGHT_PWM2, 'PWM2 (keypad light)')):
        if reg not in last or last[reg][1]:
            problems.append(f'{name} not 0 at the patch\'s first clock change ({first_clock} s): '
                            f'last write {last.get(reg)}')
    pwm_t = max((float(t) for t, _ in last.values()), default=0.0)
    note = (f'patch: boost off at {off_t} s, PWM1 and PWM2 0 by {pwm_t:.4f} s, first clock change '
            f'at {first_clock} s ({gap * 1000:.1f} ms after the boost-off)')
    return problems, [note]


def first_patch_clock(lines, b):
    ranges = (b['patch_code'],) + PATCH_RAM
    for line in lines:
        m = IO_PC.match(line)
        if (m and m.group(2) == 'CGU' and m.group(3) == 'WRITE'
                and in_ranges(int(m.group(4), 16), ranges)):
            return m.group(1)
    return None


def fpi1_hz(con1, osc):
    """bsp lib/cpu.c cpu_get_fpi1_freq() over the traced CGU_CON1 and CGU_OSC."""
    sel = con1 & 3
    if sel == 0:
        return OSC_HZ
    if sel == 1:
        return 32768
    if sel == 2:
        ndiv, mdiv = (osc >> 16) & 0x3F, (osc >> 24) & 0xF
        pll = OSC_HZ // (mdiv + 1) * (ndiv + 1) if osc & 0x100 else OSC_HZ
        return (pll // 2) >> ((con1 >> 4) & 3)
    return 0


def check_console(lines, first_clock):
    """The console's rate and autobaud state at FW89's banner (the first "FW89" sent after the
    patch's first clock change), and the banner's time."""
    if first_clock is None:
        return [], [], None
    state = {'CGU_CON1': 0, 'CGU_OSC': 0, 'USART0_BG': 0, 'USART0_FDV': 0, 'USART0_CON': 0}
    autobaud = False
    recent = []
    for line in lines:
        m = IO_WRITE.match(line)
        if not m:
            continue
        t, value, reg = float(m.group(1)), int(m.group(3), 16), m.group(4)
        if reg in state:
            state[reg] = value
        elif reg == 'USART0_WHBABCON':
            autobaud = (autobaud or bool(value & 2)) and not value & 1
        elif reg == 'USART0_TXB' and t > float(first_clock):
            recent = (recent + [value])[-4:]
            if bytes(recent) == b'FW89':
                fdv = state['USART0_FDV'] if state['USART0_CON'] & 0x800 and state['USART0_FDV'] else 512
                fpi1 = fpi1_hz(state['CGU_CON1'], state['CGU_OSC'])
                baud = fpi1 / 16 * fdv / 512 / ((state['USART0_BG'] & 0x1FFF) + 1)
                problems = []
                if autobaud:
                    problems.append(f'autobaud detection still on at the banner ({t} s)')
                if abs(baud - CONSOLE_BAUD) > CONSOLE_BAUD * 0.02:
                    problems.append(f'console at {baud:.0f} baud at the banner ({t} s), not '
                                    f'{CONSOLE_BAUD}')
                note = (f'console at the banner ({t} s): {baud:.0f} baud (FPI1 {fpi1 / 1e6:g} '
                        f'MHz, BG {state["USART0_BG"]:#x}, FDV {state["USART0_FDV"]:#x}), '
                        f'autobaud {"on" if autobaud else "off"}')
                return problems, [note], t
    return ['no "FW89" sent on USART0 after the patch\'s clock change'], [], None


def stock_autobaud(lines, first_clock):
    """Whether the stock left USART0's autobaud detection on at the hand-over (a note only)."""
    on, at = False, None
    for line in lines:
        m = IO_WRITE.match(line)
        if not m or (first_clock is not None and float(m.group(1)) >= float(first_clock)):
            continue
        if m.group(4) == 'USART0_WHBABCON':
            value = int(m.group(3), 16)
            on = (on or bool(value & 2)) and not value & 1
            at = m.group(1)
    return f'stock: autobaud {"on" if on else "off"} at the hand-over (last WHBABCON write {at} s)'


def stock_w2182_before_boost(lines):
    """The stock's W2182 power-up (MM_EN high, then DIF_RESET high) before its first boost-on."""
    up = released = None
    for line in lines:
        m = GPIO_WRITE.match(line)
        if m and up is None and int(m.group(3)) == 112 and int(m.group(2), 16) & PIN_DATA_HIGH:
            up = m.group(1)
        if (m and up is not None and released is None and int(m.group(3)) == 89
                and int(m.group(2), 16) & PIN_DATA_HIGH):
            released = m.group(1)
        m = PMIC.match(line)
        if (m and m.group(2) == 'WRITE' and int(m.group(3), 16) == LIGHT_CONTROL
                and int(m.group(4), 16) & LED2):
            if released is None:
                return [f'the stock enabled the boost at {m.group(1)} s before it had powered '
                        f'the W2182 and released its reset'], []
            return [], [f'stock W2182: MM_EN high at {up} s, reset released at {released} s, '
                        f'boost on at {m.group(1)} s']
    return [], []


def check(lines, b):
    """Returns (problems, notes) for a PMIC+GPIO+CGU+USART0 trace of board b."""
    problems, notes = stock_w2182_before_boost(lines) if b['w2182'] else ([], [])
    pins = b['pins']
    boost, ever_on, confirmed, first_after = False, None, True, None
    control_writes = []
    first_clock = first_patch_clock(lines, b)
    console, console_notes, banner = check_console(lines, first_clock)
    after_clock = set()
    for line in lines:
        m = PMIC.match(line)
        if m and int(m.group(3), 16) == LIGHT_CONTROL:
            t, value = m.group(1), int(m.group(4), 16)
            if m.group(2) == 'WRITE':
                control_writes.append((t, value))
                boost = bool(value & LED2)
                if boost and first_after is not None:
                    if b['w2182']:
                        problems.append(f'boost enabled at {t} s after the hand-over (no W2182 '
                                        f'here)')
                    elif after_clock != set(pins):
                        problems.append(f'FW89 enabled the boost at {t} s before it had written '
                                        f'{sorted(set(pins) - after_clock)}')
                confirmed = False
                if boost and ever_on is None:
                    ever_on = t
            elif not value & LED2:
                confirmed = True
            continue
        m = GPIO_WRITE.match(line)
        if m and int(m.group(3)) in pins:
            t, pin, value = m.group(1), int(m.group(3)), int(m.group(2), 16)
            if not b['w2182'] and value & PIN_DATA_HIGH:
                problems.append(f'{pins[pin]} (GPIO {pin}) driven high at {t} s')
            if (ever_on is not None and first_clock is not None
                    and float(t) > float(first_clock)):
                after_clock.add(pin)
            if ever_on is not None and first_after is None:
                first_after = t
            if boost:
                problems.append(f'{pins[pin]} (GPIO {pin}) written at {t} s with the boost on')
            elif ever_on is not None:
                if not confirmed:
                    problems.append(f'{pins[pin]} (GPIO {pin}) written at {t} s without a '
                                    f'LIGHT_CONTROL read-back showing the boost off')
    if ever_on is None:
        problems.append('the stock never enabled the boost: the order is not exercised')
    else:
        what = 'W2182 power-pin' if b['w2182'] else 'guarded-pin'
        notes.append(f'stock boost on at {ever_on} s; first {what} write after it at '
                     f'{first_after} s')
        if first_after is None:
            problems.append(f'FW89 never touched the {what}s after the hand-over')
        found, more = check_patch_order(control_writes, pwm_writes(lines), first_clock,
                                        None if b['w2182'] else banner)
        problems += found
        notes += more
        if not b['w2182']:
            fw89_on = [t for t, v in control_writes
                       if v & LED2 and banner is not None and float(t) > banner]
            notes.append(f'FW89: guarded pins written {sorted(after_clock)}, boost on at '
                         f'{fw89_on[0] if fw89_on else None} s')
    notes.append(stock_autobaud(lines, first_clock))
    return problems + console, notes + console_notes


def light_events(lines):
    """(time, 'on'/'off') for every LIGHT_CONTROL write that changes EXTBOOST_EN, and the PWM1
    writes as (time, 'pwm', level)."""
    out, boost = [], False
    for line in lines:
        m = PMIC.match(line)
        if not m or m.group(2) != 'WRITE':
            continue
        reg, value = int(m.group(3), 16), int(m.group(4), 16)
        if reg == LIGHT_CONTROL and bool(value & LED2) != boost:
            boost = bool(value & LED2)
            out.append((float(m.group(1)), 'on' if boost else 'off', value))
        elif reg == LIGHT_PWM1:
            out.append((float(m.group(1)), 'pwm', value))
    return out


def check_fallback(lines, pressed_at, b):
    """Stock start without the take-over: the backlight on, the stock's own time-out (a fade of
    PWM1 down to 0, then the boost off), and on again after the key press."""
    problems, notes = [], []
    clock = first_patch_clock(lines, b)
    if clock is not None:
        problems.append(f'the patch changed a clock at {clock} s without fw89.img')
    ev = light_events(lines)
    ons = [t for t, k, _ in ev if k == 'on']
    offs = [t for t, k, _ in ev if k == 'off']
    if not ons:
        return problems + ['the stock never lit the backlight'], notes
    if not offs:
        return problems + ['no backlight time-out seen'], notes
    off_t = offs[0]
    steps = [v for t, k, v in ev if k == 'pwm' and off_t - 2 <= t <= off_t]
    if len(steps) < 4 or any(b > a for a, b in zip(steps, steps[1:])):
        problems.append(f'the boost went off at {off_t:.3f} s without the stock\'s fade '
                        f'(PWM1 {[hex(v) for v in steps]})')
    again = [t for t in ons if t > off_t]
    if pressed_at is None:
        problems.append('the key was not pressed')
    elif not again:
        problems.append(f'the backlight stayed off after the key press at {pressed_at:.3f} s')
    else:
        notes.append(f'stock: backlight on at {ons[0]:.3f} s, its time-out (fade of {len(steps)} '
                     f'steps) off at {off_t:.3f} s, on again at {again[0]:.3f} s after the key')
    return problems, notes


def read_lines(path):
    return path.read_text(errors='replace').splitlines() if path.exists() else []


def trace_now(lines):
    for line in reversed(lines):
        m = re.match(r'^\[\s*([0-9.]+)\]', line)
        if m:
            return float(m.group(1))
    return 0.0


def run_fallback(a, rundir):
    trace = rundir / 'trace.log'
    end = emu.PhoneDeadline(a.name, FALLBACK_TIMEOUT_S)
    pressed_at = None
    while not end.expired():
        lines = read_lines(trace)
        ev = light_events(lines)
        offs = [t for t, k, _ in ev if k == 'off']
        if pressed_at is None and offs:
            pressed_at = trace_now(lines)
            subprocess.run(EMU + ['key', a.name, FALLBACK_KEY], cwd=ROOT, check=True)
        if pressed_at is not None and any(k == 'on' and t > offs[0] for t, k, _ in ev):
            break
        emu.phone_sleep(a.name, 2)
    emu.phone_sleep(a.name, 2)
    subprocess.run(EMU + ['shot', a.name, str(rundir / 'fallback.png')], cwd=ROOT)
    return check_fallback(read_lines(trace), pressed_at, BOARDS[a.board])


def run_takeover(a, rundir):
    serial = rundir / 'serial.log'
    end = emu.PhoneDeadline(a.name, TIMEOUT_S)
    text = ''
    while not end.expired():
        text = serial.read_text(errors='replace') if serial.exists() else ''
        if 'fw89_main: ui' in text or re.search(r'imgcheck: [ab] stopped', text):
            break
        emu.phone_sleep(a.name, 2)
    problems = []
    if not re.search(rf'FW89 [0-9a-f]{{8}}(-dirty)? board={a.board} ', text):
        problems.append('no FW89 banner: the card boot didn\'t hand over')
    if 'fw89_main: ui' not in text:
        problems.append(f'no "fw89_main: ui" line within {TIMEOUT_S} s')
    # The page CRCs of the image the patch loaded and moved (doc/ramboot.md "Image check").
    for which, mhz in (('a', 26), ('b', 208)):
        if not re.search(rf'imgcheck: {which} ok, \d+ pages \(\d+ bytes\) in \d+ us at {mhz} MHz',
                         text):
            problems.append(f'no "imgcheck: {which} ok ... at {mhz} MHz" line')
    found, notes = check(read_lines(rundir / 'trace.log'), BOARDS[a.board])
    return problems + found, notes


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', choices=tuple(BOARDS), default='s75')
    p.add_argument('--flash')
    p.add_argument('--payload')
    p.add_argument('--name')
    p.add_argument('--card', choices=('fw89', 'sdhc', 'nofile', 'none'), default='fw89')
    a = p.parse_args()
    env = f'FW89_FULLFLASH_{a.board.upper()}_SDBOOT'
    a.flash = a.flash or os.environ.get(env)
    a.payload = a.payload or str(ROOT / f'build/{a.board}-ram-debug/fw89-{a.board}.bin')
    a.name = a.name or f'sdboot-{a.board}'
    if not a.flash:
        raise SystemExit(f'--flash (or ${env}): the stock {a.board} fullflash with the card-boot '
                         f'patch applied')
    rundir = ROOT / 'build/run' / a.name
    card = ROOT / 'build/run' / f'{a.name}-card'
    if card.exists():
        shutil.rmtree(card)
    card_args = []
    if a.card == 'sdhc':
        image = ROOT / 'build/run' / f'{a.name}-card.img'
        image.unlink(missing_ok=True)
        subprocess.run([sys.executable, str(ROOT / 'test/fixtures/card/gen.py'), 'image', str(image),
                        '--mib', '4096'], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(['mcopy', '-i', f'{image}@@1M', a.payload, '::fw89.img'], check=True)
        card_args = ['--sdcard', str(image)]
    elif a.card != 'none':
        card.mkdir(parents=True)
        if a.card == 'fw89':
            shutil.copyfile(a.payload, card / 'fw89.img')
        else:
            (card / 'readme.txt').write_text('no fw89.img on this card\n')
        card_args = ['--sdcard', str(card)]
    subprocess.run(EMU + ['start', a.name, '--device', BOARDS[a.board]['device'],
                          '--flash', a.flash, '--serial', *card_args, '--trace-io', 'PMIC,GPIO,CGU,USART0',
                          '--trace-time'], cwd=ROOT, check=True)
    try:
        if a.card in ('fw89', 'sdhc'):
            problems, notes = run_takeover(a, rundir)
        else:
            problems, notes = run_fallback(a, rundir)
    finally:
        subprocess.run(EMU + ['stop', a.name], cwd=ROOT)
    for n in notes:
        print(n)
    for prob in problems:
        print('FAIL:', prob)
    print('PASS' if not problems else 'FAIL')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
