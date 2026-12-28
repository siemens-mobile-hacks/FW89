#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""One image, the phone found at start (D84; hal/src/board/board_detect.c).

The debug image of sgold2-132x176, the same file in build/<board>-debug of its phones, with
the phone's own stock data put in by fw89img build-flash (FW89_FULLFLASH_<BOARD>):
  1. --board s75 on siemens-s75 and siemens-s75+spansion (AMD dies), --board c81 on siemens-c81 and
     siemens-c81+spansion, --board s68 on siemens-s68 and siemens-s68+intel-pair: the banner's "board=<b> hwid=<n>", the start's "board: <b>
     image=sgold2-132x176, <facts>" with the chip, the dies on CS0/CS2/CS3, the hardware ID and
     the bootcore the emulated phone has, and "fw89 board" saying the same (not on the AMD dies);
     The other dies of the stocks' tables FW89 drives (doc/hw/flash-chips.md), fitted to the phone
     with tools/emu/emu.py's +flash-VVVV.DDDD[-VVVV.DDDD] variant: the board found the same, with the
     timings the stocks write for those dies (two 880D in burst, one 887E on the S68) or the
     slowest asynchronous timing (8819 and 881C, which no stock pairs that way);
  2. --board s68 also: the S68's flash on siemens-el71 (the S68's flash and bootcore, but
     hardware ID 408): no board of the image matches, so the start prints "Invalid HW: no board
     matches: <facts>" and the phone goes off before any board-specific write, without reaching
     NuttX.
The instances are always stopped.

  test/emu/board_detect_test.py --board s75|s68|c81 [--base FULLFLASH] [--name N] [--no-build]
"""
import argparse
import os
import re
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import data_image  # noqa: E402
from uidemo import EMU, FW89IMG, ROOT, emu_ok, run  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

IMAGE = 'sgold2-132x176'
# What each emulated phone's detection finds (the emulator's boards and fullflashes).
FACTS = {
    's75': 'chip 1b00 rev [0-9a-f]{2}, flash cs0 0089:880d 32M cs2 0089:881c 32M cs3 none, '
           'hwid 400, bootcore BC75 0202',
    's75+spansion': 'chip 1b00 rev [0-9a-f]{2}, flash cs0 0001:227e 32M cs2 0001:227e 32M '
                    'cs3 none, hwid 400, bootcore BC75 0202',
    'c81+spansion': 'chip 1b00 rev [0-9a-f]{2}, flash cs0 0001:227e 32M cs2 0001:227e 32M '
                    'cs3 none, hwid 412, bootcore BC85 0300',
    's68+intel-pair': 'chip 1b00 rev [0-9a-f]{2}, flash cs0 0089:880d 32M cs2 0089:881c 32M '
                      'cs3 none, hwid 404, bootcore BC85 0300',
    's68': 'chip 1b00 rev [0-9a-f]{2}, flash cs0 0020:8819 64M cs2 none cs3 none, hwid 404, '
           'bootcore BC85 0300',
    'c81': 'chip 1b00 rev [0-9a-f]{2}, flash cs0 0089:880d 32M cs2 0089:881c 32M cs3 none, '
           'hwid 412, bootcore BC85 0300',
    'el71': 'chip 1b00 rev [0-9a-f]{2}, flash cs0 0020:8819 64M cs2 none cs3 none, hwid 408, '
            'bootcore BC85 0300',
}
SWAPS = {
    's75+flash-0089.880d-0089.880d': ('880d', '880d'),
    's75+flash-0089.8819-0089.881c': ('8819', '881c'),
    's68+flash-0089.880d-0089.880d': ('880d', '880d'),
    's68+flash-0089.887e': ('887e', None),
}
for device, (cs0, cs2) in SWAPS.items():
    phone = device.split('+')[0]
    dies = (f'cs0 0089:{cs0} 64M cs2 none' if cs2 is None
            else f'cs0 0089:{cs0} 32M cs2 0089:{cs2} 32M')
    FACTS[device] = (f'chip 1b00 rev [0-9a-f]{{2}}, flash {dies} cs3 none, hwid {400 if phone == "s75" else 404}, '
                     f'bootcore {"BC75 0202" if phone == "s75" else "BC85 0300"}')
HWID = {'s75': 400, 's68': 404, 'c81': 412}
PHONES = ('s75', 's68', 'c81')
# The emulated phones each phone's flash is started on: the S75's with its Intel and its AMD dies,
# the S68's as an S68 and on the EL71 (hardware ID 408), which no board of the image is.
DEVICES = {'s75': ('s75', 's75+spansion', 's75+flash-0089.880d-0089.880d',
                   's75+flash-0089.8819-0089.881c'),
           's68': ('s68', 's68+intel-pair', 's68+flash-0089.880d-0089.880d', 's68+flash-0089.887e',
                   'el71'),
           'c81': ('c81', 'c81+spansion')}


def log_of(name):
    return ROOT / 'build/run' / name / 'serial.log'


def wait(name, pattern, timeout):
    deadline = emu.PhoneDeadline(name, timeout)
    while not deadline.expired():
        path = log_of(name)
        m = pattern.search(path.read_bytes()) if path.exists() else None
        if m:
            return m
        time.sleep(0.2)
    return None


def check_flash_boot(device, path, failures):
    """The emulator can fetch code even when the die ignored its read configuration."""
    with path.open('rb') as stream:
        boot = stream.read(512 * 1024).decode(errors='replace')
    if device.endswith('+spansion'):
        if 'at 00004186 ignored' in boot:
            failures.append(f'{device}: Intel command on Spansion flash')
        expected = []
        for die, cs in enumerate((0, 2)):
            expected.extend([f'85B15222 (EBU_BUSAP{cs + 4})',
                             f'A2520E00 (EBU_BUSCON{cs})',
                             f'875A1222 (EBU_BUSAP{cs})',
                             f'[FLASH{die}]: <0> configuration register: 1FCB',
                             f'A{cs}000021 (EBU_ADDRSEL{cs})',
                             f'80520600 (EBU_BUSCON{cs + 4})'])
    elif device.endswith('-0089.880d-0089.880d'):
        expected = ['89221222 (EBU_BUSAP0)', 'program read configuration register: 20C3',
                    '89221222 (EBU_BUSAP2)', 'program read configuration register: 20C3',
                    'A2000021 (EBU_ADDRSEL2)']
    elif device.endswith('-0089.8819-0089.881c'):
        if 'read configuration register' in boot:
            failures.append(f'{device}: a read configuration on the asynchronous timing')
        expected = ['FFFFFFFF (EBU_BUSAP0)', 'A0000021 (EBU_ADDRSEL0)', '80520637 (EBU_BUSCON0)',
                    'FFFFFFFF (EBU_BUSAP2)', 'A2000021 (EBU_ADDRSEL2)']
    elif device in ('s68', 's68+flash-0089.887e'):
        expected = ['8D221222 (EBU_BUSAP0)', 'program read configuration register: 2803']
    else:
        expected = ['89221222 (EBU_BUSAP0)', 'program read configuration register: 20C3',
                    '48D05211 (EBU_BUSAP2)', 'A2000021 (EBU_ADDRSEL2)']
    for marker in expected:
        _, found, boot = boot.partition(marker)
        if not found:
            failures.append(f'{device}: missing or out of order: {marker}')
            break


def good(name, flash, device, board, failures):
    label = device
    trace = ['--trace', 'FLASH*,EBU']
    run(EMU + ['start', name, '--device', f'siemens-{device}', '--flash', flash, '--serial',
               *trace])
    try:
        banner = wait(name, re.compile(rb'FW89 \S+ board=(\S+) hwid=(\d+) '), 30)
        got = banner and (banner.group(1).decode(), int(banner.group(2)))
        print(f'{label}: banner board={got[0]} hwid={got[1]}' if got else f'{label}: no banner',
              flush=True)
        if got != (board, HWID[board]):
            failures.append(f'{label}: banner {got}, expected {(board, HWID[board])}')
        line = re.compile(rb'board: (\S+) image=(\S+), ([^\r\n]*)\r?\n')
        m = wait(name, line, 60)
        if not m:
            failures.append(f'{label}: no "board: ..." line at start')
            return
        text = m.group(0).decode().strip()
        print(f'{label}: {text}', flush=True)
        if (m.group(1).decode(), m.group(2).decode()) != (board, IMAGE) or \
                not re.fullmatch(FACTS[device], m.group(3).decode()):
            failures.append(f'{label}: "{text}", expected board {board}, image {IMAGE}, '
                            f'{FACTS[device]}')
        check_flash_boot(device, log_of(name).with_name('trace.log'), failures)
        if device.endswith('+spansion'):
            return
        if not wait(name, re.compile(rb'fw89_main: start board=%s ' % board.encode()), 90):
            failures.append(f'{label}: no "fw89_main: start board={board}"')
            return
        # The flash carries an empty /data (test/emu/data_image.py): the boot mounts it.
        if device == 's68+intel-pair' and b'data: /data sieffs,' not in log_of(name).read_bytes():
            failures.append(f'{label}: the empty data volume not mounted')
        start = log_of(name).stat().st_size
        if not emu_ok('serial', name, '--send', r'fw89 board\r', '--expect',
                      r'board: \S+ image=[^\r\n]*\r?\n', '--timeout', 30):
            failures.append(f'{label}: no answer to "fw89 board"')
            return
        answer = line.search(log_of(name).read_bytes(), start)
        if not answer or answer.group(0) != m.group(0):
            failures.append(f'{label}: "fw89 board" said '
                            f'{answer.group(0).decode().strip() if answer else "nothing"}')
    finally:
        emu_ok('stop', name)


def invalid(name, flash, device, failures):
    label = f'{device} with the s68 flash'
    run(EMU + ['start', name, '--device', f'siemens-{device}', '--flash', flash, '--serial'])
    try:
        m = wait(name, re.compile(rb'FW89 %s: Invalid HW: ([^\r\n]*)\r?\n' % IMAGE.encode()), 30)
        if not m:
            failures.append(f'{label}: no "Invalid HW"')
            return
        text = m.group(1).decode()
        print(f'{label}: Invalid HW: {text}', flush=True)
        if not re.fullmatch(rf'no board matches: {FACTS[device]}; switching the phone off', text):
            failures.append(f'{label}: "{text}"')
        # Nothing after it: neither NuttX nor a board's driver ran.
        if wait(name, re.compile(rb'board=|nx_start|fw89_main'), 5):
            failures.append(f'{label}: the start went on after "Invalid HW"')
    finally:
        emu_ok('stop', name)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=PHONES)
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance prefix (default: detect-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'board_detect_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if not a.no_build:
        run([sys.executable, str(ROOT / 'tools/fw89.py'), 'build', '--board', IMAGE, '--debug'])
    failures = []
    images = [ROOT / 'build' / f'{b}-debug' / f'fw89-{b}.img' for b in PHONES]
    if images[0].read_bytes() != images[1].read_bytes():
        failures.append(f'{images[0].relative_to(ROOT)} and {images[1].relative_to(ROOT)} differ')
    else:
        print(f'image: {images[0].stat().st_size} bytes, the same for {" and ".join(PHONES)}',
              flush=True)
    out = ROOT / 'build' / f'{a.board}-debug'
    flash = out / 'flash-test-detect.bin'
    run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base',
         str(Path(base).resolve()), '--image', out / f'fw89-{a.board}.img', '--out', flash] +
        data_image.args(a.board, out / 'gen/flashmap.json'))
    name = a.name or f'detect-{a.board}'
    # Short instance names: the emulator's socket paths under build/run/<name> must stay within
    # AF_UNIX's 108 bytes in a worktree with a long path.
    for i, device in enumerate(DEVICES[a.board]):
        if device == 'el71':
            invalid(f'{name}-d{i}', flash, device, failures)
        else:
            good(f'{name}-d{i}', flash, device, a.board, failures)
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: board detection')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
