#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How an SGOLD stock switches itself off, read from its own run (facts only:
doc/hw/pmic-stock-writes.md, "SGOLD user-requested switch-off").

    tools/re/stock_poweroff.py FULLFLASH...           one JSON object per file
    tools/re/stock_poweroff.py --check FULLFLASH...   also compare with FW89's board data

Boots a copy of each dump in pmb887x-emu ($PMB887X_EMU, through tools/emu/emu.py) with a virtual
SIM and the PMIC traced, waits for the idle screen, presses End once (a screensaver takes the
first key) and holds it 10 s, up to three times. The result: whether the emulator switched off
(its D1094 model does at POWER.POWEROFF), the POWER writes, and whether 0E = 14 was the last PMIC
write. --check fails when a stock switched off that way but tools/boardgen/r65_stock.py
R65_POWEROFF doesn't list its board, or the other way round. A stock whose End never reached its
switch-off (no switch-off seen) is reported, not judged.
"""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stock_light  # noqa: E402

ROOT = stock_light.ROOT
WRITE = re.compile(r'\[PMIC\] WRITE\[\d+\] ([0-9A-F]{2}): ([0-9A-F]{2})')


def alive(pid_file):
    try:
        os.kill(int(pid_file.read_text()), 0)
        return True
    except (OSError, ValueError):
        return False


def run(path, phone, boot_s, wait_s, prefix=None):
    """Boots a copy of the dump, holds End; returns (switched off, trace text)."""
    name = f'{prefix or ROOT.name + "-stock-poweroff"}-{phone}-{os.getpid()}'
    emu = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
    device = f'siemens-{stock_light.DEVICE.get(phone, phone)}'
    with tempfile.TemporaryDirectory(dir=ROOT / 'build', prefix='stock-poweroff-') as d:
        flash = Path(d) / 'flash.bin'
        shutil.copyfile(path, flash)
        subprocess.run(emu + ['start', name, '--device', device, '--flash', str(flash),
                              '--sim', 'virtual', '--trace-io', 'PMIC', '--trace-time'],
                       check=True, cwd=ROOT, stdout=subprocess.DEVNULL)
        run_dir = ROOT / 'build/run' / name
        off = False
        try:
            subprocess.run(emu + ['wait', name, '--seconds', str(boot_s)], check=True, cwd=ROOT,
                           stdout=subprocess.DEVNULL)
            for _ in range(3):
                for key in ('f4:200', 'f4:10000'):
                    subprocess.run(emu + ['key', name, key], cwd=ROOT, stdout=subprocess.DEVNULL,
                                   stderr=subprocess.DEVNULL)
                deadline = time.monotonic() + wait_s
                while time.monotonic() < deadline and alive(run_dir / 'pid'):
                    time.sleep(2)
                if not alive(run_dir / 'pid'):
                    off = True
                    break
        finally:
            subprocess.run(emu + ['stop', name], cwd=ROOT, stdout=subprocess.DEVNULL)
        text = (run_dir / 'trace.log').read_text(errors='replace')
        shutil.rmtree(run_dir, ignore_errors=True)
        return off, text


def classify(off, trace):
    writes = WRITE.findall(trace)
    power = [v for r, v in writes if r == '0E']
    return {'switched_off': off, 'power': power,
            'last_is_poweroff': bool(writes) and writes[-1] == ('0E', '14')}


def board_poweroff(phone):
    """Whether R65_POWEROFF lists the phone's board; None if it isn't an SGOLD board."""
    sys.path.insert(0, str(ROOT / 'tools/boardgen'))
    import r65_stock
    sys.path.pop(0)
    if phone not in r65_stock.R65_LIGHT:
        return None
    return phone in r65_stock.R65_POWEROFF


def check(result):
    want = board_poweroff(result['phone'] or '')
    got = result['poweroff']
    if want is None or not got['switched_off']:
        return []
    stock = got['last_is_poweroff']
    if stock != want:
        return [f'{result["phone"]}: R65_POWEROFF says {want}, the stock '
                f'{"ends with 0E=14" if stock else "switched off otherwise"}']
    return []


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--boot-seconds', type=float, default=240,
                        help='host seconds from the start to the first End (default 240)')
    parser.add_argument('--wait', type=float, default=300,
                        help='host seconds to wait for the switch-off after each hold')
    parser.add_argument('--prefix')
    parser.add_argument('fullflash', nargs='+')
    args = parser.parse_args()
    problems = []
    for path in args.fullflash:
        phone = stock_light.phone_of(path)
        result = {'file': str(path), 'phone': phone, 'poweroff': None}
        if phone:
            result['poweroff'] = classify(*run(path, phone, args.boot_seconds, args.wait,
                                               args.prefix))
        print(json.dumps(result), flush=True)
        if args.check:
            problems += check(result) if phone else [f'{path}: phone not recognised']
    for p in problems:
        print('MISMATCH', p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
