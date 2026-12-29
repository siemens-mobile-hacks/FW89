#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Firmware updates from .upd89 files (doc/updates.md) in the emulator. The update is the board's own
image with one string changed, which the next start prints, and bytes in its last erase block's
padding. Files opens it, the dialog's left key installs it, and FW89 starts again from it.

  --case card      the flash image, the update on the memory card, too large for the updater
                   to keep in RAM (a stored file in the zip that the manifest doesn't use)
  --case data      the same with an ordinary update in /data
  --case dyb       (S75, C81) as data, on the Spansion flash with every sector's DYB set: each written
                   sector is unprotected for its own write only, and protected again after it
  --case ram-card  the RAM-boot payload over the stock firmware: the update replaces it. A second
  --case ram-data  file goes to the apps area; from the card, or copied to the stock's /data first
                   (the S68 has no card slot: there it is in the stock's /data from the start)
  --case refused   an update whose contents don't match their CRC: nothing is written, and the
                   phone starts as before; and files Files refuses with a message
  s66, s65         sgold_update.py's cases: card, data, disk (FW89's own disk), cut and refused

Each checks the flash file afterwards: the update is there, only blocks that differed were written,
and the kept regions and everything else outside /data and EXIT are untouched. Screenshots of the
dialog and of the updater's screen are left in build/check/update-<board>-<case>/.

  test/emu/update_test.py --board el71|e71|s75|s68|c81|s66|s65 --case CASE [--name NAME] [--no-build]
"""
import argparse
import os
import random
import re
import shutil
import subprocess
import sys
import time
import tomllib
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'test/emu'), str(ROOT / 'tools/emu'), str(ROOT / 'tools')]
import emu  # noqa: E402
import upd89  # noqa: E402
from key_log import QEMU_KEYS  # noqa: E402
from ramboot_test import DYB_WRITE, SPEED, UI_UP, boot as ram_boot  # noqa: E402

PY = sys.executable
BASE = 0xA0000000
FW = 0x80000
SGOLD = ('s66', 's65')
# Installation needs at least 30%. With the S68's calibration, 3800 mV can read as 15%.
UPDATE_MV = 4000
OLD, NEW = b'fw89_main: start board', b'fw89_main: START board'
BAD = re.compile(r'up_assert|PANIC|Assertion failed|stack overflow|updater: FAIL|panic', re.I)


class Failed(Exception):
    pass


class Test:
    def __init__(self, a):
        self.board, self.case = a.board, a.case
        self.name = a.name or f'update-{a.board}-{a.case}'
        self.out = ROOT / 'build/check' / f'update-{a.board}-{a.case}'
        self.out.mkdir(parents=True, exist_ok=True)
        self.run_dir = ROOT / 'build/run' / self.name
        self.log = self.run_dir / 'serial.log'
        self.failures = []
        if not (ROOT / f'boards/{a.board}.toml').exists():
            return
        board = tomllib.loads((ROOT / f'boards/{a.board}.toml').read_text())
        self.slot, roles = 'card' in board, board['keys']
        self.left = QEMU_KEYS[roles['soft_left']]
        self.right = QEMU_KEYS[roles['soft_right']]
        self.down = QEMU_KEYS[roles['down']]
        self.core = next((ROOT / f'build/{a.board}').glob('FW89_*_From_0008.bin')).read_bytes()

    def run(self, *cmd):
        print('+', *cmd, flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT, check=False).returncode == 0

    def emu(self, *args):
        return self.run(PY, 'tools/emu/emu.py', *args)

    def text(self, start=0):
        return self.log.read_bytes()[start:].decode('utf-8', 'replace') if self.log.exists() else ''

    def mark(self):
        return self.log.stat().st_size if self.log.exists() else 0

    def wait(self, pattern, start, timeout, what):
        end = emu.PhoneDeadline(self.name, timeout)
        while not end.expired():
            m = re.search(pattern, self.text(start))
            if m:
                return m
            time.sleep(0.2)
        raise Failed(f'{what}: no {pattern!r} within {timeout} s')

    def send(self, line, pattern, timeout=20):
        start = self.mark()
        self.emu('serial', self.name, '--send', line + r'\r')
        self.wait(pattern, start, timeout, line)
        return start

    def check(self, ok, what):
        print(f'{"ok" if ok else "FAIL"} update {self.board} {self.case}: {what}', flush=True)
        if not ok:
            self.failures.append(what)

    def shot(self, what):
        self.emu('shot', self.name, self.out / f'{what}.png')

    # --- The files ---------------------------------------------------------------------------

    def new_core(self):
        core = bytearray(self.core)
        if core.count(OLD) != 1:
            raise Failed(f'{OLD!r} is not once in the image')
        at = core.index(OLD)
        core[at:at + len(NEW)] = NEW
        room = min(len(core) - len(core.rstrip(b'\xff')), 4096)
        if not room:
            raise Failed('the image has no padding')
        core[-room:] = random.Random(89).randbytes(room)
        return bytes(core)

    def make(self, path, parts, **kw):
        files = []
        for offset, data in parts:
            f = self.out / f'part-{offset:x}.bin'
            f.write_bytes(data)
            files.append((offset, f))
        text = 'Changed for the test.\nSecond line.'
        if self.case == 'card':
            text = ('A description as long as it may be. ' * 15)[:500] + '\nLast line.'
        upd89.pack(path, 'FW89 test', '9.9', text, [], files, **kw)

    def damage(self, path, offset=FW):
        """One byte of the firmware's packed data, past what the first look reads."""
        with zipfile.ZipFile(path) as z:
            i = z.getinfo(f'{offset:08x}.bin')
        data = bytearray(path.read_bytes())
        data[i.header_offset + 60 + i.compress_size // 2] ^= 0x10
        path.write_bytes(data)

    # --- The runs ----------------------------------------------------------------------------

    def start_flash(self, flash, card):
        args = ['--sdcard', card] if card else []
        if self.case == 'dyb':
            args += ['--trace', 'FLASH*']
        self.emu('start', self.name, '--device',
                 f'siemens-{self.board}{"+spansion-dyb" if self.case == "dyb" else ""}', '--flash',
                 flash, '--serial', '--rw', '--battery', UPDATE_MV, *args)
        self.wait(r'input: END released', 0, 150, 'the first start')

    def start_ram(self, base, card):
        payload = ROOT / f'build/{self.board}-ram/fw89-{self.board}.bin'
        args = ['--sdcard', card] if card else []
        self.emu('start', self.name, '--device', f'siemens-{self.board}', '--flash', base, '--rw',
                 '--serial', '--wait-serial', '--battery', UPDATE_MV, *args)
        os.environ.setdefault('FW89_RAM_LOADER', str(ROOT / 'third_party/bsp/boot.sh'))
        ram_boot(self.name, payload, SPEED['fw89'], UI_UP, 240, self.failures)
        if self.failures:
            raise Failed('the RAM boot')

    def open(self, path):
        emu.phone_sleep(self.name, 3)
        self.send(f'fw89 files open {path}', r'files: (OK|FAIL)[^\n]*')
        emu.phone_sleep(self.name, 1)

    def install(self, path):
        """Opens PATH and installs it; where the log was."""
        if self.case == 'data':
            self.send('fw89 test-cfg lang=ru', r'test-cfg: OK')
        self.open(path)
        self.shot('dialog')
        if self.case == 'card':
            for _ in range(30):
                self.emu('key', self.name, self.down)
            emu.phone_sleep(self.name, 1)
            self.shot('dialog-end')
        start = self.mark()
        self.emu('key', self.name, self.left)
        emu.phone_sleep(self.name, 1)
        if 'powerd: screen on' in self.text(start):  # the key only lit it
            self.emu('key', self.name, self.left)
        self.wait(r'updater: \w+, \d+ files', start, 60, 'the updater starts')
        return start

    def finish(self, start, blocks_max, parts):
        self.written(start, blocks_max, parts)
        self.wait(r'fw89_main: START board', start, 200, 'the new firmware starts')
        self.wait(r'fw89_main: ui', start, 200, 'its UI starts')
        bad = [x for x in self.text(start).splitlines() if BAD.search(x)]
        self.check(not bad, f'no fault {bad[:1]}')

    def written(self, start, blocks_max, parts):
        self.wait(r'updater: checked', start, 300, 'the update is checked')
        self.shot('writing')
        m = self.wait(r'updater: (\d+) blocks, (\d+) of them already right', start, 900, 'the writes')
        written = int(m[1]) - int(m[2])
        self.check(1 <= written <= blocks_max, f'{written} of {m[1]} blocks written')
        b = self.wait(r'updater: (\d+) bytes written, (\d+) already there', start, 60, 'the counts')
        total = sum(len(data) for _, data in parts)
        self.check(int(b[1]) > 0 and int(b[1]) + int(b[2]) == total,
                   f'{b[1]} bytes written and {b[2]} already there make {total}')
        self.wait(r'updater: done', start, 60, 'the end')
        self.shot('done')

    def compare(self, before, parts):
        """The flash file against BEFORE with PARTS written into it."""
        want, now = bytearray(before), self.flash_file().read_bytes()
        for offset, data in parts:
            want[offset:offset + len(data)] = data
        end = min(r['start'] - BASE for r in self.regions() if r['name'] == 'data')
        self.check(now[:end] == bytes(want[:end]), 'the flash below /data is what it should be')
        for r in self.regions():
            if r['kind'] == 'kept':
                lo, hi = r['start'] - BASE, r['start'] - BASE + r['size']
                self.check(now[lo:hi] == before[lo:hi], f'{r["name"]} untouched')

    def regions(self):
        return tomllib.loads((ROOT / f'boards/{self.board}.toml').read_text())['flash']['region']

    def flash_file(self):
        return self.run_dir / 'flash.bin'

    def flash_boot(self):
        card, data = self.out / 'card', self.out / 'data'
        for d in (card, data):
            d.mkdir(exist_ok=True)
            for f in d.iterdir():
                f.unlink()
        parts = [(FW, self.new_core())]
        on_card = self.slot and self.case not in ('data', 'dyb')
        folder = card if on_card else data
        update = folder / 'new.upd89'
        self.make(update, parts)
        if self.case == 'card':
            with zipfile.ZipFile(update, 'a') as z:
                z.writestr('unused', random.Random(1).randbytes(15 << 20), zipfile.ZIP_STORED)
        if self.case == 'refused':
            shutil.copyfile(update, folder / 'other.upd89')
            (folder / 'text.upd89').write_text('not a zip\n')
            self.damage(update)
            other = bytearray(parts[0][1])
            other[0x54:0x5C] = b'99x99\0\0\0'
            self.make(folder / 'other.upd89', [(FW, bytes(other))])
        flash = self.out / 'flash.bin'
        if not self.run(PY, 'tools/fw89.py', 'flash', '--board', self.board, '--data-dir',
                        data, '--no-samples', '--out', flash):
            raise Failed('the flash was not made')
        before = flash.read_bytes()
        self.start_flash(flash, card if on_card else None)
        if self.case == 'refused':
            for f, what in (('text', 'not an update'), ('other', "another phone's update")):
                self.open(f'/{folder.name}/{f}.upd89')
                self.shot(what.replace(' ', '-').replace("'", ''))
                state = self.text(self.send('fw89 ui-state', r'ui-state: \S+ keys \d+'))
                self.check('+error' in state, f'{what}: refused with a message')
                self.emu('key', self.name, self.right)
                state = self.text(self.send('fw89 ui-state', r'ui-state: \S+ keys \d+'))
                self.check('+error' not in state, f'{what}: the message closes')
        start = self.install(f'/{folder.name}/new.upd89')
        if self.case == 'refused':
            self.wait(r'updater: FAIL [^\n]*nothing written', start, 300, 'the refusal')
            emu.phone_sleep(self.name, 1)
            self.shot('refused')
            self.wait(r'fw89_main: start board', start, 200, 'the old firmware starts')
            parts = []
        else:
            self.finish(start, 2, parts)
        self.emu('stop', self.name)
        self.compare(before, parts)
        if self.case == 'dyb':
            self.check_dyb(before)

    def check_dyb(self, before):
        now, opened, seen = self.flash_file().read_bytes(), None, []
        with (self.run_dir / 'trace.log').open(errors='replace') as trace:
            for line in trace:
                m = DYB_WRITE.search(line.rstrip()) if ' DYB ' in line else None
                if not m or not FW <= int(m[3], 16) < 0x800000:
                    continue
                sector, clear = int(m[3], 16), m[4] == 'unprotected'
                if opened != (None if clear else sector):
                    self.check(False, f'{line.strip()} with {opened} open')
                opened = sector if clear else None
                if clear:
                    seen.append(sector)
        size = 0x20000
        wrote = [s for s in range(FW, 0x800000, size) if now[s:s + size] != before[s:s + size]]
        self.check(opened is None and seen == wrote and wrote,
                   f'DYBs cleared {[hex(s) for s in seen]}, sectors written {[hex(s) for s in wrote]}')

    def on_stock_disk(self, base, update):
        """A copy of BASE with UPDATE in the stock's own /data."""
        flash = self.out / 'stock.bin'
        shutil.copyfile(base, flash)
        # Not at the top: fw89.py's `boardgen` is the module, sgold_update.py's the package.
        from fw89 import build_mksieffs
        board = tomllib.loads((ROOT / f'boards/{self.board}.toml').read_text())
        v, block = board['stock_ffs'][0], board['flash']['block']
        os.environ['SIEFFSIMG_ID_LIMIT'] = str(v['ids'])
        if not self.run(build_mksieffs(), flash, v['start'] - BASE, block, v['blocks'],
                        v['layout'].upper(), v['name'], v['chunk'], 'put', '/new.upd89', update):
            raise Failed("the update did not go into the stock's /data")
        return flash

    def ram(self):
        base = Path(os.environ[f'FW89_FULLFLASH_{self.board.upper()}'])
        card = self.out / 'card'
        card.mkdir(exist_ok=True)
        extra = random.Random(2).randbytes(300000)
        apps = next(r for r in self.regions() if r['kind'] == 'apps')['start'] - BASE
        parts = [(FW, self.new_core()), (apps + 0x20000, extra)]
        self.make(card / 'new.upd89', parts)
        path = '/card/new.upd89'
        if self.slot:
            self.start_ram(base, card)
        else:
            base, path = self.on_stock_disk(base, card / 'new.upd89'), '/data/new.upd89'
            self.start_ram(base, None)
        if self.slot and self.case == 'ram-data':
            self.send('cp /card/new.upd89 /data/new.upd89', r'cp ')
            self.send('echo copied-$?', r'copied-0', 300)
            path = '/data/new.upd89'
        self.finish(self.install(path), 40, parts)
        self.emu('stop', self.name)
        self.compare(base.read_bytes(), parts)

    def main(self):
        try:
            self.ram() if self.case.startswith('ram') else self.flash_boot()
        except Failed as exc:
            self.check(False, exc)
        finally:
            self.emu('stop', self.name)
            if self.log.exists():
                shutil.copyfile(self.log, self.out / 'serial.log')
        print(f'{"FAIL" if self.failures else "PASS"} update {self.board} {self.case}', flush=True)
        return 1 if self.failures else 0


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=('el71', 'e71', 's75', 's68', 'c81', *SGOLD))
    p.add_argument('--case', required=True,
                   choices=('card', 'cut', 'data', 'disk', 'dyb', 'ram-card', 'ram-data', 'refused'))
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true', help='use the existing images')
    p.add_argument('--phone', help='an SGOLD phone in place of the S66: c75, cx75, cf75, sk65')
    a = p.parse_args()
    sgold = a.board in SGOLD
    if a.phone:
        a.board = a.phone
    if (sgold and a.case not in ('card', 'cut', 'data', 'disk', 'refused')) or (
            not sgold and a.case in ('cut', 'disk')):
        p.error(f'no case {a.case} for {a.board}')
    if sgold and not os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}'):
        print(f'skipped: FW89_FULLFLASH_{a.board.upper()} not set')
        return 77
    if sgold and a.case == 'card' and not emu.sd_slot(f'siemens-{a.board}'):
        print(f'skipped: the emulator has no card slot on the {a.board} (doc/emu-gaps/2026-12-13-s66-mmc.md)')
        return 77
    if not a.no_build:
        for ram in ([], ['--ram'])[:2 if a.case.startswith('ram') else 1]:
            subprocess.run([PY, 'tools/fw89.py', 'build', '--board',
                            'sgold' if sgold else a.board, *ram],
                           cwd=ROOT, check=True)
    if sgold:
        from sgold_update import sgold_test
        return sgold_test(Test, Failed, OLD, NEW)(a).main()
    return Test(a).main()


if __name__ == '__main__':
    sys.exit(main())
