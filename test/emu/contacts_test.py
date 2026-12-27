#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Contacts (doc/ui/README.md, "Contacts") in the emulator: one typed in, a .vcf file opened from
the card in Files, both there after a restart and the name on an incoming call; then a big file
with photos, which must not keep the UI from its watchdog, as many contacts as the phone holds,
with the times that take, and an export to the card.

test/emu/contacts.walk runs against test/emu/<board>/goldens/contacts-*.png.

  test/emu/contacts_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build]
                            [--update-goldens]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402
import files_test  # noqa: E402
import gen  # noqa: E402
import settings_test  # noqa: E402
import uidemo  # noqa: E402

CARD_MIB = 128  # FAT32 with 1 KiB clusters needs 65525 of them
MAX = 1000
PHOTOS = 40  # contacts with a picture of PHOTO_KIB: just under the 8 MiB an import may have
PHOTO_KIB = 190
GAP_MS = 5000  # the UI thread's longest gap in that import; its watchdog waits 20 s
FIRST_MS = 1500  # the first look at the contacts since the start may delay a call this long


def card(name, *numbers):
    return ''.join(['BEGIN:VCARD\r\nVERSION:3.0\r\n', f'FN:{name}\r\n',
                    *(f'TEL;TYPE=CELL:{n}\r\n' for n in numbers), 'END:VCARD\r\n'])


def photo_card(i):
    line = 'QUJDREVGR0hJSktMTU5PUFFSU1RVVldYWVphYmNkZWZnaGlqa2xtbm9wcXJzdHV2d3h5eGF\r\n '
    return (f'BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Photo {i:03}\r\nPHOTO;ENCODING=b;TYPE=JPEG:' +
            line * (PHOTO_KIB * 1024 // len(line)) +
            f'\r\nTEL;TYPE=CELL:+4479{i:08}\r\nEND:VCARD\r\n')


def make_card(work, out):
    size = CARD_MIB << 20
    with open(out, 'wb') as f:
        f.truncate(size)
        f.write(gen.mbr(size // gen.SECTOR))
    subprocess.run(['mkfs.vfat', '-F', '32', '-S', str(gen.SECTOR), '-s', '2', '-i', gen.VOLUME_ID,
                    '-n', gen.LABEL, '--offset', str(gen.PART_START), str(out),
                    str((size - gen.PART_START * gen.SECTOR) // 1024)],
                   check=True, stdout=subprocess.DEVNULL)
    files_test.mtools(['mmd', '-i', gen.part_spec(out), '::Many'])
    for name, text, folder in (
            ('one.vcf', card('Anna Smith', '+7 916 123-45-67'), ''),
            ('photos.vcf', ''.join(photo_card(i) for i in range(PHOTOS)), 'Many/'),
            ('many.vcf', ''.join(card(f'Person {i:03}', f'+7495{i * 7919 % 10**7:07}',
                                      f'+7812{i * 6007 % 10**7:07}')
                                 for i in range(MAX - 3 - PHOTOS)), 'Many/'),
            ('last.vcf', card('Zoe', '+447700900123'), 'Many/')):
        (work / name).write_text(text, newline='')
        files_test.mtools(['mcopy', '-i', gen.part_spec(out), str(work / name), f'::{folder}'])


class Run(files_test.Run):
    WALK = Path(__file__).resolve().parent / 'contacts.walk'

    def contacts(self, text, timeout=120):
        out = self.cmd(f'contacts {text}', r'contacts: [^\n]*\n', timeout) or ''
        answer = (re.findall(r'contacts: ([^\n]*)\n', out) or ['no answer'])[0]
        print(f'contacts_test: {text}: {answer}', flush=True)
        ms = re.search(r'in (\d+) ms', answer)
        return answer, int(ms.group(1)) if ms else 0

    def count(self, where, want):
        deadline = emu.PhoneDeadline(self.name, 20)
        while True:
            answer = self.contacts('count')[0]
            if answer.startswith(f'{want} in'):
                return True
            if deadline.expired():
                return self.fail(where, f'{answer}, want {want} contacts')
            emu.phone_sleep(self.name, 1)

    def action(self, where, op, arg):
        if op == 'restart':
            failures = []
            settings_test.restart(self.phone, failures, where)
            self.failures += failures
            return not failures
        if op == 'count':
            return self.count(where, arg)
        if op == 'find':
            number, _, name = arg.partition(' ')
            want = f'find {int(bool(name))} "{name}"'
            answer = self.contacts(f'find {number}')[0]
            return answer.startswith(want) or self.fail(where, f'{answer}, want {want}')
        if op == 'photos':
            self.cmd('wdt reset', r'wdt: reset\n')
            answer = self.contacts('import /card/Many/photos.vcf', 900)[0]
            out = self.cmd('wdt', r'wdt: done\n') or ''
            gap = re.search(r'wdt: ui longest (\d+) of', out)
            print(f'contacts_test: the UI\'s longest gap: {gap[1] if gap else "?"} ms', flush=True)
            if not answer.startswith(f'import 0, {PHOTOS} added'):
                return self.fail(where, answer)
            return bool(gap) and int(gap[1]) < GAP_MS or \
                self.fail(where, f'the UI thread gave no heartbeat for {gap[1] if gap else "?"} ms')
        if op == 'many':
            many = self.contacts('import /card/Many/many.vcf')[0]
            ok = f'import 0, {MAX - 3 - PHOTOS} added' in many and \
                'import 0, 1 added' in self.contacts('import /card/Many/last.vcf')[0]
            return ok and self.count(where, MAX) or self.fail(where, 'not all contacts imported')
        if op == 'timing':
            # From the console command to the call screen, for the first look at the contacts since
            # the start, which reads the file, and for the next.
            times = []
            for number in ('+447700900123', '+74950007919'):
                begin = emu.phone_us(self.name)
                if err := self.phone.command(f'ui-status call=incoming number={number}'):
                    return self.fail(where, err)
                times.append((emu.phone_us(self.name) - begin) // 1000)
                self.phone.command('ui-status call=none')
            print(f'contacts_test: with {MAX} contacts the first call took {times[0]} ms, the next '
                  f'{times[1]} ms', flush=True)
            ok = '"Zoe"' in self.contacts('find +447700900123')[0]
            return ok and times[0] - times[1] <= FIRST_MS or \
                self.fail(where, f'the first call took {times[0]} ms or has no name')
        if op == 'exported':
            path = '/card/contacts-20261207.vcf'
            deadline = emu.PhoneDeadline(self.name, 60)
            while not deadline.expired():
                out = self.cmd(f'card sum {path}', r'card: (sum [^\n]*|FAIL[^\n]*)\n') or ''
                if 'card: sum' in out:
                    print(f'contacts_test: {out.strip().splitlines()[-1]}', flush=True)
                    return True
                emu.phone_sleep(self.name, 1)
            return self.fail(where, f'no {path}')
        return self.fail(where, f'unknown action @{op}')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: contacts-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the walk\'s screenshots as the goldens')
    a = p.parse_args()
    name = a.name or f'contacts-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'contacts_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    work = ROOT / 'build' / f'{a.board}-debug' / f'{name}-test'
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board,
                    '--debug'])
    shutil.rmtree(work, ignore_errors=True)
    data = work / 'data'
    data.mkdir(parents=True)
    flash = work / 'flash.bin'
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--base', Path(base).resolve(), '--data-dir', data, '--out', flash])
    img = work / 'card.img'
    make_card(work, img)
    run = Run(a, name, {})
    try:
        if not files_test.start(name, a.board, flash, img):
            run.failures.append('no "fw89_main: ui" at boot')
        else:
            run.walk()
    finally:
        uidemo.emu_ok('stop', name)
    (run.rundir / 'sdcard.img').unlink(missing_ok=True)
    shutil.rmtree(work, ignore_errors=True)
    for f in run.failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not run.failures else "FAIL"} {a.board}: contacts-test')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
