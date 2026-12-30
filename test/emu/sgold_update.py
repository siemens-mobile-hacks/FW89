# SPDX-License-Identifier: MIT
"""update_test.py's cases for the SGOLD phones (doc/updates.md "SGOLD"): the image over a copy
of the phone's stock, the update made by tools/sgold/update.py, and the stock's restart at the end
(tools/re/stock_restart.py's steps), after which the phone starts from the flash as it was left.

  --case card      on an MMC card; skipped where the emulated bridge has no card controller
                   (doc/emu-gaps/2026-12-13-s66-mmc.md)
  --case data      in the stock's FFS, FW89's /data beside a stock
  --case disk      on FW89's own disk (D116), with a file for the apps area too, together larger
                   than the updater's memory
  --case refused   contents that don't match their CRC: the updater writes nothing; and files the
                   dialog refuses: another image, no layout, another layout, a place outside, a
                   firmware without its header for the Start piece or for a newer Start
  --case cut       as data, the power gone after some of the body's blocks: the Start refuses it and
                   the phone switches off; the firmware file by cable then starts, /data as it was

The flash is copied when the updater takes over, so the comparison shows only the updater's writes.
The Start piece is in every update and never among the blocks the updater opens.
"""
from collections import deque
import os
import random
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / 'tools'), str(ROOT / 'tools/re'), str(ROOT / 'test/fixtures/card')]
import emu  # noqa: E402
import gen  # noqa: E402
import stock_restart  # noqa: E402
import upd89  # noqa: E402
from tools.boardgen import boardgen  # noqa: E402
from sgold import contract, full, universal, update  # noqa: E402

stock_volumes = full.stock_volumes

SECTOR = 0x20000
LARGE = 6 << 20  # with the firmware more than CACHE_BYTES of os/updater/mem.h
BATTERY = 4150  # mV: the emulator's own is below the level an update needs
# With every sector of the Spansion part protected at the start.
DEVICES = {'cf75': 'siemens-cf75+spansion-dyb'}
# What the stock v23 sets at every start, as FW89's does (doc/hw/sgold-flash.md); lost at power-off.
CF75_CONFIG = '1FC0'
OTHER_APPS = 0x500000, 0x1220000  # only in the apps area of layouts B, and of A


def regions(smap, layout, size):
    """[(name, start, end)] an update may write on LAYOUT, and of all the rest (offsets)."""
    allowed = [('startup', full.START, full.BOOT_END), ('the body', full.BODY, full.LIMIT),
               *(('the apps area', *r) for r in boardgen.SGOLD_APPS[layout])]
    kept = [(f'{n} {i}', *r) for n, runs in smap.items() for i, r in enumerate(runs)]
    kept.append(('EXIT', *boardgen.SGOLD_EXIT[layout]))
    at = 0
    for _, start, end in sorted(allowed, key=lambda r: r[1]):
        if at < start:
            kept.append((f'everything in {at:x}-{start:x}', at, start))
        at = end
    kept.append((f'everything from {at:x}', at, size))
    return allowed, kept


class UpdateTrace:
    """Scan the flash and register log together, stopping at the updater's first reset.
    A disk update can produce several GiB of trace before it restarts."""

    def __init__(self, amd, size):
        self.amd, self.size = amd, size
        self.probed = False
        self.opened, self.closed = [], []
        self.config, self.other = set(), None

    def read(self, lines):
        # The stock check needs the final reset sequence and the earlier watchdog and
        # PMIC writes. The SCU watchdog's password writes are ignored in that sequence.
        sr = stock_restart
        tail = deque(maxlen=len(sr.TAIL) + len(sr.CS2))
        earlier = []
        probe = 'CFI query mode' if self.amd else 'cmd read cfi (98)'
        for line in lines:
            if 'WRITE[' in line:
                for write in sr.writes_of(line):
                    if write[2] == sr.WDTCON0:
                        continue
                    if len(tail) == tail.maxlen:
                        first = tail[0]
                        if first[2] == sr.PM_WADOG or first[1] == 'PMIC' and first[2] == 0x0E:
                            earlier.append(first)
                    tail.append(write)
                    if write[2] == sr.RST_CON:
                        return earlier + list(tail)
            if probe in line:
                self.probed = True
                self.opened.clear()
                self.closed.clear()
            if 'unlock block' in line or 'DYB' in line:
                for addr, protected in re.findall(r'(?:unlock block|DYB) ([0-9A-F]{8})(: protected)?', line):
                    (self.closed if protected else self.opened).append(int(addr, 16) % self.size)
            if self.amd:
                if not self.other and ('PPB' in line or 'lock register' in line or 'password' in line):
                    self.other = line.rstrip()
                if 'configuration register:' in line:
                    self.config.update(re.findall(r'configuration register: ([0-9A-F]+)', line))
        return None


def sgold_test(base_class, failed, old, new):
    """update_test.Test for an SGOLD, on its helpers."""

    class SgoldTest(base_class):
        def __init__(self, a):
            super().__init__(a)
            # The user's keys on the emulated S66 and S65: the left and right soft key, down.
            self.left, self.right, self.down = 'f1', 'f2', 'down'
            self.image = (ROOT / 'build/sgold/fw89-sgold.img').read_bytes()

        def new_image(self, name=None, needs=contract.NEEDS_START, extra=4096, small=False):
            """Changed as another build is: a string, more bytes at the end, a new header. SMALL: mostly
            zeros, so that many of them fit on the disk."""
            at = full.BODY - full.START
            body = bytearray(self.image[at:-contract.TAIL])
            if body.count(old) != 1:
                raise failed(f'{old!r} is not once in the image')
            text = body.index(old)
            body[text:text + len(new)] = new
            body += random.Random(89).randbytes(extra)
            if small:
                body[0x10000:] = bytes(len(body) - 0x10000)
            if name:
                body[0x54:0x5C] = name.ljust(8, b'\0')
            return self.image[:at] + contract.seal(body, needs)

        def pack(self, path, parts, layouts=None):
            upd89.pack(path, 'FW89 test', '9.9', 'Changed for the test.\nSecond line.', [], parts,
                       update.layouts() if layouts is None else layouts)

        def volume(self, flash, name, runs, tree):
            """FLASH with a fresh volume NAME over RUNS that holds TREE."""
            from files_bench import sieffsimg
            offsets = [b for start, end in runs for b in range(start, end, SECTOR)]
            data = bytearray(flash.read_bytes())
            for start, end in runs:
                data[start:end] = b'\xff' * (end - start)
            flash.write_bytes(data)
            blocks, out = self.out / 'blocks', self.out / 'volume.bin'
            blocks.write_text(''.join(f'{b:x}\n' for b in offsets))
            out.unlink(missing_ok=True)
            env = {k: v for k, v in os.environ.items() if not k.startswith('SIEFFSIMG_')}
            env.update(SIEFFSIMG_MAP=str(blocks), SIEFFSIMG_SGOLD_OUT=str(out))
            subprocess.run([sieffsimg(), flash, '0', str(SECTOR), str(len(offsets)), 'SGOLD', name,
                            str(boardgen.SGOLD_CHUNKS.get(self.layout, {}).get(name, 1024)), 'format', 'tree', tree], check=True, env=env,
                           stdout=subprocess.DEVNULL)
            os.replace(out, flash)

        def card(self, folder):
            """An MMC card's image with the files of FOLDER in its root."""
            img = self.out / 'card.img'
            subprocess.run([sys.executable, ROOT / 'test/fixtures/card/gen.py', 'image', img, '--mib', '128'],
                           check=True, stdout=subprocess.DEVNULL)
            subprocess.run(['mcopy', '-i', gen.part_spec(img), *sorted(folder.iterdir()), '::'], check=True)
            return ['--sdcard', img, '--sdcard-type', 'mmc']

        def boot(self, flash, line, what, card=()):
            self.emu('start', self.name, '--device', DEVICES.get(self.board, f'siemens-{self.board}'), '--flash', flash,
                     '--serial', '--rw', '--sim', 'none', '--battery', BATTERY,
                     '--trace', 'FLASH*', '--trace-io', 'PMIC,GPIO,EBU,CGU,SCU', '--trace-time', *card)
            self.started(0, line, what)
            if card:
                self.wait(r'storaged: mounted /card', 0, 60, f'{what}: its card')

        def started(self, start, line, what):
            self.wait(rf'fw89_main: {line} board', start, 120, what)
            self.wait(r'fw89_main: ui 0', start, 120, f'{what}: its UI')
            if not start:  # END switched the phone on
                self.wait(r'input: END released', 0, 120, f'{what}: its keys')

        def flash_now(self, start):
            """The flash as the phone reads it once FW89 has ended and before the first write. The
            emulator's file is behind it: it still lacks FW89's last lines of the log."""
            self.wait(r'updater: chip', start, 60, "the updater's first look at the flash")
            data = self.copy_flash('before')
            if 'updater: a0' in self.text(start):
                raise failed('the updater wrote before the flash was copied')
            return data

        def copy_flash(self, name):
            path = self.out / f'{name}.bin'
            path.unlink(missing_ok=True)
            emu.monitor(self.name, f'pmemsave 0xA0000000 {self.size:#x} "{path}"')
            return path.read_bytes()

        def restart(self, start, line):
            """The stock's reset, and the start after it. Returns the flash as the updater left it,
            copied while it shows its last screen: the next start writes its log."""
            after = self.copy_flash('after')
            if 'updater: restart' in self.text(start):
                raise failed('the phone restarted before the flash was copied')
            self.wait(r'updater: restart', start, 60, 'the end')
            end = emu.PhoneDeadline(self.name, 30)
            while True:
                self.trace = UpdateTrace(self.board in DEVICES, self.size)
                with (self.run_dir / 'trace.log').open(errors='replace') as log:
                    writes = self.trace.read(log)
                if writes:
                    break
                if end.expired():
                    raise failed('no reset')
                time.sleep(0.1)
            problems = stock_restart.problems_of(writes)
            self.check(not problems, f"the stock's restart {problems or ''}")
            self.started(start + len(self.text(start).split('updater: restart')[0]), line,
                         'the next start')
            return after

        def files(self):
            """The refused files: (name, what)."""
            parts = low, body = update.parts(self.new_image(small=True))
            for name, data in (('other', self.new_image(b'99x99', small=True)),
                               ('newer', self.new_image(needs=contract.START_NUMBER + 1, small=True)),
                               ('bare', self.image[:body[0] - low[0]] + b'\xff' * 0x10000)):
                self.pack(self.data / f'{name}.upd89', [low, (body[0], data[body[0] - low[0]:])])
            self.pack(self.data / 'none.upd89', parts, [])
            self.pack(self.data / 'layout.upd89', parts,
                      [x for x in update.layouts() if x != self.layout])
            self.pack(self.data / 'place.upd89', [(OTHER_APPS[self.layout != 'a'], b'x' * 1000)])
            self.pack(self.data / 'half.upd89', [low])
            (self.data / 'text.upd89').write_text('not a zip\n')
            return (('other', 'another image'), ('none', 'no layout'), ('layout', 'other layouts'),
                    ('place', 'a place outside'), ('half', 'half the firmware'),
                    ('newer', 'a firmware for a newer Start'), ('bare', 'a body without a header'),
                    ('text', 'not an update'))

        def refuse(self, name, what):
            self.open(f'/data/{name}.upd89')
            self.shot(f'refused-{name}')
            state = self.text(self.send('fw89 ui-state', r'ui-state: \S+ keys \d+'))
            self.check('+error' in state, f'{what}: refused with a message')
            self.emu('key', self.name, self.right)
            state = self.text(self.send('fw89 ui-state', r'ui-state: \S+ keys \d+'))
            self.check('+error' not in state, f'{what}: the message closes')

        def blocks_opened(self, before, after):
            """The blocks unlocked since the updater's probe, from the flash model's trace: those
            whose contents differ now, once each, so none was erased and written back either. On a
            Spansion part each is protected again before the next."""
            trace = self.trace
            if trace.amd:
                self.check(trace.closed == trace.opened, f'protected again {[hex(b) for b in trace.closed]}')
                self.check(not trace.other, f'only DYBs are written{": " + trace.other if trace.other else ""}')
                self.check(trace.config == {CF75_CONFIG}, f'configuration register {trace.config}, the stock\'s')
            changed = [b for b in range(0, self.size, SECTOR)
                       if before[b:b + SECTOR] != after[b:b + SECTOR]]
            self.check(trace.probed and trace.opened == changed,
                       f'opened {[hex(b) for b in trace.opened]}, changed {[hex(b) for b in changed]}')

        def cut(self, start):
            """The power gone in the middle of the body; the flash as it was then."""
            self.wait(r'updater: a0[0-9a-f]{6} [^\n]*written[^\n]*\n(?:[^\n]*\n)*?[^\n]*updater: a0[0-9a-f]{6} [^\n]*written',
                      start, 300, 'two blocks written')
            pid = int((self.run_dir / 'pid').read_text())
            os.kill(pid, signal.SIGKILL)
            while Path(f'/proc/{pid}').exists():
                time.sleep(0.05)
            self.check('updater: done' not in self.text(start), 'cut before the end')
            data = self.flash_file().read_bytes()
            self.emu('stop', self.name)
            return data

        def repair(self, cut, image):
            """What a user sees after the cut, and the way out of it."""
            self.check(cut[full.START:full.BOOT_END] == image[:SECTOR], 'the Start is untouched')
            try:
                contract.check_body(cut[full.BODY:full.START + len(image)])
                self.check(False, 'the cut firmware is not whole')
            except ValueError:
                pass
            flash = self.out / 'cut.bin'
            flash.write_bytes(cut)
            self.emu('start', self.name, '--device', DEVICES.get(self.board, f'siemens-{self.board}'),
                     '--flash', flash, '--serial', '--sim', 'none', '--battery', BATTERY)
            pid = int((self.run_dir / 'pid').read_text())
            end = emu.PhoneDeadline(self.name, 20)
            while Path(f'/proc/{pid}').exists() and not end.expired():
                time.sleep(0.1)
            self.check('the firmware is incomplete, switching off' in self.text() and
                       not Path(f'/proc/{pid}').exists(), 'the Start refuses it and switches off')
            self.emu('stop', self.name)
            at, data = universal.files(image, 'FW89')['FW89_Firmware_From_0084.bin']
            flash.write_bytes(cut[:at] + data + cut[at + len(data):])
            self.boot(flash, 'START', 'the start after the repair')
            self.send('fw89 fs ls /data', r'fs: ls new\.upd89')

        def compare(self, before, after, parts):
            want = bytearray(before)
            for offset, data in parts:
                want[offset:offset + len(data)] = data
            allowed, kept = regions(boardgen.SGOLD_MAPS[self.layout], self.layout, len(before))
            for name, start, end in kept:
                self.check(after[start:end] == before[start:end], f'{name} untouched')
            for name, start, end in allowed:
                self.check(after[start:end] == want[start:end], f'{name} is what it should be')
            self.check(after == bytes(want), 'and so is every byte of the flash')

        def flash_boot(self):
            self.data = self.out / 'data'
            shutil.rmtree(self.data, ignore_errors=True)
            self.data.mkdir()
            stock = Path(os.environ[f'FW89_FULLFLASH_{self.board.upper()}']).read_bytes()
            self.size = len(stock)
            smap = boardgen.SGOLD_MAPS
            self.layout = stock_volumes.map_name(self.board, full.stock_map(stock))
            print(f'{self.board}: layout {self.layout}')
            # Several whole blocks more to write, so that the cut falls between two.
            room = (full.LIMIT - full.START - len(self.image)) // SECTOR * SECTOR
            image = self.new_image(extra=min(0x60000, room) if self.case == 'cut' else 4096)
            parts = update.parts(image)
            if self.case == 'disk':
                start, end = boardgen.SGOLD_APPS[self.layout][-1]
                parts.append((start + SECTOR,
                              random.Random(2).randbytes(min(LARGE, end - start - SECTOR))))
            self.pack(self.data / 'new.upd89', parts, [self.layout] if self.case == 'disk' else None)
            refused = ()
            if self.case == 'refused':
                refused = self.files()
                self.damage(self.data / 'new.upd89', full.BODY)
            flash = self.out / 'flash.bin'
            flash.unlink(missing_ok=True)
            full.package(self.board, stock, self.image, flash)
            if self.case == 'disk':
                self.volume(flash, 'FW89', boardgen.SGOLD_DISK[self.layout], self.data)
            elif self.case != 'card':
                self.volume(flash, 'FFS', smap[self.layout]['FFS'], self.data)
            card = self.card(self.data) if self.case == 'card' else ()
            self.boot(flash, 'start', 'the first start', card)
            pool = 'sgold: FW89 disk' in self.text()
            self.check(pool == (self.case == 'disk'), f'/data is {"the disk" if pool else "the FFS"}')
            for name, what in refused:
                self.refuse(name, what)
            start = self.install('/card/new.upd89' if card else '/data/new.upd89')
            if self.case == 'cut':
                self.repair(self.cut(start), image)
                return
            before = self.flash_now(start)
            if self.case == 'refused':
                self.wait(r'updater: FAIL [^\n]*nothing written', start, 300, 'the refusal')
                emu.phone_sleep(self.name, 1)
                self.shot('refused')
                parts, line = [], 'start'
            else:
                self.written(start, 60 if self.case == 'disk' else 4, parts)
                line = 'START'
            after = self.restart(start, line)
            self.compare(before, after, parts)
            self.blocks_opened(before, after)
            self.wait(r'powerd: restart worked, reset status 1', start, 60, "FW89's word on it")
            bad = re.search(r'PANIC|Assertion failed|sgold: CFI ', self.text())
            self.check(not bad, 'no fault in it')

    return SgoldTest
