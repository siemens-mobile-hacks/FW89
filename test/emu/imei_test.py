#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The IMEI from the flash's OTP, and *#06# (doc/hw/imei.md; doc/ui/README.md, "About").

FW89's debug image on the board's fullflash (the S75's and C81's twice), each time with the IMEI and ESN the
emulator builds the OTP from given explicitly (never the phone's own: the sidecar is ignored):
  1. A test IMEI (001010123456780, test TAC 00101): the boot's "imei: <digits> (otp <pr1|secsi>,
     cfi <set>)" line has exactly it; *#06# typed in the dialler (no Call press) opens About,
     whose screenshot is test/emu/<board>/goldens/imei-about.png; Back leads to the idle screen
     and the dialler starts empty again.
  2. S75 and C81: the same on siemens-<board>+spansion (the AMD die), through the Secured Silicon read
     ("otp secsi, cfi 0002"), and the boot goes on (the die back in read-array mode).
  3. A blank OTP (all 0xFF): the IMEI from the EEPROM (doc/hw/imei.md facts 15-20), "imei: <the
     fullflash's own EELITE 76, decrypted here by tools/imei_cipher.py> (eeprom 76; otp blank;
     ...)", services/telephony's "telephony: imei <digits> (eeprom 76)", and transmit not refused
     for want of an IMEI.
The instance is always stopped. Screenshots: build/run/<name>/imei-*.png.

  test/emu/imei_test.py --board el71|s75|s68|c81 [--name N] [--no-build] [--update-goldens]
"""
import argparse
import os
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import data_image  # noqa: E402
from uidemo import (EMU, FW89IMG, ROOT, Phone, boot_screen_gone, emu_golden, emu_ok, run,  # noqa: E402
                    wait_registered)

sys.path.insert(0, str(ROOT / 'tools'))
import eeprom  # noqa: E402
import imei_cipher  # noqa: E402

TEST_IMEI = '001010123456780'
TEST_ESN = '12345678'  # the emulator's default ESN
BOOTED = re.compile(rb'fw89_main: bus OK\r?\n')
IMEI_LINE = re.compile(rb'imei: ([^\r\n]*)\r?\n')
CFG = 'test-cfg trace=1 noanim=1 hold=1 clock=14:41 date=2026-12-06 lang=en theme=dark build=fixed'
STATUS = 'ui-status batt=76 card=1 play=none charging=0 locked=0'


def keys(phone, specs, failures, label):
    for k in specs:
        if err := phone.key(k):
            failures.append(f'{label}: {err}')
            return False
    return True


def shot(phone, a, rundir, name, failures):
    out = rundir / f'imei-{name}.png'
    golden = emu_golden(a.board, out.name, a.update_goldens)
    if err := wait_registered(phone.name):
        failures.append(f'{out.name}: {err}')
    elif a.update_goldens:
        if emu_ok('shot', phone.name, out):
            golden.parent.mkdir(parents=True, exist_ok=True)
            golden.write_bytes(out.read_bytes())
        else:
            failures.append(f'screenshot {out.name} failed')
    elif not emu_ok('shot', phone.name, out, '--compare', golden,
                    '--diff', out.with_name(out.stem + '-diff.png')):
        failures.append(f'{out.name} differs from {golden.relative_to(ROOT)}')


def one_run(a, flash, name, device, label, failures):
    rundir = ROOT / 'build/run' / name
    run(EMU + ['start', name, '--device', device, '--flash', flash, '--serial',
               '--siemens-imei', TEST_IMEI, '--siemens-esn', TEST_ESN])
    try:
        phone = Phone(name, a.board)
        m = phone.wait(IMEI_LINE, 0, 30)
        line = m.group(1).decode(errors='replace') if m else None
        print(f'{label}: imei: {line}', flush=True)
        src = 'secsi, cfi 0002' if label == 'spansion' else r'pr1, cfi 0[0-2]0[0-3]'
        if not line or not re.fullmatch(rf'{TEST_IMEI} \(otp {src}\)', line):
            failures.append(f'{label}: the boot read "{line}", expected {TEST_IMEI}')
        if label == 'spansion':
            # The apps area is read from the flash after the banner: the die is back in read-array mode.
            if not phone.wait(re.compile(rb'store: \d+ modules'), m.end() if m else 0, 60):
                failures.append(f'{label}: no "store: N modules" after the OTP read')
            else:
                print(f'{label}: the apps area read from the flash after the OTP read', flush=True)
            return
        if not phone.wait(BOOTED, 0, 90):
            failures.append(f'{label}: no "fw89_main: bus OK"')
            return
        if b'input: END held at start' in phone.log.read_bytes() and not phone.wait(
                re.compile(rb'input: END released\r?\n'), 0, timeout=60):
            failures.append(f'{label}: no "input: END released"')
            return
        if not boot_screen_gone(phone.name):
            failures.append(f'{label}: the boot screen stayed up, or "Battery low" came up')
            return
        for cmd in (CFG, STATUS):
            if err := phone.command(cmd):
                failures.append(f'{label}: {err}')
                return
        phone.traced = True
        if not keys(phone, ['star', 'hash', '0', '6'], failures, label):
            return
        if phone.path != 'dial':
            failures.append(f'{label}: *#06 shows {phone.path}, expected dial')
        if not keys(phone, ['hash'], failures, label):
            return
        if phone.path != 'about/about':
            failures.append(f'{label}: *#06# shows {phone.path}, expected about/about')
            return
        print(f'{label}: *#06# about/about', flush=True)
        if label == 'otp':
            shot(phone, a, rundir, 'about', failures)
        if keys(phone, ['soft_right'], failures, label) and phone.path != 'home':
            failures.append(f'{label}: Back from About shows {phone.path}, expected home')
        if keys(phone, ['1'], failures, label) and phone.path != 'dial':
            failures.append(f'{label}: 1 shows {phone.path}, expected dial')
        if label == 'otp':
            shot(phone, a, rundir, 'dial-after', failures)
        keys(phone, ['soft_right', 'soft_right'], failures, label)
    finally:
        emu_ok('stop', name)


def eeprom_imei(board, base):
    """The fullflash's own IMEI from its EELITE 76, as FW89 must find it (never printed)."""
    data = Path(base).read_bytes()
    gen = ROOT / 'build' / f'{board}-debug' / 'gen'
    hi, lo, keys = imei_cipher.check(board, data, gen)
    regions = imei_cipher._regions(board, gen)
    at, size = regions['EELITE']
    block = eeprom.read(data[at:at + size], 76)
    return imei_cipher.imei_of(imei_cipher.decrypt(block[0], 1, hi, lo, keys), 76)


def eeprom_run(a, flash, base, name, failures):
    want = eeprom_imei(a.board, base)
    if not want:
        failures.append('eeprom: the fullflash has no valid EELITE 76')
        return
    run(EMU + ['start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
               '--otp1', 'FFFFFFFFFFFFFFFF'])
    try:
        phone = Phone(name, a.board)
        m = phone.wait(IMEI_LINE, 0, 30)
        line = m.group(1).decode(errors='replace') if m else ''
        if not re.fullmatch(rf'{want} \(eeprom 76; otp blank; otp pr1, cfi 0[0-2]0[0-3], f{{16}}\)',
                            line):
            failures.append('eeprom: the boot line is not the EELITE 76 IMEI with "(eeprom 76; otp '
                            'blank; ...)"')
        else:
            print('eeprom: imei: <the fullflash\'s EELITE 76> (eeprom 76; otp blank; ...)',
                  flush=True)
        if not phone.wait(re.compile(rb'telephony: transmit [^\r\n]*\r?\n'), 0, 120):
            failures.append('eeprom: no "telephony: transmit" line')
            return
        if not phone.wait(re.compile(rf'telephony: imei {want} \(eeprom 76\)'.encode()), 0, 120):
            failures.append('eeprom: no "telephony: imei <digits> (eeprom 76)" line')
        log = phone.log.read_bytes()
        if re.search(rb'transmit refused \((otp |check digit)', log):
            failures.append('eeprom: transmit refused for want of an IMEI')
        else:
            print('eeprom: telephony takes it, transmit not refused for the IMEI', flush=True)
    finally:
        emu_ok('stop', name)


def check(a, base):
    failures = []
    out = ROOT / 'build' / f'{a.board}-debug'
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', a.board, '--debug'])
    flash = out / 'flash-test-imei.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base', base,
         '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.args(a.board, out / 'gen/flashmap.json'))
    name = a.name or f'imei-{a.board}'
    one_run(a, flash, name, f'siemens-{a.board}', 'otp', failures)
    if a.board in ('s75', 'c81'):
        # The Spansion S29WS256N the stock also supports (doc/hw/imei.md fact 5): the AMD read.
        one_run(a, flash, f'{name}-amd', f'siemens-{a.board}+spansion', 'spansion', failures)
    eeprom_run(a, flash, base, f'{name}-eeprom', failures)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: imei-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the screenshots to the goldens instead of comparing')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'imei_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: imei')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
