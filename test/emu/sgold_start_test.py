#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The SGOLD phones' Start piece on whole flashes (doc/sgold-start.md), each a copy of the phone's
own fullflash (FW89_FULLFLASH_<BOARD>).

  install   the files of tools/sgold/universal.py in their order. After the firmware and the apps,
            with the stock's start still there, a keyless loader gets in; after the Start, FW89 runs
  refused   the Start over the stock's code, erased flash, an FW89 from before the Start, a firmware
            cut in the middle of an older one, and a header it doesn't know: it says why, the phone
            switches off within seconds, nothing is written, and a keyless loader gets in
  alone     only the firmware file over an older FW89 whose entry and length are others: it runs
  newer     a firmware that wants a newer Start runs, and says so in the log and on the screen

  test/emu/sgold_start_test.py --board BOARD [--case CASE]... [--name N] [--no-build]
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(Path(__file__).resolve().parent), str(ROOT / 'tools'), str(ROOT / 'tools/emu')]
import bootsvc_test  # noqa: E402
import emu  # noqa: E402
from ramboot_test import FLASH_WRITE  # noqa: E402
from sgold import contract, full, universal  # noqa: E402
from sgold_shell import EMU, FAULT, require, run  # noqa: E402

IMAGE = ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img'
CASES = ('install', 'refused', 'alone', 'newer')
HALF = 0x240000  # where the cut is: inside a sector of the body


def linked(image):
    """The body before contract.seal() added its tail."""
    return image[full.BODY - full.START:-contract.TAIL]


def older(image):
    """Another FW89 with this Start: longer, and it starts through a jump at its end."""
    body = bytearray(linked(image))
    jump = contract.BASE + contract.BODY + len(body)
    body += struct.pack('<II', 0xE51FF004, struct.unpack_from('<I', body, contract.ENTRY)[0]) + b'old!' * 40000
    struct.pack_into('<I', body, contract.ENTRY, jump)
    struct.pack_into('<I', body, 0x4C, 0x01D01D00)  # its git id
    return contract.seal(body)


class Phone:
    def __init__(self, board, name):
        self.board, self.name = board, name
        self.flash = ROOT / 'build/run' / f'{name}-flash.bin'
        self.flash.parent.mkdir(parents=True, exist_ok=True)

    def start(self, data, *args):
        self.flash.write_bytes(data)
        run(*EMU, 'start', self.name, '--device', f'siemens-{self.board}', '--flash', self.flash, '--serial',
            '--sim', 'none', '--trace', 'FLASH*', *args)
        self.dir = ROOT / 'build/run' / self.name

    def stop(self):
        run(*EMU, 'stop', self.name)

    def text(self):
        log = self.dir / 'serial.log'
        return log.read_text(errors='replace') if log.exists() else ''

    def wait(self, pattern, what, timeout=180):
        deadline = emu.PhoneDeadline(self.name, timeout)
        while not (found := re.search(pattern, self.text(), re.M)):
            require(not re.search(FAULT, self.text()), f'{what}: {self.text()[-400:]}')
            require(not deadline.expired(), f'{what}: no {pattern!r}: {self.text()[-400:]}')
            time.sleep(0.3)
        return found

    def runs(self, data, what, git=None):
        self.start(data, '--rw')
        try:
            banner = self.wait(r'^FW89 \S+ .*$', what)[0]
            require(git is None or git in banner, f'{what}: another firmware runs: {banner}')
            self.wait(r'^fw89_main: (ui|setup UI) ', what)
            self.wait(rf'^board: {self.board} ', what)
        finally:
            self.stop()
        print(f'{what}: FW89 runs', flush=True)

    def refuses(self, data, why, what):
        self.start(data)
        pid = int((self.dir / 'pid').read_text())
        deadline = emu.PhoneDeadline(self.name, 20)
        while Path(f'/proc/{pid}').exists() and not deadline.expired():
            time.sleep(0.1)
        off = not Path(f'/proc/{pid}').exists()
        text, trace = self.text(), (self.dir / 'trace.log').read_text(errors='replace')
        self.stop()
        require(f'FW89 Start {contract.START_NUMBER}: {why}, switching off' in text,
                f'{what}: no reason on the serial line: {text[-200:]!r}')
        require(text.count('FW89 Start') == 1, f'{what}: it started over')
        require(off, f'{what}: the phone stays on')
        require(not FLASH_WRITE.search(trace), f'{what}: flash commands')
        self.reached(data, what)
        print(f'{what}: "{why}", off, nothing written, a loader gets in', flush=True)

    def reached(self, data, what):
        """A loader without the phone's key gets in."""
        self.flash.write_bytes(data)
        text = bootsvc_test.answered_boot(self.name, self.flash, self.board)
        require(text is not None and 'Preloader ready' in text and bootsvc_test.CUT in text,
                f'{what}: the keyless loader got no answer: {text and text[-200:]}')


def with_body(base, body):
    flash = bytearray(base)
    flash[full.BODY:full.BODY + len(body)] = body
    return bytes(flash)


def install(phone, base, image):
    _, layout = universal.check(base)
    apps = b'\xff' * (universal.APPS[1] - universal.APPS[0]) if layout == 'a' else None
    flash = bytearray(base)
    for name, (at, data) in universal.files(image, 'FW89-test_SGOLD', apps).items():
        if at == full.START:
            phone.reached(bytes(flash), 'before the Start')
            print("install: with the firmware but the stock's start a loader gets in", flush=True)
        flash[at:at + len(data)] = data
    phone.runs(bytes(flash), 'install')


def refused(phone, base, image):
    piece = image[:contract.SECTOR]
    ours = bytearray(base)
    ours[full.START:full.BOOT_END] = piece
    body, old = image[full.BODY - full.START:], older(image)
    end = -(-HALF // contract.SECTOR) * contract.SECTOR
    cut = body[:HALF - 0x4000] + b'\xff' * (end - HALF + 0x4000) + old[end:]
    before = bytearray(linked(image))
    before[contract.CONTRACT:contract.CONTRACT + 8] = b'\xff' * 8
    unknown = bytearray(body)
    struct.pack_into('<H', unknown, contract.CONTRACT + 4, contract.BODY_FORMAT + 1)
    none = 'no firmware at A0840000'
    for what, data, why in (("the stock's code", None, none),
                            ('erased flash', b'\xff' * (full.LIMIT - full.BODY), none),
                            ('an FW89 from before the Start', bytes(before), none),
                            ('a cut firmware', cut, 'the firmware is incomplete'),
                            ('an unknown header', bytes(unknown), 'this firmware needs a newer Start')):
        phone.refuses(bytes(ours) if data is None else with_body(ours, data), why, what)


def alone(phone, base, image):
    old = older(image)
    flash = bytearray(with_body(base, old))
    flash[full.START:full.BOOT_END] = image[:contract.SECTOR]
    phone.runs(bytes(flash), 'an older FW89', '1d01d00')
    at, data = universal.files(image, 'FW89')['FW89_Firmware_From_0084.bin']
    git = f'{struct.unpack_from("<I", image, full.BODY - full.START + 0x4C)[0]:08x}'
    phone.runs(with_body(flash, data), 'the firmware file alone over it', git[:7])


def newer(phone, base, image):
    want = contract.START_NUMBER + 1
    flash = bytearray(with_body(base, contract.seal(linked(image), want)))
    flash[full.START:full.BOOT_END] = image[:contract.SECTOR]
    phone.start(bytes(flash), '--rw')
    try:
        phone.wait(r'^fw89_main: ui 0', 'newer')
        phone.wait(rf'start: Start {contract.START_NUMBER}, this firmware wants {want}', 'newer', 30)
        emu.phone_sleep(phone.name, 4)
        shot = ROOT / 'build' / f'sgold-start-newer-{phone.board}.png'
        run(*EMU, 'shot', phone.name, shot)
    finally:
        phone.stop()
    print(f'newer: logged, screen in {shot.relative_to(ROOT)}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--board', required=True)
    parser.add_argument('--case', action='append', choices=CASES)
    parser.add_argument('--name')
    parser.add_argument('--no-build', action='store_true')
    args = parser.parse_args()
    stock = os.environ.get(f'FW89_FULLFLASH_{args.board.upper()}')
    if not stock:
        print(f'skipped: FW89_FULLFLASH_{args.board.upper()} not set')
        sys.exit(77)
    if not args.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176')
    image, base = IMAGE.read_bytes(), Path(stock).read_bytes()
    full.validate_image(image)
    phone = Phone(args.board, args.name or f'sgold-start-{args.board}')
    try:
        for case in args.case or CASES:
            globals()[case](phone, base, image)
    except ValueError as exc:
        print(f'FAIL {args.board}: {exc}')
        sys.exit(1)
    finally:
        phone.flash.unlink(missing_ok=True)
        shutil.rmtree(ROOT / 'build/run' / phone.name, ignore_errors=True)
    print(f'PASS {args.board}: the Start piece: {", ".join(args.case or CASES)}')


if __name__ == '__main__':
    main()
