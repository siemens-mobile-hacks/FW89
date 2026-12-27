#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance runs of the memory card (doc/hw/mmci.md) in the emulator, for one board.

Builds FW89's debug image (unless --no-build) and the card fixtures (test/fixtures/card/gen.py),
then runs, each on a fresh boot:
  nocard   no --sdcard: "storaged: no card" before "fw89_main: bus OK", /card absent,
           "fw89 card info" says none, no FAIL or error line;
  dir      a directory card (emulator vvfat): /card mounted; the top level, the Cyrillic and CJK
           directories and the 120-file directory listed with the host's names and sizes; every
           file outside many/ (and two inside) checksummed by "fw89 card sum" against the
           manifest; read throughput through FAT (the 4 MiB bench.dat) and raw ("fw89 card
           raw"); then hot plug: SD_SLOT inserted false -> /card goes, true -> /card back with a
           new card generation, a file reads again;
  image    a 128 MiB FAT32 image with an MBR: the names stored as plain 8.3 entries without a
           long-name entry (gen.SHORT_ONLY, among them full-length 8.3 names such as
           fullname.dat) listed; a 5 MiB file, a Cyrillic-named file and a full-length 8.3 name
           written by "fw89 fs write"; the instance stopped and the image booted again: all three
           read back ("fw89 fs check") and the original files checksummed; on the host
           fsck.vfat -n passes on the image and the 5 MiB file copied out with mtools equals the
           expected bytes. The debug command thread's stack high-water mark ("fw89 stack") must
           stay below 3/4 after these commands.
  mmc      the image step with the 128 MiB image as an MMC card (byte addressing): QEMU's eMMC
           model attached to the MCI's card bus with -device; storaged must report "mmc" at
           12 MHz with RCA 1 (doc/hw/mmci.md facts 21-27);
  mmchc    the same with a 4 GiB image: an MMC card in sector mode, its capacity from EXT_CSD.
  format   Settings' "Format card" ("fw89 card format") on a 128 MiB card with files and on a 4 GiB
           card: /card comes back empty; files written after it are read back after a reboot;
           fsck.vfat -n finds the FAT type for the size and nothing to repair. The 4 GiB card is
           pulled during a first format: that one fails, the card is unusable when it is back, and
           the next format makes it usable;
  full     an empty 8 MiB card formatted, then filled until a write fails: the files written before read back, the failed
           one can be deleted, its space is usable again; fsck.vfat -n clean;
  pull     the card pulled during writes: the write fails, /card goes; back in the slot it is mounted
           again, the other files are whole and a new one can be written;
  cut      the phone's power cut during writes and format: every start afterwards mounts the
           card, the files that were there before and those a finished write left are whole;
  stack    the debug build's stack checks (services/init/src/debug_cmd.h): "fw89 stack fill 4096"
           prints the high-water warning and the phone goes on; "fw89 stack fill 128" reaches
           into the CONFIG_STACKCHECK_MARGIN bytes and the margin check stops the phone
           ("PANIC stack overflow: <thread> ...", NuttX patch 0008).
The SGOLD phones (s66, s65, sp65, cx75, m75) have a slot for MMC behind their display bridge: they
do nocard, mmc, mmchc, format and the last three. One whose card slot the emulator doesn't have
(doc/emu-gaps/2026-12-13-s66-mmc.md) is skipped.
Prints "throughput: ...", "hotplug: ..." and "stack: ..." lines, then "PASS <board>: card" or FAIL lines. Every
instance is stopped.

  test/emu/card_test.py --board el71|s75|s66|... [--name N] [--no-build] [--only STEP[,STEP]]
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time
import zlib
from pathlib import Path

import data_image

ROOT = Path(__file__).resolve().parents[2]
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]
FW89 = [sys.executable, str(ROOT / 'tools/fw89.py')]
FW89IMG = str(ROOT / 'tools/fw89img/fw89img')
GEN = [sys.executable, str(ROOT / 'test/fixtures/card/gen.py')]
STEPS = ('nocard', 'dir', 'image', 'mmc', 'mmchc', 'format', 'stack', 'full', 'pull', 'cut')
SGOLD = ('s66', 's65', 'sp65', 'cx75', 'm75')
SGOLD_STEPS = ('nocard', 'mmc', 'mmchc', 'format', 'full', 'pull', 'cut')
BIG = ('/card/big5.dat', 5 << 20, 77)
CYRILLIC = ('/card/Документы/запись.dat', 33333, 78)
FULL83 = ('/card/fullwrit.dat', 4000, 79)
SLOT = '/machine/peripheral/SD_SLOT'
CGU_CON3 = 0xF45000B4
MMCI_CLKSEL_DISABLE = 3 << 8  # both bits of the field

sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
import gen  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
from emu import PhoneDeadline, sd_slot  # noqa: E402
sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402


class Failure(Exception):
    pass


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    return subprocess.run([str(c) for c in cmd], cwd=ROOT, check=True, **kw)


def emu(*args, check=True):
    r = subprocess.run(EMU + [str(a) for a in args], cwd=ROOT, capture_output=True, text=True)
    if check and r.returncode:
        raise Failure(f'emu.py {args[0]} {args[1]}: {(r.stdout + r.stderr).strip()[-300:]}')
    return r


class Phone:
    def __init__(self, a, flash):
        self.a = a
        self.flash = flash
        self.name = a.name or f'card-{a.board}'
        self.run_dir = ROOT / 'build/run' / self.name
        self.running = False
        self.sgold = a.board in SGOLD

    def serial(self):
        p = self.run_dir / 'serial.log'
        if not p.exists():
            return ''
        return p.read_text(encoding='utf-8', errors='replace').replace('\r', '')

    def wait(self, pos, pattern, timeout=120):
        """Waits for pattern in the console output after pos; returns the match."""
        end = PhoneDeadline(self.name, timeout)
        while True:
            m = re.search(pattern, self.serial()[pos:])
            if m:
                return m
            if end.expired():
                raise Failure(f'no {pattern!r} within {timeout} s')
            time.sleep(0.2)

    def boot(self, card=None, mmc=None):
        """card: --sdcard DIR|IMG (emu.py copies an image); mmc: an image used in place as an
        MMC card (QEMU's eMMC model on the MCI's card bus)."""
        args = ['start', self.name, '--device', f'siemens-{self.a.board}', '--flash', self.flash,
                '--serial']
        if self.sgold:
            args += ['--rw', '--sim', 'none']
        if card:
            args += ['--sdcard', card]
        if mmc and self.sgold:
            args += ['--sdcard', mmc, '--sdcard-type', 'mmc']
        elif mmc:
            args += ['--', '-drive', f'if=none,id=mmc0,format=raw,file={Path(mmc).resolve()}',
                     '-device', 'emmc,drive=mmc0,bus=CARD']
        emu(*args)
        self.running = True
        self.wait(0, r'fw89_main: bus (OK|FAIL)')
        # The phone starts with END held (ONLINE). Its "input: END released" line, printed
        # whenever the key comes up, could split a command's answer line.
        out = self.serial()
        if 'END held at start' in out and 'END released' not in out:
            emu('key', self.name, 'f4:120')
            self.wait(len(out), r'input: END released\r?\n', 30)
        if self.sgold:  # its storage starts after the UI
            self.wait(0, r'storaged: (no card answered|card unusable|mount(ed| failed))[^\n]*\n')
        return self.serial()

    def card(self, written):
        """The card's image after a run: the emulator's copy, or the image itself."""
        return self.run_dir / 'sdcard.img' if self.sgold else written

    def stop(self):
        if self.running:
            emu('stop', self.name, check=False)
            self.running = False

    def cut(self):
        """The power goes: nothing runs any more, and the card keeps what has reached it."""
        emu('mon', self.name, 'stop')
        self.stop()

    def cmd(self, line, done, timeout=120):
        """Sends "fw89 line" and returns the console output from the send to the done line."""
        pos = len(self.serial())
        emu('serial', self.name, '--send', f'fw89 {line}\\r')
        self.wait(pos, rf'(?:{done}|(?:fs|card): FAIL[^\n]*)\n', timeout)
        return self.serial()[pos:]

    def ls(self, path):
        out = self.cmd(f'fs ls {path}', 'fs: ls done')
        if 'fs: FAIL' in out:
            raise Failure(f'fs ls {path}: {re.search(r"fs: FAIL[^\n]*", out).group(0)}')
        return {m[0]: int(m[1]) for m in re.findall(r'^fs: ls (.+) (\d+)$', out, re.M)
                if m[0] not in ('.', '..')}

    def sum(self, path):
        out = self.cmd(f'card sum {path}', r'card: sum [^\n]*')
        m = re.search(r'card: sum (\d+) ([0-9A-F]{8}) us (\d+) kib/s (\d+)', out)
        if not m:
            raise Failure(f'card sum {path}: {out.strip()[-120:]}')
        return int(m[1]), m[2], int(m[3]), int(m[4])

    def stack(self, args=''):
        """(used, size) of the debug command thread's stack after "fw89 stack [args]"."""
        out = self.cmd(f'stack {args}'.strip(), r'fw89: stack (?:\d+ of \d+|unknown)')
        m = re.search(r'fw89: stack (\d+) of (\d+)\n', out)
        if not m:
            raise Failure(f'fw89 stack {args}: {out.strip()[-120:]}')
        return int(m[1]), int(m[2])

    def info(self):
        out = self.cmd('card info', r'card: info [^\n]*')
        return dict(re.findall(r'(\S+) (\S+)', re.search(r'card: info (.*)', out).group(1)))


def expect_tree(manifest, prefix):
    """{name: size} of the entries directly in prefix ('' = the root); directories size 0."""
    out = {}
    for e in manifest:
        rel = e['path'][len(prefix):] if e['path'].startswith(prefix) else None
        if rel is None:
            continue
        head, _, rest = rel.partition('/')
        out[head] = 0 if rest else e['size']
    return out


def check_files(phone, manifest, label):
    checked = 0
    for e in manifest:
        if e['path'].startswith('many/') and e['path'] not in (
                'many/file number 000.dat', 'many/file number 119.dat'):
            continue
        size, crc, _, _ = phone.sum('/card/' + e['path'])
        if (size, crc) != (e['size'], e['crc32']):
            raise Failure(f'{label}: {e["path"]}: size {size} crc {crc}, expected {e["size"]} '
                          f'{e["crc32"]}')
        checked += 1
    return checked


def card_clock_stops(phone):
    """The controller's clock is off soon after the last transfer, with the card still mounted."""
    end = PhoneDeadline(phone.name, 5)
    while True:
        out = emu('mon', phone.name, 'xp', '/1wx', hex(CGU_CON3)).stdout
        value = int(re.search(r':\s*0x([0-9a-f]+)', out)[1], 16)
        if value & MMCI_CLKSEL_DISABLE == MMCI_CLKSEL_DISABLE:
            break
        if end.expired():
            raise Failure(f'the card controller still has its clock: CGU_CON3 {value:#x}')
        time.sleep(0.2)
    if phone.info()['state'] != 'mounted':
        raise Failure('the card is gone after its clock stopped')


def step_nocard(phone, work):
    log = phone.boot()
    main = len(log) if phone.sgold else log.index('fw89_main: bus')
    if not re.search(r'storaged: no card answered \(cd (high|low)\)\n', log[:main]):
        raise Failure('nocard: no "storaged: no card" before "fw89_main: bus OK"')
    bad = [ln for ln in log.splitlines() if re.search(r'FAIL|rror|storaged: (card|mount)', ln)]
    if bad:
        raise Failure(f'nocard: {bad[0]}')
    out = phone.cmd('fs ls /card', 'fs: ls done')
    if 'fs: FAIL ls 2' not in out:
        raise Failure(f'nocard: /card exists: {out.strip()[-120:]}')
    info = phone.info()
    if info.get('state') != 'none' or info.get('probes') != '1':
        raise Failure(f'nocard: card info {info}')
    phone.stop()
    print(f'nocard: no card at boot, /card absent, cd {info["cd"]}', flush=True)


def step_dir(phone, work):
    run(GEN + ['dir', work / 'dir'], stdout=subprocess.DEVNULL)
    manifest = json.loads((work / 'dir/manifest.json').read_text())
    log = phone.boot(work / 'dir/card')
    main = log.index('fw89_main: bus')
    if 'storaged: mounted /card' not in log[:main]:
        raise Failure('dir: /card not mounted at boot')

    for d in ('', 'Документы/', 'Документы/Фото/', '音楽/', '中文目录/', 'deep/a/b/c/d/', 'many/'):
        got = phone.ls('/card/' + d.rstrip('/') if d else '/card')
        want = expect_tree(manifest, d)
        if got != want:
            raise Failure(f'dir: /card/{d} lists {sorted(got.items())[:6]}..., expected '
                          f'{sorted(want.items())[:6]}...')
    checked = check_files(phone, manifest, 'dir')
    print(f'dir: names listed as on the host (long, Cyrillic, CJK, 120 in one directory); '
          f'{checked} files match the host CRC-32', flush=True)

    size, _, us, kib = phone.sum('/card/bench.dat')
    out = phone.cmd('card raw 8192', r'card: raw [^\n]*')
    m = re.search(r'card: raw (\d+) us (\d+) kib/s (\d+)', out)
    if not m:
        raise Failure(f'dir: card raw: {out.strip()[-120:]}')
    info = phone.info()
    if info['clock'] != '24000000':
        raise Failure(f'dir: expected a 24 MHz SD clock, got {info["clock"]} Hz')
    print(f'throughput: {phone.a.board} read {kib} KiB/s through FAT ({size} bytes in {us} us), '
          f'raw {m[3]} KiB/s ({int(m[1]) * 512} bytes in {m[2]} us), bus clock '
          f'{info["clock"]} Hz', flush=True)

    for _ in range(3):
        card_clock_stops(phone)
        check_files(phone, manifest[:1], 'after the clock stopped')
    card_clock_stops(phone)
    print('clock: off between transfers', flush=True)

    gen0 = info['gen']
    pos = len(phone.serial())
    emu('mon', phone.name, 'qom-set', SLOT, 'inserted', 'false')
    phone.wait(pos, r'storaged: removed /card \(card gone after a cd edge\)\n')
    phone.wait(pos, r'storaged: no card answered \(cd \w+\)\n')
    out = phone.cmd('fs ls /card', 'fs: ls done')
    if 'fs: FAIL ls 2' not in out:
        raise Failure(f'hotplug: /card still there after removal: {out.strip()[-120:]}')
    pos = len(phone.serial())
    emu('mon', phone.name, 'qom-set', SLOT, 'inserted', 'true')
    phone.wait(pos, r'storaged: mounted /card\n')
    readme = next(e for e in manifest if e['path'] == 'readme.txt')
    if phone.sum('/card/readme.txt')[:2] != (readme['size'], readme['crc32']):
        raise Failure('hotplug: readme.txt differs after reinsertion')
    info = phone.info()
    if info['gen'] == gen0 or info['state'] != 'mounted':
        raise Failure(f'hotplug: card info after reinsertion {info}')
    phone.stop()
    print(f'hotplug: {phone.a.board} removal unmounted /card, reinsertion mounted it again '
          f'(generation {gen0} -> {info["gen"]}, {info["cd-events"]} detect edges)', flush=True)


def copy_sparse(src, dst):
    run(['cp', '--sparse=always', src, dst])


def files(phone):
    """The three files image_cycle writes; every byte of an SGOLD phone's card goes through the CPU."""
    return ((BIG[0], 1 << 20, BIG[2]) if phone.sgold else BIG, CYRILLIC, FULL83)


def image_cycle(phone, work, label, mib, mmc_type=None):
    """Writes two files, reboots, reads everything back, fsck and mtools on the host. With
    mmc_type the image is an MMC card and storaged must name that type."""
    img = work / f'{label}.img'
    run(GEN + ['image', img, '--mib', mib], stdout=subprocess.DEVNULL)
    manifest = json.loads(img.with_suffix('.json').read_text())
    if mmc_type:
        card = work / f'{label}-run.img'
        copy_sparse(img, card)
        log = phone.boot(mmc=card)
        m = re.search(r'storaged: card (\d+) blocks \d+ MiB (\S+) clock (\d+) cid ', log)
        clock = {'s66': 13, 's65': 13, 'sp65': 13, 'cx75': 15, 'm75': 15}.get(phone.a.board, 12)
        if not m or m[2] != mmc_type or int(m[1]) != (mib << 11) or m[3] != f'{clock}000000':
            raise Failure(f'{label}: storaged: {m[0] if m else "no card line"}, expected '
                          f'{mib << 11} blocks {mmc_type} clock {clock}000000')
    else:
        log = phone.boot(img)
    if 'storaged: mounted /card' not in log:
        raise Failure(f'{label}: /card not mounted at boot')
    listed = phone.ls('/card')
    if listed != expect_tree(manifest, ''):
        raise Failure(f'{label}: /card lists {sorted(listed)}')
    missing = [n for n in gen.SHORT_ONLY if n not in listed]
    if missing:
        raise Failure(f'{label}: plain 8.3 entries {missing} not listed')
    for path, size, seed in files(phone):
        out = phone.cmd(f'fs write {path} {size} {seed}', r'fs: write [^\n]*', timeout=600)
        if f'fs: write {path} {size} ok' not in out:
            raise Failure(f'{label}: fs write {path}: {out.strip()[-120:]}')
    phone.stop()
    written = work / f'{label}-written.img'
    copy_sparse(phone.card(card) if mmc_type else phone.run_dir / 'sdcard.img', written)

    log = phone.boot(mmc=written) if mmc_type else phone.boot(written)
    if 'storaged: mounted /card' not in log:
        raise Failure(f'{label}: /card not mounted after the reboot')
    for path, size, seed in files(phone):
        out = phone.cmd(f'fs check {path} {size} {seed}', r'fs: check [^\n]*', timeout=600)
        if f'fs: check {path} ok' not in out:
            raise Failure(f'{label}: after the reboot {path}: {out.strip()[-120:]}')
    checked = check_files(phone, [e for e in manifest if e['path'] != gen.BENCH], label)
    info = phone.info()
    used, size = phone.stack()
    if 'fw89: stack high' in phone.serial() or used > size * 3 // 4:
        raise Failure(f'{label}: the command thread used {used} of {size} bytes of stack')
    phone.stop()
    final = work / f'{label}-final.img'
    copy_sparse(phone.card(written) if mmc_type else phone.run_dir / 'sdcard.img', final)

    r = subprocess.run(GEN + ['fsck', final], cwd=ROOT, capture_output=True, text=True)
    if r.returncode:
        raise Failure(f'{label}: fsck.vfat -n: {(r.stdout + r.stderr).strip()[-300:]}')
    out = work / f'{label}-big5.dat'
    run(GEN + ['get', final, BIG[0][len('/card/'):], out])
    big = files(phone)[0][1]
    if out.read_bytes() != gen.stream(big, BIG[2]):
        raise Failure(f'{label}: the big file copied out with mtools differs')
    kind = f'{mmc_type} card (sdhc {info["sdhc"]} mmc {info["mmc"]}, clock {info["clock"]} Hz), ' \
        if mmc_type else ''
    print(f'{label}: {kind}plain 8.3 entries {", ".join(gen.SHORT_ONLY)} listed and read; '
          f'{big >> 20} MiB, Cyrillic-named and {FULL83[0][len("/card/"):]} files written, read back after '
          f'a reboot, {checked} original files match; command stack {used} of {size}; '
          f'fsck.vfat -n clean; mtools copy matches '
          f'(crc {zlib.crc32(out.read_bytes()):08X})', flush=True)
    for p in (img, written, final, card if mmc_type else None):
        if p:
            p.unlink(missing_ok=True)


def step_image(phone, work):
    image_cycle(phone, work, 'image', 128)


def step_mmc(phone, work):
    image_cycle(phone, work, 'mmc', 128, 'mmc')


def step_mmchc(phone, work):
    image_cycle(phone, work, 'mmchc', 4096, 'mmchc')


def format_card(phone, label):
    out = phone.cmd('card format', r'card: format -?\d+ ms \d+', timeout=600)
    m = re.search(r'card: format (-?\d+) ms (\d+)', out)
    fat = re.search(r'storaged: formatting (FAT\d+), (\d+) clusters of (\d+) KiB', out)
    if not m or m[1] != '0' or not fat or phone.info()['state'] != 'mounted':
        raise Failure(f'{label}: card format: {out.strip()[-200:]}')
    left = phone.ls('/card')
    if left:
        raise Failure(f'{label}: /card still has {sorted(left)}')
    return fat, int(m[2])


def step_format(phone, work):
    for mib, kind in ((128, 'FAT16'), (4096, 'FAT32')):
        label = f'format-{mib}'
        img = work / f'{label}.img'
        run(GEN + ['image', img, '--mib', mib], stdout=subprocess.DEVNULL)
        phone.boot(**{'mmc' if phone.sgold else 'card': img})
        if mib == 4096:
            pos = len(phone.serial())
            emu('serial', phone.name, '--send', 'fw89 card format\\r')
            phone.wait(pos, r'storaged: formatting FAT32')
            emu('mon', phone.name, 'qom-set', SLOT, 'inserted', 'false')
            m = phone.wait(pos, r'card: format (-?\d+) ms')
            if m[1] == '0':
                raise Failure(f'{label}: the card was formatted before it was pulled')
            phone.wait(pos, r'storaged: no card answered')
            pos = len(phone.serial())
            emu('mon', phone.name, 'qom-set', SLOT, 'inserted', 'true')
            phone.wait(pos, r'storaged: mount failed')
        fat, ms = format_card(phone, label)
        if fat[1] != kind:
            raise Failure(f'{label}: formatted as {fat[1]}, expected {kind}')
        for path, size, seed in (CYRILLIC, FULL83):
            path = path.replace('/Документы', '')
            out = phone.cmd(f'fs write {path} {size} {seed}', r'fs: write [^\n]*')
            if f'fs: write {path} {size} ok' not in out:
                raise Failure(f'{label}: fs write {path}: {out.strip()[-120:]}')
        phone.stop()
        written = work / f'{label}-written.img'
        copy_sparse(phone.run_dir / 'sdcard.img', written)
        r = subprocess.run(GEN + ['fsck', written], cwd=ROOT, capture_output=True, text=True)
        if r.returncode or not re.search(rf' 2 files, \d+/{fat[2]} clusters', r.stdout):
            raise Failure(f'{label}: fsck.vfat -n: {(r.stdout + r.stderr).strip()[-300:]}')
        phone.boot(**{'mmc' if phone.sgold else 'card': written})
        for path, size, seed in (CYRILLIC, FULL83):
            path = path.replace('/Документы', '')
            out = phone.cmd(f'fs check {path} {size} {seed}', r'fs: check [^\n]*')
            if f'fs: check {path} ok' not in out:
                raise Failure(f'{label}: after the reboot {path}: {out.strip()[-120:]}')
        phone.stop()
        print(f'{label}: {fat[1]}, {fat[2]} clusters of {fat[3]} KiB in {ms} ms; files written '
              f'after it read back after a reboot; fsck.vfat -n clean', flush=True)
        img.unlink()
        written.unlink()


def fsck(img, label, clean=True):
    """fsck.vfat -n. Not clean: after a cut or a pull, when a FAT may keep clusters nobody uses, a file
    may be shorter or longer than its entry says, the second FAT and the free count may be old, but
    nothing worse."""
    r = subprocess.run(GEN + ['fsck', img], cwd=ROOT, capture_output=True, text=True)
    out = r.stdout + r.stderr
    if clean and r.returncode:
        raise Failure(f'{label}: fsck.vfat -n: {out.strip()[-300:]}')
    worse = re.search(r'[^\n]*(share clusters|shares? cluster|Bad (file|short)|Contains a free|'
                      r'loop|Start cluster beyond|directory without)[^\n]*', out, re.I)
    if worse:
        raise Failure(f'{label}: fsck.vfat -n: {worse[0]}')


def write(phone, path, size, seed, timeout=600):
    out = phone.cmd(f'fs write {path} {size} {seed}', r'fs: write [^\n]*', timeout=timeout)
    return f'fs: write {path} {size} ok' in out


def check(phone, label, path, size, seed):
    out = phone.cmd(f'fs check {path} {size} {seed}', r'fs: check [^\n]*', timeout=600)
    if f'fs: check {path} ok' not in out:
        raise Failure(f'{label}: {path}: {out.strip()[-120:]}')


def fixture(work, label, mib):
    img = work / f'{label}.img'
    run(GEN + ['image', img, '--mib', mib], stdout=subprocess.DEVNULL)
    return img, json.loads(img.with_suffix('.json').read_text())


def boot_mmc(phone, img, label):
    log = phone.boot(**{'mmc' if phone.sgold else 'card': img})
    if 'storaged: mounted /card' not in log:
        raise Failure(f'{label}: /card not mounted')


def step_full(phone, work):
    img = work / 'full.img'
    with open(img, 'wb') as f:
        f.truncate(8 << 20)
    phone.boot(**{'mmc' if phone.sgold else 'card': img})
    format_card(phone, 'full')
    n = 0
    while write(phone, f'/card/fill{n}.dat', 1 << 20, 500 + n):
        n += 1
        if n > 8:
            raise Failure('full: the card never fills')
    for i in range(n):
        check(phone, 'full', f'/card/fill{i}.dat', 1 << 20, 500 + i)
    phone.cmd(f'fs rm /card/fill{n}.dat', r'fs: rm [^\n]*')
    if not write(phone, '/card/after.dat', 20000, 600):
        raise Failure('full: no room after the failed file is deleted')
    check(phone, 'full', '/card/after.dat', 20000, 600)
    phone.stop()
    fsck(phone.run_dir / 'sdcard.img', 'full')
    img.unlink()
    print(f'full: {n} files of 1 MiB, then a write that fails; the others whole, room again after its '
          'deletion; fsck.vfat -n clean', flush=True)


def step_pull(phone, work):
    img, manifest = fixture(work, 'pull', 128)
    boot_mmc(phone, img, 'pull')
    for i, delay in enumerate((0.15, 0.4, 0.9, 1.7)):
        path, size, seed = f'/card/pull{i}.dat', 8 << 20, 700 + i
        pos = len(phone.serial())
        emu('serial', phone.name, '--send', f'fw89 fs write {path} {size} {seed}\\r')
        phone.wait(pos, r'fw89 fs write')
        time.sleep(delay)
        emu('mon', phone.name, 'qom-set', SLOT, 'inserted', 'false')
        m = phone.wait(pos, r'(fs: FAIL|fs: write)[^\n]*\n')
        if m[1] != 'fs: FAIL':
            raise Failure(f'pull: a write without a card ends with {m[0].strip()}')
        phone.wait(pos, r'storaged: removed /card')
        phone.wait(pos, r'storaged: no card answered')
        pos = len(phone.serial())
        emu('mon', phone.name, 'qom-set', SLOT, 'inserted', 'true')
        phone.wait(pos, r'storaged: mounted /card\n')
        check_files(phone, manifest, f'pull {i}')
        if not write(phone, f'/card/ok{i}.dat', 30000, 800 + i):
            raise Failure(f'pull: no write after reinsertion {i}')
        for k in range(i + 1):
            check(phone, 'pull', f'/card/ok{k}.dat', 30000, 800 + k)
    phone.stop()
    fsck(phone.run_dir / 'sdcard.img', 'pull', clean=False)
    img.unlink()
    print('pull: 4 times during a write: the write fails, /card goes and comes back, all other files '
          'whole', flush=True)


def step_cut(phone, work):
    img, manifest = fixture(work, 'cut', 128)
    cuts = 8
    for i in range(cuts):
        boot_mmc(phone, img, f'cut {i}')
        if i:
            check_files(phone, manifest, f'cut {i}')
            for k in range(i):
                check(phone, f'cut {i}', f'/card/done{k}.dat', 50000, 900 + k)
        if not write(phone, f'/card/done{i}.dat', 50000, 900 + i):
            raise Failure(f'cut {i}: write failed')
        pos = len(phone.serial())
        emu('serial', phone.name, '--send', f'fw89 fs write /card/cut{i}.dat {8 << 20} {950 + i}\\r')
        phone.wait(pos, r'fw89 fs write')
        time.sleep(0.1 + 0.27 * i)
        phone.cut()
        written = work / f'cut-{i}.img'
        copy_sparse(phone.run_dir / 'sdcard.img', written)
        img.unlink()
        img = written
    boot_mmc(phone, img, 'cut')
    check_files(phone, manifest, 'cut')
    for k in range(cuts):
        check(phone, 'cut', f'/card/done{k}.dat', 50000, 900 + k)
    phone.stop()
    fsck(phone.run_dir / 'sdcard.img', 'cut', clean=False)
    img.unlink()
    print(f'cut: {cuts} times during a write: the card mounts, all other files whole', flush=True)


def step_stack(phone, work):
    phone.boot()
    used0, size = phone.stack()
    pos = len(phone.serial())
    used, _ = phone.stack('fill 4096')
    # The command thread checks its stack after the command's answer.
    try:
        phone.wait(pos, rf'fw89: stack high stack {used} of {size}\n', 30)
    except Failure:
        raise Failure(f'stack: no high-water warning after using {used} of {size} bytes') from None
    phone.cmd('time', r'time: [^\n]*')
    pos = len(phone.serial())
    emu('serial', phone.name, '--send', 'fw89 stack fill 128\\r')
    phone.wait(pos, r'PANIC stack overflow: \S+ pid \d+', 60)
    phone.stop()
    print(f'stack: {phone.a.board} command thread {used0} of {size} bytes at rest; the warning at '
          f'{used}; the 128-byte fill stopped the phone in NuttX\'s margin check', flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', *SGOLD])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: card-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing debug image')
    p.add_argument('--only', help=f'comma-separated steps of {",".join(STEPS)}')
    a = p.parse_args()
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'card_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    sgold = a.board in SGOLD
    if sgold and not sd_slot(f'siemens-{a.board}'):
        print(f'skipped {a.board}: the emulator has no card slot on it (doc/emu-gaps/2026-12-13-s66-mmc.md)')
        return
    steps = a.only.split(',') if a.only else SGOLD_STEPS if sgold else STEPS[:7]
    for s in steps:
        if s not in STEPS:
            sys.exit(f'card_test: unknown step {s}')

    if not a.no_build:
        run(FW89 + ['build', '--board', 'sgold-132x176' if sgold else a.board, '--debug'])
    out = ROOT / 'build' / f'{a.board}-debug'
    work = ROOT / 'build' / f'card-test-{a.board}'
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    flash = work / 'flash.bin'
    if sgold:
        image = ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img'
        package(a.board, Path(base).read_bytes(), image.read_bytes(), flash)
    else:
        run([FW89IMG, 'build-flash', '--flashmap', out / 'gen/flashmap.json', '--base',
             Path(base).resolve(), '--image', out / f'fw89-{a.board}.img', '--out', flash,
             *data_image.args(a.board, out / 'gen/flashmap.json')], stdout=subprocess.DEVNULL)

    phone = Phone(a, flash)
    failure = None
    try:
        for s in steps:
            globals()[f'step_{s}'](phone, work)
    except Failure as e:
        failure = str(e)
    finally:
        phone.stop()
    if failure:
        print(f'FAIL {a.board}: {failure}')
        print(f'FAIL {a.board}: card')
        sys.exit(1)
    print(f'PASS {a.board}: card')


if __name__ == '__main__':
    main()
