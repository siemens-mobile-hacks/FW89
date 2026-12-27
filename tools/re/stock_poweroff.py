#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How an SGOLD stock switches itself off, read from its own run (facts only:
doc/hw/pmic-stock-writes.md, "SGOLD user-requested switch-off").

    tools/re/stock_poweroff.py FULLFLASH...           one JSON object per file
    tools/re/stock_poweroff.py --check FULLFLASH...   also compare with what FW89 does
    tools/re/stock_poweroff.py --code [--check] FULLFLASH...  from its code, without a run

Boots a copy of each dump in pmb887x-emu ($PMB887X_EMU, through tools/emu/emu.py) with a virtual
SIM and the PMIC traced, waits for the idle screen, presses End once (a screensaver takes the
first key) and holds it 10 s, up to three times. The result: whether the emulator switched off
(its D1094 model does at POWER.POWEROFF), the POWER writes, and whether 0E = 14 was the last PMIC
write, as FW89's is (hal_sgold_power_off()). --check fails for an SGOLD stock that switched off
otherwise. One whose End never reached its switch-off is reported, not judged.

--code finds the stock's PASIC_PowerOff (one match: it sets bit 2 of the POWER shadow and hands
register 0E on), follows its call to the polled I2C write and gives that routine's hash, call
offsets and literals' places left out. --check then wants the hash of the stocks that were traced
(POLLED_WRITE).
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stock_light  # noqa: E402

ROOT = stock_light.ROOT
FLASH = 0xA0000000
# ldr r0,shadow; push; ldrb r1,[r0,#14]; mov r3,#255; add r2,r0,#14; orr r1,r1,#4; strb r1,[r0,#14];
# four instructions; bl pasic_write_reg
POWER_OFF = re.compile(rb'..\x1f\xe5.{4}\x0e\x10\xd0\xe5\xff\x30\xa0\xe3\x0e\x20\x80\xe2\x04\x10\x81\xe3'
                       rb'\x0e\x10\xc0\xe5.{16}(?=...\xeb)', re.S)
DEVICE_31 = 0xE3A00031  # mov r0,#0x31, the PMIC's I2C address, before the polled write's call
POLLED_WORDS = 66
POLLED_WRITE = 'd2c7bc4aeca25716'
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
            # A stock that ended by itself (the SP65's on the S65's device) saw no End.
            for _ in range(3 if alive(run_dir / 'pid') else 0):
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


def code(path):
    """The addresses of PASIC_PowerOff and the polled write, and the latter's hash."""
    data = Path(path).read_bytes()

    def word(at):
        return struct.unpack_from('<I', data, at)[0]

    def target(at):
        offset = word(at) & 0xFFFFFF
        return at + 8 + 4 * (offset - ((offset >> 23) << 24))

    found = list(POWER_OFF.finditer(data))
    if len(found) != 1:
        return {'found': len(found)}
    write = target(found[0].end())
    call = next((at + 4 for at in range(write, write + 0x160, 4)
                 if word(at) == DEVICE_31 and word(at + 4) >> 24 == 0xEB), None)
    if call is None:
        return {'found': 1, 'polled': None}
    polled, words = target(call), []
    for w in struct.unpack_from(f'<{POLLED_WORDS}I', data, polled):
        if w >> 24 & 0xF == 0xB:  # a call
            w &= 0xFF000000
        elif w & 0x0F7F0000 == 0x051F0000:  # a literal
            w &= 0xFFFFF000
        words.append(w)
    digest = hashlib.sha256(struct.pack(f'<{POLLED_WORDS}I', *words)).hexdigest()
    return {'found': 1, 'power_off': f'{FLASH + found[0].start():08X}',
            'polled': f'{FLASH + polled:08X}', 'hash': digest[:16]}


def check_code(result):
    got = result['code']
    if is_sgold(result['phone']) and got.get('hash') != POLLED_WRITE:
        return [f'{result["phone"]}: its code is not the traced stocks\'']
    return []


def is_sgold(phone):
    sys.path.insert(0, str(ROOT / 'tools/boardgen'))
    import r65_stock
    sys.path.pop(0)
    return phone in r65_stock.R65_LIGHT


def check(result):
    got = result['poweroff']
    if is_sgold(result['phone']) and got['switched_off'] and not got['last_is_poweroff']:
        return [f'{result["phone"]}: the stock switched off otherwise than by 0E=14']
    return []


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--code', action='store_true', help='from the code, without the emulator')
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
        if args.code:
            result = {'file': str(path), 'phone': phone, 'code': code(path)}
        elif phone:
            result['poweroff'] = classify(*run(path, phone, args.boot_seconds, args.wait,
                                               args.prefix))
        print(json.dumps(result), flush=True)
        if args.check:
            judge = check_code if args.code else check
            problems += judge(result) if phone else [f'{path}: phone not recognised']
    for p in problems:
        print('MISMATCH', p, file=sys.stderr)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
