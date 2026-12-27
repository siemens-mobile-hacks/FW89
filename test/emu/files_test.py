#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of the Files app (doc/ui/README.md) on the phone as built: the
debug image and a 128 MiB
FAT32 card image made here (make_card: Latin, Cyrillic, CJK and Hangul names, WAV songs, fixed
dates).

One instance runs test/emu/files.walk against test/emu/<board>/goldens/files-*.png. The walk is
cut at "@ACTION" lines, which this script does between the pieces:
  @pause N      a copy stops once N bytes are copied (fop.c's debug-build hook, a file in /data)
  @paused       waits until the copy has stopped there ("files: paused at N")
  @resume       it goes on
  @card-out     the card is pulled (SD_SLOT inserted false) and storaged has noticed; @card-in
                puts it back and waits for the mount
  @data NAME    /data/NAME must hold the files of the card's Music/NAME with their checksums
                ("fw89 card tree", CRC-32)
  @no-data NAME nothing named NAME is left in /data (a cancelled or failed copy)
  @tree DIR     prints what the phone has in DIR
  @touch PATH   a new empty file, behind the Files app's back; @rm PATH removes it again
  @mv FROM TO R fw89 fs mv (rename()) gives R: ok, or the errno it fails with
  @ls DIR NAME  DIR lists NAME, in that case
  @option PATH KEY  the option KEY (a string key) on PATH, as "fw89 files option" chooses it
Then the instance is stopped and the card image it wrote is checked on the host (mtools): the
folder copied back from /data equals the original, the deleted folder is gone, the moved file is
on the phone only, the new folder is there, and the renamed Cyrillic and CJK files have their
names and contents back after the round trip; fsck.vfat -n passes.

  test/emu/files_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build] [--update-goldens]
  test/emu/files_test.py --card OUT.img    only make the card image
"""
import argparse
import calendar
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import wave
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
import gen  # noqa: E402
import settings_test  # noqa: E402
import uidemo  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools/emu'))
import emu  # noqa: E402

WALK = Path(__file__).resolve().parent / 'files.walk'
CARD_MIB = 128
# Every file and folder on the card is dated 6 Dec 2026, 12:00 (the FAT time is read as UTC).
DATE = calendar.timegm((2026, 12, 6, 12, 0, 0))
SLOT = '/machine/peripheral/SD_SLOT'
PAUSE = '/data/fw89var/apps/files.pause'

# (path, kind, size or seconds): wav songs are tones of that many seconds at 16 kHz mono (32 KB a
# second); 'dat' files are that many pseudo-random bytes.
TREE = [
    ('Downloads/', 'dir', 0),
    ('Music/Albums/Polaris.wav', 'wav', 2),
    ('Music/Кино/01 Кукушка.wav', 'wav', 12),
    ('Music/Кино/02 Звезда.wav', 'wav', 9),
    ('Music/Кино/03 Песня.wav', 'wav', 5),
    ('Music/Подкасты/Выпуск 1.wav', 'wav', 3),
    ('Music/Подкасты/Выпуск 2.wav', 'wav', 4),
    ('Music/cover.jpg', 'jpg', 0),
    ('Music/Björk – Jóga.wav', 'wav', 6),
    ('Music/Road trip.m3u', 'm3u', 0),
    ('Music/notes.txt', 'dat', 2048),
    ('Music/Земфира – Хочешь.wav', 'wav', 7),
    ('Music/宇多田ヒカル – 花束を君に.wav', 'wav', 8),
    ('Music/방탄소년단 – 봄날.wav', 'wav', 3),
]


def tone(path, seconds, seed):
    rate = 16000
    t = np.arange(int(seconds * rate)) / rate
    f = 330 + 55 * (seed % 7)
    x = 0.4 * np.sin(2 * np.pi * f * t) * np.minimum(1, np.minimum(t, t[-1] - t) / 0.02)
    with wave.open(str(path), 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes((x * 32767).astype('<i2').tobytes())


def write_tree(root):
    """The card's files under root; returns {path: (size, crc32)} of the files."""
    files = {}
    for i, (rel, kind, n) in enumerate(TREE):
        p = root / rel
        if kind == 'dir':
            p.mkdir(parents=True, exist_ok=True)
            continue
        p.parent.mkdir(parents=True, exist_ok=True)
        if kind == 'wav':
            tone(p, n, i)
        elif kind == 'jpg':
            Image.new('RGB', (64, 64), (180, 90, 40)).save(p, quality=85)
        elif kind == 'm3u':
            p.write_text('#EXTM3U\nBjörk – Jóga.wav\nЗемфира – Хочешь.wav\n', encoding='utf-8')
        else:
            p.write_bytes(gen.stream(n, i))
        data = p.read_bytes()
        files[rel] = (len(data), f'{zlib.crc32(data):08X}')
    for p in [root, *root.rglob('*')]:
        os.utime(p, (DATE, DATE))
    return files


def mtools(args):
    env = dict(os.environ, LANG='C.UTF-8', LC_ALL='C.UTF-8', MTOOLS_SKIP_CHECK='1', TZ='UTC')
    return subprocess.run(args, check=True, env=env, capture_output=True)


def make_card(out):
    """The card image and its manifest (OUT.json)."""
    size = CARD_MIB << 20
    out.parent.mkdir(parents=True, exist_ok=True)
    with open(out, 'wb') as f:
        f.truncate(size)
        f.write(gen.mbr(size // gen.SECTOR))
    subprocess.run(['mkfs.vfat', '-F', '32', '-S', str(gen.SECTOR), '-s', '2', '-i', gen.VOLUME_ID,
                    '-n', gen.LABEL, '--offset', str(gen.PART_START), str(out),
                    str((size - gen.PART_START * gen.SECTOR) // 1024)],
                   check=True, stdout=subprocess.DEVNULL)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        files = write_tree(Path(tmp))
        tops = sorted(p.name for p in Path(tmp).iterdir())
        mtools(['mcopy', '-s', '-m', '-i', gen.part_spec(out)] +
               [str(Path(tmp) / n) for n in tops] + ['::'])
    out.with_suffix('.json').write_text(json.dumps(files, ensure_ascii=False, indent=1) + '\n')
    return files


def card_files(img, out):
    """The image's files, copied out to out; returns {path: (size, crc32)} and the folders."""
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    mtools(['mcopy', '-s', '-n', '-m', '-i', gen.part_spec(img), '::*', str(out)])
    files, dirs = {}, set()
    for p in out.rglob('*'):
        rel = p.relative_to(out).as_posix()
        if p.is_dir():
            dirs.add(rel)
        else:
            data = p.read_bytes()
            files[rel] = (len(data), f'{zlib.crc32(data):08X}')
    return files, dirs


class Run:
    """The walk on one instance, with the "@" actions."""

    WALK = WALK

    def __init__(self, a, name, manifest):
        self.a = a
        self.name = name
        self.manifest = manifest
        self.phone = uidemo.Phone(name, a.board)
        self.rundir = ROOT / 'build/run' / name
        self.failures = []
        self.key_mark = 0

    def cmd(self, text, end, timeout=60):
        """Sends `fw89 TEXT`; returns the output up to the line matching end, or None."""
        start = self.phone.size()
        if not uidemo.emu_ok('serial', self.name, '--send', f'fw89 {text}\\r', '--expect',
                             end.replace(r'\n', r'\r?\n'), '--timeout', timeout):
            return None
        out = self.phone.log.read_bytes()[start:].decode(errors='replace').replace('\r', '')
        m = re.search(end, out)
        return out[:m.end()] if m else None

    def fail(self, where, text):
        self.failures.append(f'{where}: {text}')
        return False

    def restart(self):
        mark = self.phone.size()
        uidemo.emu_ok('mon', self.name, 'system_reset')
        if not self.phone.wait(settings_test.BOOTED, mark, 120):
            return self.fail('restart', 'the phone did not start')
        if b'input: END held at start' in self.phone.log.read_bytes()[mark:] and not self.phone.wait(
                re.compile(rb'input: END released'), mark, 60):
            return self.fail('restart', 'END stays held')
        self.phone.releases = 0  # the phone counts its keys from its start
        return uidemo.boot_screen_gone(self.name) or self.fail('restart', 'the boot screen stays')

    def library(self, songs, timeout=180):
        deadline = emu.PhoneDeadline(self.name, timeout)
        while not deadline.expired():
            out = self.cmd('media status', r'media: status [^\n]*\n', 15) or ''
            m = re.search(r'songs=(\d+) scanned=\d+ scanning=(\d)', out)
            if m and m.group(2) == '0' and int(m.group(1)) >= songs:
                return int(m.group(1))
            emu.phone_sleep(self.name, 1)
        return None

    def tree(self, path):
        out = self.cmd(f'card tree {path}', r'card: (tree done \d+|FAIL[^\n]*)\n')
        if out is None or 'card: FAIL' in out:
            return None
        return {m.group(3): (int(m.group(1)), m.group(2))
                for m in re.finditer(r'card: tree (\d+) ([0-9A-F]{8}) ([^\n]+)\n', out)}

    def action(self, where, op, arg):
        if op == 'pause':
            self.pause_mark = self.phone.size()
            self.cmd('fs fill /data/fw89var/apps 0 0', r'fs: (fill 0 ok[^\n]*|FAIL[^\n]*)\n')
            out = self.cmd(f'fs write {PAUSE} {arg} 1', r'fs: (write [^\n]*|FAIL[^\n]*)\n')
            return out and 'FAIL' not in out or self.fail(where, 'no pause file')
        if op == 'paused':
            if not self.phone.wait(re.compile(rb'files: paused at \d+'), self.pause_mark, 60):
                return self.fail(where, 'the copy did not stop at the pause')
            return True
        if op == 'resume':
            out = self.cmd(f'fs rm {PAUSE}', r'fs: (rm [^\n]*|FAIL[^\n]*)\n')
            return out and 'FAIL' not in out or self.fail(where, 'the pause file stays')
        if op in ('card-out', 'card-in'):
            out = op == 'card-out'
            start = self.phone.size()
            if not uidemo.emu_ok('mon', self.name, 'qom-set', SLOT, 'inserted',
                                 'false' if out else 'true'):
                return self.fail(where, f'{op}: the monitor command failed')
            line = rb'storaged: no card' if out else rb'storaged: mounted /card'
            if not self.phone.wait(re.compile(line), start, 30):
                return self.fail(where, f'{op}: storaged did not notice')
            emu.phone_sleep(self.name, 1)  # the UI's card event
            return True
        if op == 'wait':
            path, timeout = arg.split()
            m = self.phone.wait(re.compile(rb'ui: shown %s keys \d+\r?\n' % re.escape(path.encode())),
                                self.key_mark, float(timeout))
            if not m:
                return self.fail(where, f'no "ui: shown {path}" within {timeout} s')
            self.phone.path = path
            return True
        if op == 'data':
            want = {k.split('/', 2)[2]: v for k, v in self.manifest.items()
                    if k.startswith(f'Music/{arg}/')}
            got = self.tree(f'/data/{arg}')
            print(f'files_test: /data/{arg}: {got}')
            return got == want or self.fail(where, f'/data/{arg} holds {got}, want {want}')
        if op == 'no-data':
            got = self.tree('/data')
            if got is None:
                return self.fail(where, 'no tree of /data')
            stray = [p for p in got if p == arg or p.startswith(f'{arg}/')]
            out = self.cmd('fs ls /data', r'fs: ls done\n') or ''
            if re.search(rf'fs: ls {re.escape(arg)} ', out):
                stray.append(arg + '/')
            return not stray or self.fail(where, f'/data holds {stray} after the failed copy')
        if op == 'has':
            out = self.cmd(f'card sum {arg}', r'card: (sum [^\n]*|FAIL[^\n]*)\n') or ''
            return 'card: sum' in out or self.fail(where, f'{arg} is not there')
        if op == 'mv':
            src, dst, want = arg.split()
            out = self.cmd(f'fs mv {src} {dst}', r'fs: (mv [^\n]*|FAIL mv -?\d+)\n') or ''
            got = 'ok' if f'fs: mv {src} ok' in out else (re.findall(r'FAIL mv (-?\d+)', out) or ['?'])[0]
            return got == want or self.fail(where, f'fs mv {src} {dst}: {got}, want {want}')
        if op == 'ls':
            path, name = arg.split(' ', 1)
            out = self.cmd(f'fs ls {path}', r'fs: (ls done|FAIL[^\n]*)\n') or ''
            names = re.findall(r'fs: ls (.+) \d+\n', out)
            return name in names or self.fail(where, f'{path} lists {names}, not {name}')
        if op in ('touch', 'rm'):
            out = self.cmd(f'fs {op} {arg}', rf'fs: ({op} [^\n]*|FAIL[^\n]*)\n') or ''
            return f'fs: {op} ' in out or self.fail(where, f'@{op} {arg}: {out.strip()}')
        if op == 'option':
            self.key_mark = self.phone.size()
            out = self.cmd(f'files option {arg}', r'files: (OK|FAIL)[^\n]*\n') or ''
            return 'files: OK' in out or self.fail(where, f'{arg}: {out.strip()[-80:]}')
        if op == 'tree':
            print(f'files_test: {arg}: {self.tree(arg)}')
            return True
        return self.fail(where, f'unknown action @{op}')

    def walk(self):
        with tempfile.TemporaryDirectory() as tmp:
            one = Path(tmp) / self.WALK.name
            for lineno, raw in enumerate(self.WALK.read_text().splitlines(), 1):
                line = raw.split(' #')[0].strip()
                where = f'{self.WALK.name}:{lineno}'
                if not line or line.startswith('#'):
                    continue
                if line.startswith('@'):
                    op, _, arg = line[1:].partition(' ')
                    if not self.action(where, op, arg.strip()):
                        return
                    continue
                if line.startswith('key '):
                    self.key_mark = self.phone.size()
                one.write_text(line + '\n')
                fails = []
                uidemo.walk(self.phone, self.a, self.rundir, fails, one)
                self.failures += [f.replace(f'{self.WALK.name}:1', where) for f in fails]
                if fails and not line.startswith(('shot ', 'expect ')):
                    return


def start(name, board, flash, card):
    uidemo.emu_ok('stop', name)
    if not uidemo.emu_ok('start', name, '--device', f'siemens-{board}', '--flash', flash,
                         '--serial', '--sdcard', card):
        return False
    if not uidemo.emu_ok('wait', name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 240):
        return False
    log = ROOT / 'build/run' / name / 'serial.log'
    if 'END held at start' in log.read_text(errors='replace') and not uidemo.emu_ok(
            'wait', name, '--serial', 'input: END released', '--timeout', 30):
        return False
    return uidemo.boot_screen_gone(name)


def check_card(img, manifest, work):
    """The card image after the walk, on the host."""
    failures = []
    files, dirs = card_files(img, work / 'after')
    want = dict(manifest)
    for rel, v in manifest.items():
        if rel.startswith('Music/Кино/'):
            want['Downloads/Кино/' + rel.split('/', 2)[2]] = v
    for rel in [r for r in want if r.startswith('Music/Подкасты/')]:
        del want[rel]
    del want['Music/cover.jpg']
    del want['Music/notes.txt']
    if files != want:
        extra = sorted(set(files) - set(want))
        missing = sorted(set(want) - set(files))
        changed = sorted(r for r in set(files) & set(want) if files[r] != want[r])
        failures.append(f'card: extra {extra}, missing {missing}, changed {changed}')
    for d in ('Music/A', 'Downloads/Кино'):
        if d not in dirs:
            failures.append(f'card: no folder {d}')
    if 'Music/Подкасты' in dirs:
        failures.append('card: Music/Подкасты was not deleted')
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        part = Path(tmp) / 'part.img'
        with open(img, 'rb') as src, open(part, 'wb') as dst:
            src.seek(gen.PART_START * gen.SECTOR)
            shutil.copyfileobj(src, dst, 1 << 20)
        r = subprocess.run(['fsck.vfat', '-n', str(part)], capture_output=True, text=True)
        if r.returncode:
            failures.append(f'card: fsck.vfat -n: {r.stdout.strip().splitlines()[-1:]}')
    shutil.rmtree(work / 'after', ignore_errors=True)
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', choices=['el71', 's75', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: files-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the walk\'s screenshots as the goldens')
    p.add_argument('--card', type=Path, help='only make the card image OUT.img')
    a = p.parse_args()
    if a.card:
        make_card(a.card.resolve())
        print(a.card)
        return
    if not a.board:
        sys.exit('files_test: --board is needed')
    name = a.name or f'files-test-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'files_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / f'{a.board}-debug'
    work = out / 'files-test'
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board,
                    '--debug'])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    flash = work / 'flash.bin'
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--base', Path(base).resolve(), '--out', flash])
    card = work / 'card.img'
    manifest = make_card(card)
    songs = sum(1 for r in manifest if r.endswith('.wav'))
    run = Run(a, name, manifest)
    try:
        if not start(name, a.board, flash, card):
            run.failures.append('no "fw89_main: ui" at boot')
        elif run.library(songs) is None:
            run.failures.append(f'the library did not reach {songs} songs')
        else:
            run.walk()
    finally:
        uidemo.emu_ok('stop', name)
    if not run.failures:
        # The instance wrote to its own copy of the card (tools/emu/emu.py start).
        run.failures += check_card(run.rundir / 'sdcard.img', manifest, work)
    (run.rundir / 'sdcard.img').unlink(missing_ok=True)
    shutil.rmtree(work, ignore_errors=True)
    for f in run.failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not run.failures else "FAIL"} {a.board}: files-test')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
