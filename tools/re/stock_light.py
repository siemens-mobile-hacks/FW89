#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How a stock firmware switches the display backlight on, read from its own run (facts only:
doc/hw/backlight.md).

    tools/re/stock_light.py FULLFLASH...           one JSON object per file
    tools/re/stock_light.py --check FULLFLASH...   also compare with FW89's board data

Boots a copy of each dump in pmb887x-emu ($PMB887X_EMU, through tools/emu/emu.py) with the PMIC
traced, and classifies the first light-on: which switch starts VBOOST (the PMIC's LED2 output,
LIGHT_CONTROL bit 2, enabling an external step-up; or SUPPLY_ENABLE_2 VBOOST_EN, the PMIC's own),
the LIGHT_CONTROL master value, the level and whether the keypad sink (PWM2) follows. A static
signature can't decide it: the EL71 and E71 stocks share one handler and pick the path by a
constant in initialised data (backlight.md fact 2). The phone is the dump's own: the SGOLD model
at 0x210 or the SGOLD2 stock's hardware check (tools/re/stock_hwid.py); SP65 and C6V run on
their bsp parent's device. --check fails when the board data (boards/<board>.toml [light],
tools/boardgen/r65_stock.py R65_LIGHT for the SGOLD boards) names another switch, or R65_LIGHT
another LIGHT_CONTROL value before it or another first level (doc/hw/sgold-board-facts.md).

The PWM full scale is read statically: the level = percent x scale / 100 of PASIC_SetLightPWM
(`cmp r1, #100`; `bgt`; `mov r2, #scale`; `mul r1, r2, r1`, backlight.md fact 10). --check also
fails when one found isn't FW89's HAL_SGOLD_LIGHT_PWM_MAX (hal/include/hal/sgold.h).
"""
import argparse
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SUPPLY2, ENABLE, PWM1, PWM2, CONTROL = 0x07, 0x0C, 0x12, 0x13, 0x14
BOOST_BIT = 0x04  # LIGHT_CONTROL LED2_EN and SUPPLY_ENABLE_2 VBOOST_EN
# The SGOLD2 stocks' own hardware check value (stock_hwid.py, field 0x28) -> board.
SGOLD2_CHECK = {0x20: 's75', 0x24: 's68', 0x28: 'el71', 0x2D: 'e71', 0x2C: 'c81'}
SCALE = re.compile(rb'\x64\x00\x51\xE3...\xCA(.)\x20\xA0\xE3\x92\x01\x01\xE0', re.S)
FLASH_BASE = 0xA0000000
# Phones without an emulator device of their own run on their bsp parent's (their stocks may
# refuse its straps and never light).
DEVICE = {'sp65': 's65', 'c6v': 'c65'}
WRITE = re.compile(r'\[\s*([\d.]+)\] \[PMIC\] WRITE\[\d+\] ([0-9A-F]{2}): ([0-9A-F]{2})')


def parse(trace):
    """The PMIC writes of a trace: [(guest seconds, register, value)]."""
    return [(float(m[1]), int(m[2], 16), int(m[3], 16)) for m in WRITE.finditer(trace)]


def classify(writes):
    """The first light-on of a run of PMIC writes, or None if nothing lit."""
    lit = next((i for i, (_, r, v) in enumerate(writes) if r == PWM1 and v), None)
    if lit is None:
        return None
    t0, level = writes[lit][0], writes[lit][2]
    near = [w for w in writes if abs(w[0] - t0) < 0.05]
    before = [w for w in writes[:lit] if w[1] in (CONTROL, SUPPLY2)]
    led2 = any(r == CONTROL and v & BOOST_BIT for _, r, v in near)
    vboost = any(r == SUPPLY2 and v & BOOST_BIT for _, r, v in near)
    control = [v for _, r, v in before if r == CONTROL]
    pwm2 = [v for t, r, v in writes[lit:] if r == PWM2 and t - t0 < 0.5]
    return {
        'boost': 'led2' if led2 and not vboost else 'vboost' if vboost and not led2 else None,
        'level': level,
        'control_before': control[-1] if control else None,
        'keypad_follows': bool(pwm2) and pwm2[0] == level,
        'sequence': [f'{r:02X}={v:02X}' for _, r, v in near if r in
                     (SUPPLY2, ENABLE, PWM1, PWM2, CONTROL)],
    }


def phone_of(path):
    data = Path(path).read_bytes()[:0x220]
    model = data[0x210:0x218].split(b'\0')[0]
    if model.isascii() and model.isalnum() and model != b'S75':
        return model.decode().lower()
    spec = importlib.util.spec_from_file_location('stock_hwid', ROOT / 'tools/re/stock_hwid.py')
    stock_hwid = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(stock_hwid)
    checks = stock_hwid.scan(path)['checks']
    return SGOLD2_CHECK.get(next((c['value'] for c in checks if c['field'] == 0x28), None))


def run(path, phone, seconds, prefix=None):
    """Boots a copy of the dump; returns the trace text."""
    name = f'{prefix or ROOT.name + "-stock-light"}-{phone}-{os.getpid()}'
    emu = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='stock-light-') as d:
        flash = Path(d) / 'flash.bin'
        shutil.copyfile(path, flash)
        subprocess.run(emu + ['start', name, '--device',
                              f'siemens-{DEVICE.get(phone, phone)}', '--flash', str(flash),
                              '--sim', 'none', '--trace-io', 'PMIC', '--trace-time'],
                       check=True, cwd=ROOT, stdout=subprocess.DEVNULL)
        try:
            subprocess.run(emu + ['wait', name, '--seconds', str(seconds)], check=True, cwd=ROOT,
                           stdout=subprocess.DEVNULL)
        finally:
            subprocess.run(emu + ['stop', name], cwd=ROOT, stdout=subprocess.DEVNULL)
        trace = ROOT / 'build/run' / name / 'trace.log'
        text = trace.read_text(errors='replace')
        shutil.rmtree(trace.parent, ignore_errors=True)
        return text


def full_scale(path):
    """[address of the clamp, scale] of each match of the light level's multiply."""
    data = Path(path).read_bytes()
    return [[f'{FLASH_BASE + m.start():08X}', m.group(1)[0]] for m in SCALE.finditer(data)]


def fw89_scale():
    text = (ROOT / 'hal/include/hal/sgold.h').read_text()
    return int(re.search(r'#define HAL_SGOLD_LIGHT_PWM_MAX (0x[0-9a-fA-F]+)u', text).group(1), 16)


def r65_light(phone):
    """tools/boardgen/r65_stock.py R65_LIGHT's entry for an SGOLD board, else None."""
    sys.path.insert(0, str(ROOT / 'tools/boardgen'))
    import r65_stock
    sys.path.pop(0)
    return r65_stock.R65_LIGHT.get(phone)


def board_boost(phone):
    """The switch FW89's board data names for the phone, None if FW89 has no such board."""
    overlay = ROOT / 'boards' / f'{phone}.toml'
    if overlay.exists():
        return tomllib.loads(overlay.read_text()).get('light', {}).get('boost')
    light = r65_light(phone)
    return light['boost'] if light else None


def check(result):
    scales = {scale for _, scale in result.get('scale', [])}
    if scales - {fw89_scale()}:
        return [f'{result["file"]}: full scale {scales}, FW89 {fw89_scale():#x}']
    want = board_boost(result['phone'] or '')
    light = result['light'] or {}
    got = light.get('boost')
    if want is None:
        return []
    if got is None and light.get('control_before') is None:
        # No switch and no LIGHT_CONTROL write: the bootcore's own light, the stock stopped before
        # its light-on (the clean M65 stays in the bootcore, doc/hw/sgold-stock.md).
        return []
    if got != want:
        return [f'{result["phone"]}: the board data says {want}, the stock {got}']
    # R65_LIGHT records the stock's LIGHT_CONTROL before the light-on and its first level.
    stock = r65_light(result['phone'])
    master = light.get('control_before')
    if stock and None not in (stock.get('master'), master) and master != stock['master']:
        return [f'{result["phone"]}: R65_LIGHT says master {stock["master"]:#x}, '
                f'the stock {master:#x}']
    level = light.get('level')
    if stock and None not in (stock.get('level'), level) and level != stock['level']:
        return [f'{result["phone"]}: R65_LIGHT says level {stock["level"]:#x}, '
                f'the stock {level:#x}']
    return []


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--seconds', type=float, default=30)
    parser.add_argument('--prefix', help='emulator instance name prefix '
                        '(default <worktree>-stock-light)')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    problems = []
    for path in args.fullflash:
        phone = phone_of(path)
        light = classify(parse(run(path, phone, args.seconds, args.prefix))) if phone else None
        result = {'file': str(path), 'phone': phone, 'light': light, 'scale': full_scale(path)}
        print(json.dumps(result), flush=True)
        if args.check:
            problems += check(result) if phone else [f'{path}: phone not recognised']
    for p in problems:
        print('MISMATCH', p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
