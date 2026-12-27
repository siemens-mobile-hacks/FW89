# SPDX-License-Identifier: MIT
"""update_test.py's cases for the SGOLD phones (doc/updates.md "SGOLD"): the debug image over a copy
of the phone's stock, the update made by tools/sgold/update.py, and the stock's restart at the end
(tools/re/stock_restart.py's steps), after which the phone starts from the flash as it was left. The emulated S1D13716 has no card controller (doc/emu-gaps/2026-12-13-s66-mmc.md), so
the files lie in the phone.

  --case data      in the stock's FFS, FW89's /data beside a stock
  --case disk      on FW89's own disk (D116), with a file for the apps area too, together larger
                   than the updater's memory
  --case refused   contents that don't match their CRC: the updater writes nothing; and files the
                   dialog refuses: another image, no layout, another layout, a place outside

The flash is copied when the updater takes over, so the comparison shows only the updater's writes.
"""
import hashlib
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / 'tools'), str(ROOT / 'tools/re')]
import emu  # noqa: E402
import stock_restart  # noqa: E402
import upd89  # noqa: E402
from boardgen import boardgen  # noqa: E402
from sgold import full, layout_plan, update  # noqa: E402

stock_volumes = full.stock_volumes

SECTOR = 0x20000
LARGE = 6 << 20  # with the firmware more than CACHE_BYTES of os/updater/mem.h
BATTERY = 4150  # mV: the emulator's own is below the level an update needs
OTHER_APPS = 0x500000, 0x1020000  # in the apps area of layouts B, and of A


def regions(smap, layout):
    """[(name, start, end)] an update may write on LAYOUT, and of all the rest (offsets)."""
    allowed = [('startup', full.START, full.BOOT_END), ('the body', full.BODY, full.LIMIT),
               *(('the apps area', *r) for r in boardgen.SGOLD_APPS[layout])]
    kept = [(f'{n} {i}', *r) for n, runs in smap.items() for i, r in enumerate(runs)]
    kept.append(('the crash log', *stock_volumes.crashlog(layout)))
    at = 0
    for _, start, end in sorted(allowed, key=lambda r: r[1]):
        if at < start:
            kept.append((f'everything in {at:x}-{start:x}', at, start))
        at = end
    kept.append((f'everything from {at:x}', at, layout_plan.SIZE))
    return allowed, kept


def sgold_test(base_class, failed, old, new):
    """update_test.Test for an SGOLD, on its helpers."""

    class SgoldTest(base_class):
        def __init__(self, a):
            super().__init__(a)
            # The user's keys on the emulated S66 and S65: the left and right soft key, down.
            self.left, self.right, self.down = 'f1', 'f2', 'down'
            self.image = (ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img').read_bytes()

        def new_image(self, name=None):
            """Changed as another build is: a string, more bytes at the end, a new header."""
            image = bytearray(self.image)
            if image.count(old) != 1:
                raise failed(f'{old!r} is not once in the image')
            at = image.index(old)
            image[at:at + len(new)] = new
            image += random.Random(89).randbytes(4096)
            if name:
                image[0x54:0x5C] = name.ljust(8, b'\0')
            struct.pack_into('<I', image, 0x5C, len(image))
            image[0x64:0x84] = bytes(32)
            image[0x64:0x84] = hashlib.sha256(image).digest()
            return bytes(image)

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
                            '1024', 'format', 'tree', tree], check=True, env=env,
                           stdout=subprocess.DEVNULL)
            os.replace(out, flash)

        def boot(self, flash, line, what):
            self.emu('start', self.name, '--device', f'siemens-{self.board}', '--flash', flash,
                     '--serial', '--rw', '--sim', 'none', '--battery', BATTERY,
                     '--trace', 'FLASH*', '--trace-io', 'PMIC,GPIO,EBU,CGU,SCU', '--trace-time')
            self.started(0, line, what)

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
            emu.monitor(self.name, f'pmemsave 0xA0000000 {layout_plan.SIZE:#x} "{path}"')
            return path.read_bytes()

        def restart(self, start, line):
            """The stock's reset, and the start after it. Returns the flash as the updater left it,
            copied while it shows its last screen: the next start writes its log."""
            after = self.copy_flash('after')
            if 'updater: restart' in self.text(start):
                raise failed('the phone restarted before the flash was copied')
            self.wait(r'updater: restart', start, 60, 'the end')
            end = emu.PhoneDeadline(self.name, 30)
            while not (writes := stock_restart.until_reset(stock_restart.writes_of(
                    (self.run_dir / 'trace.log').read_text(errors='replace')))):
                if end.expired():
                    raise failed('no reset')
                time.sleep(0.1)
            problems = stock_restart.problems_of(writes)
            self.check(not problems, f"the stock's restart {problems or ''}")
            self.started(start + len(self.text(start).split('updater: restart')[0]), line,
                         'the next start')
            return after

        def files(self, parts):
            """The refused files: (name, what)."""
            image = self.new_image()
            other = self.new_image(b'99x99')
            low, body = update.parts(image)
            self.pack(self.data / 'other.upd89', [(low[0], other[:SECTOR]),
                                                  (body[0], other[body[0] - low[0]:])])
            self.pack(self.data / 'none.upd89', parts, [])
            self.pack(self.data / 'layout.upd89', parts,
                      [x for x in update.layouts() if x != self.layout])
            self.pack(self.data / 'place.upd89', [(OTHER_APPS[self.layout != 'a'], b'x' * 1000)])
            self.pack(self.data / 'half.upd89', [low])
            (self.data / 'text.upd89').write_text('not a zip\n')
            return (('other', 'another image'), ('none', 'no layout'), ('layout', 'other layouts'),
                    ('place', 'a place outside'), ('half', 'half the firmware'),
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
            whose contents differ now, once each, so none was erased and written back either."""
            trace = (self.run_dir / 'trace.log').read_text(errors='replace')
            reset = next(m for m in stock_restart.WRITE.finditer(trace)
                         if int(m[3], 16) == stock_restart.RST_CON)
            trace = trace[:reset.start()]
            last = trace.rfind('cmd read cfi (98)')
            opened = [int(a, 16) % layout_plan.SIZE
                      for a in re.findall(r'unlock block ([0-9A-F]{8})', trace[last:])]
            changed = [b for b in range(0, layout_plan.SIZE, SECTOR)
                       if before[b:b + SECTOR] != after[b:b + SECTOR]]
            self.check(last >= 0 and opened == changed,
                       f'opened {[hex(b) for b in opened]}, changed {[hex(b) for b in changed]}')

        def compare(self, before, after, parts):
            want = bytearray(before)
            for offset, data in parts:
                want[offset:offset + len(data)] = data
            allowed, kept = regions(boardgen.SGOLD_MAPS[self.layout], self.layout)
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
            smap = boardgen.SGOLD_MAPS
            self.layout = stock_volumes.map_name(self.board, full.stock_map(stock))
            print(f'{self.board}: layout {self.layout}')
            parts = update.parts(self.new_image())
            if self.case == 'disk':
                start, end = boardgen.SGOLD_APPS[self.layout][-1]
                parts.append((start + SECTOR,
                              random.Random(2).randbytes(min(LARGE, end - start - SECTOR))))
            self.pack(self.data / 'new.upd89', parts, [self.layout] if self.case == 'disk' else None)
            refused = ()
            if self.case == 'refused':
                refused = self.files(parts)
                self.damage(self.data / 'new.upd89', full.BODY)
            flash = self.out / 'flash.bin'
            flash.unlink(missing_ok=True)
            full.package(self.board, stock, self.image, flash)
            if self.case == 'disk':
                self.volume(flash, 'FW89', boardgen.SGOLD_DISK[self.layout], self.data)
            else:
                self.volume(flash, 'FFS', smap[self.layout]['FFS'], self.data)
            self.boot(flash, 'start', 'the first start')
            pool = 'sgold: FW89 disk' in self.text()
            self.check(pool == (self.case == 'disk'), f'/data is {"the disk" if pool else "the FFS"}')
            for name, what in refused:
                self.refuse(name, what)
            start = self.install('/data/new.upd89')
            before = self.flash_now(start)
            if self.case == 'refused':
                self.wait(r'updater: FAIL [^\n]*nothing written', start, 300, 'the refusal')
                emu.phone_sleep(self.name, 1)
                self.shot('refused')
                parts, line = [], 'start'
            else:
                self.written(start, 4 if self.case == 'data' else 60, parts)
                line = 'START'
            after = self.restart(start, line)
            self.compare(before, after, parts)
            self.blocks_opened(before, after)
            self.wait(r'powerd: restart worked, reset status 1', start, 60, "FW89's word on it")
            bad = re.search(r'PANIC|Assertion failed|sgold: CFI ', self.text())
            self.check(not bad, 'no fault in it')

    return SgoldTest
