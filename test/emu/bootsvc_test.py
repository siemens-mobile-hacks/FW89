#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A keyless cable loader reaches a phone with FW89 installed (doc/hw/uart-boot.md facts 20-31).

The bootcore runs an unsigned loader without the phone's boot key only when the firmware in the
slot hands the key over through its service header (platform/power/bootsvc.c): 0xA0080100 on the
SGOLD and S75 bootcores, 0xA008FE00 on the EL71, E71 and S68 ones. The test installs FW89 on a
copy of the phone's own fullflash (FW89_FULLFLASH_<BOARD>, whose EEPROM holds the key matching
its bootcore), starts it waiting for the cable and sends the bsp's plain preloader (boot.sh) with
an eight-byte payload: the preloader answers only if the bootcore started it. Then the phone
starts without the cable and FW89 must reach its banner from the moved entry.

  test/emu/bootsvc_test.py --board el71|e71|s75|s68|c81|s66 [--name N] [--no-build]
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
from ramboot_test import ACK_TIMEOUT  # noqa: E402
from uidemo import EMU, FW89IMG, ROOT, emu_ok, run  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

BOOT_SH = ROOT / 'third_party/bsp/boot.sh'
# b . at the SDRAM the preloader maps: GO jumps there and nothing else runs.
LOOP = bytes.fromhex('feffffea') * 2
PLATFORM = 'siemens'


def installed(board, base, out):
    """A copy of the fullflash with FW89 installed the way the flasher kit leaves it."""
    if board == 's66':
        image = ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img'
        run([sys.executable, str(ROOT / 'tools/sgold/full.py'), '--board', 's66', '--base', base,
             '--image', image, '--out', out])
    else:
        build = ROOT / 'build' / f'{board}-debug'
        run([FW89IMG, 'build-flash', '--flashmap', build / 'gen/flashmap.json', '--base', base,
             '--image', build / f'fw89-{board}.img', '--out', out] +
            data_image.args(board, build / 'gen/flashmap.json'))


CUT = '<------- cut here -------'


def keyless_boot(name, flash, board):
    """boot.sh's output once GO was accepted or it gave up; None if the emulator didn't start."""
    rundir = ROOT / 'build/run' / name
    if not emu_ok('start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial',
                  '--sim', 'none', '--wait-serial'):
        return None
    log = rundir / 'boot-sh.log'
    payload = rundir / 'loop.bin'
    payload.write_bytes(LOOP)
    try:
        with open(log, 'wb') as out:
            proc = subprocess.Popen([BOOT_SH, '-d', rundir / 'serial.pty', '--platform', PLATFORM,
                                     '--speed', '921600', '--write-addr', '0xB0000000',
                                     '--exec-addr', '0xB0000000', payload],
                                    cwd=ROOT, stdout=out, stderr=subprocess.STDOUT)
            deadline = emu.PhoneDeadline(name, 60)
            while proc.poll() is None and not deadline.expired():
                if CUT in log.read_text(errors='replace'):
                    break
                time.sleep(0.2)
            proc.terminate()
            proc.wait()
    finally:
        emu_ok('stop', name)
    return log.read_text(errors='replace')


def answered_boot(name, flash, board, tries=3):
    """keyless_boot, again after boot.sh missed an ACK: it times them by the host's clock."""
    for _ in range(tries):
        text = keyless_boot(name, flash, board)
        if text is None or 'Preloader ready' in text or ACK_TIMEOUT not in text:
            break
    return text


def cable(name, flash, board, failures):
    text = answered_boot(name, flash, board)
    if text is None:
        failures.append('cable: the emulator did not start')
    elif 'Preloader ready' not in text or CUT not in text:
        tail = ' | '.join(text.strip().splitlines()[-3:])
        failures.append(f'cable: the keyless preloader did not answer ({tail})')
    else:
        print('cable: keyless preloader answered and took the payload', flush=True)


def control(name, flash, board, failures):
    """Without the service header the bootcore boots the slot instead: the test sees the hook."""
    data = bytearray(flash.read_bytes())
    for at in (0x80100, 0x8FE00):
        data[at:at + 12] = b'\xff' * 12
    flash.write_bytes(data)
    text = keyless_boot(name, flash, board)
    if text is None:
        failures.append('control: the emulator did not start')
    elif 'Preloader ready' in text:
        failures.append('control: a keyless preloader answered without the service header')
    else:
        print('control: without the service header the keyless preloader gets no answer',
              flush=True)


def flash_start(name, flash, board, failures):
    if not emu_ok('start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial',
                  '--sim', 'none'):
        failures.append('flash: the emulator did not start')
        return
    serial = ROOT / 'build/run' / name / 'serial.log'
    try:
        deadline = emu.PhoneDeadline(name, 90)
        while not deadline.expired():
            text = serial.read_text(errors='replace') if serial.exists() else ''
            if re.search(rf'^FW89 \S+ board={board} ', text, re.M):
                print(f'flash: {text.splitlines()[0] if text else ""}'.rstrip(), flush=True)
                return
            time.sleep(0.5)
        failures.append('flash: no FW89 banner from the installed image')
    finally:
        emu_ok('stop', name)


def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    p.add_argument('--board', required=True, choices=['el71', 'e71', 's75', 'c81', 's68', 'c81', 's66'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance prefix (default: bootsvc-<board>)')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'bootsvc_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if not a.no_build:
        board = 'sgold-132x176' if a.board == 's66' else a.board
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', board,
             *([] if a.board == 's66' else ['--debug'])])
    name = a.name or f'bootsvc-{a.board}'
    rundir = ROOT / 'build/run'
    rundir.mkdir(parents=True, exist_ok=True)
    flash = rundir / f'{name}-flash.bin'
    installed(a.board, str(Path(base).resolve()), flash)
    failures = []
    copy = rundir / f'{name}-copy.bin'
    shutil.copyfile(flash, copy)
    cable(f'{name}-c', copy, a.board, failures)
    shutil.copyfile(flash, copy)
    flash_start(f'{name}-f', copy, a.board, failures)
    shutil.copyfile(flash, copy)
    control(f'{name}-n', copy, a.board, failures)
    copy.unlink()
    flash.unlink()
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: keyless loader on installed FW89')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
