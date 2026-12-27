#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Apps has its Java programs from the first frame (sdk/src/jars.c, doc/java.md "The programs on
the phone"): games on /data and on a card, opened right after a start and changed under it.

  - the first start knows no list: Apps shows no row before the list is complete;
  - after a restart the first build of Apps has every program, and no other build follows;
  - with Apps open, a game added, deleted, renamed or renamed in its .jad, on either drive, shows
    in place, and the row in focus stays the same program at the same place;
  - the card pulled and put back, without reading its .jad files again;
  - a damaged file of the list is made again, never shown.
The debug image prints each build of Apps' list ("apps: built R rows, J Java") and each check of
the folders ("jars: /data N programs, R read, T ms").

  test/emu/apps_list_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build]
  test/emu/apps_list_test.py --board el71 --bench 0,20,300,20+100   only the times: from key 7 to
      the first frame with so many games (+ on the card), then after a restart, with memory timing
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'tools/java'))
sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
import build_midlets  # noqa: E402
import emu  # noqa: E402
import files_test  # noqa: E402
import gen  # noqa: E402
import uidemo  # noqa: E402

GAMES, CARD_GAMES = 14, 6
BUILT = re.compile(rb'apps: built (\d+) rows, (\d+) Java(, reading)?\r?\n')
CHECKED = re.compile(rb'jars: (/\w+) (\d+) programs, (\d+) read, \d+ ms(, changed)?\r?\n')
CACHE = '/data/fw89var/cache'
STATS = re.compile(rb'ui-stats: key (\S+) [^\r\n]* total ([\d.]+) ms [^\r\n]* queued ([\d.]+) ms')
ICON = build_midlets.icon_png('ring', 16, 16)
BENCH_ICON = build_midlets.icon_png('wide', 40, 40)  # fills its square, with soft edges


def game(root, n, title=None, icon=ICON):
    """A game in a folder of its own, its .jad beside it."""
    title = title or f'Game {n:03d}'
    d = root / f'Game{n:03d}'
    d.mkdir(parents=True, exist_ok=True)
    attrs = {'MIDlet-Name': title, 'MIDlet-1': f'{title}, /i.png, a.Main'}
    with zipfile.ZipFile(d / f'game{n:03d}.jar', 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('META-INF/MANIFEST.MF', build_midlets.manifest(attrs))
        for k in range(40):
            z.writestr(f'a/C{k}.class', bytes(range(256)))
        z.writestr('i.png', icon)
    (d / f'game{n:03d}.jad').write_text(''.join(f'{k}: {v}\r\n' for k, v in attrs.items()))


def make_card(img, count, work):
    size = 64 << 20
    with open(img, 'wb') as f:
        f.truncate(size)
        f.write(gen.mbr(size // gen.SECTOR))
    subprocess.run(['mkfs.vfat', '-F', '32', '-S', str(gen.SECTOR), '-s', '1', '-i', gen.VOLUME_ID,
                    '-n', gen.LABEL, '--offset', str(gen.PART_START), str(img),
                    str((size - gen.PART_START * gen.SECTOR) // 1024)],
                   check=True, stdout=subprocess.DEVNULL)
    root = work / 'card' / 'Java'
    root.mkdir(parents=True)
    for n in range(count):
        game(root, 500 + n)
    files_test.mtools(['mcopy', '-s', '-m', '-i', gen.part_spec(img), str(root), '::'])


def make(a, base, work, games, card_games, title='Game', icon=ICON):
    shutil.rmtree(work, ignore_errors=True)
    data = work / 'data' / 'Java'
    data.mkdir(parents=True)
    for n in range(games):
        game(data, n, f'{title} {n:03d}', icon)
    (work / 'data' / 'other.jad').write_text('MIDlet-Name: Another name\r\n')
    flash, card = work / 'flash.bin', None
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--data-dir', work / 'data', '--no-samples', '--base', Path(base).resolve(),
                '--out', flash])
    if card_games:
        card = work / 'card.img'
        make_card(card, card_games, work)
    return flash, card


def start(name, board, flash, card, *more):
    return (uidemo.emu_ok('start', name, '--device', f'siemens-{board}', '--flash', flash, '--serial',
                          *(['--sdcard', card] if card else []), *more) and
            uidemo.emu_ok('wait', name, '--serial', 'input: END released', '--timeout', 240) and
            uidemo.boot_screen_gone(name))


def bench(a, base, name, work):
    os.environ['PMB887X_MEMORY_TIMING'] = '1'
    runs = []
    for spec in a.bench.split(','):
        games, _, card_games = spec.partition('+')
        runs.append((spec, *make(a, base, work / spec, int(games), int(card_games or 0),
                                 '0 Game', BENCH_ICON)))  # above FW89's apps: in the first frame
    print('bench: flashes ready', flush=True)
    for spec, flash, card in runs:
        games = spec.partition('+')[0]
        uidemo.emu_ok('stop', name)
        if not start(name, a.board, flash, card):
            sys.exit(f'apps_list_test: no start with {spec} games')
        phone = uidemo.Phone(name, a.board)
        phone.command('test-cfg trace=1 noanim=1 hold=1')
        emu.phone_sleep(name, 20)

        def opens(count):
            times = []
            for i in range(count):
                phone.key('center')
                mark = phone.size()
                phone.key('7')
                m = phone.wait(STATS, mark, 60)
                times.append(m and float(m[2]))
                emu.phone_sleep(name, 15 if int(games) > 100 else 5)
                phone.key('end')
            return times
        print(f'bench: {a.board} {spec} games: key 7 to the first frame {opens(4)} ms', flush=True)
        emu.phone_sleep(name, 5)
        test = Test(a, name, {})
        test.phone = phone
        if test.restart():  # the first one has the icons from their file
            phone.command('test-cfg trace=1 noanim=1 hold=1')
            emu.phone_sleep(name, 20)
            print(f'bench: {a.board} {spec} games: after a restart {opens(2)} ms', flush=True)
        log = phone.log.read_bytes().decode(errors='replace')
        for line in re.findall(r'^((?:apps|jars): [^\r\n]*)', log, re.M):
            print('  ' + line)
        uidemo.emu_ok('stop', name)
    shutil.rmtree(work, ignore_errors=True)


class Test(files_test.Run):
    def builds(self, mark):
        """(rows, Java programs) of every build of the list since mark that showed one."""
        data = self.phone.log.read_bytes()[mark:]
        return [(int(m[1]), int(m[2])) for m in BUILT.finditer(data) if not m[3]]

    def opens(self, where, java):
        """Key 7 shows the whole list at once and for good."""
        self.phone.key('center')
        mark = self.phone.size()
        self.phone.key('7')
        if not self.phone.wait(re.compile(rb'apps: built \d+ rows, \d+ Java\r?\n'), mark, 60):
            return self.fail(where, 'Apps shows no list')
        emu.phone_sleep(self.name, 6)
        got = self.builds(mark)
        print(f'apps_list_test: {where}: built {got}', flush=True)
        return len(got) == 1 and got[0][1] == java or self.fail(
            where, f'lists built {got}, want one of {java} programs')

    def focused(self):
        """The top of the row in focus and its pixels, without the icon that may still come."""
        out = self.rundir / 'focus.png'
        uidemo.emu_ok('shot', self.name, out)
        px = np.asarray(Image.open(out).convert('RGB')).astype(int)
        right = px[:, px.shape[1] - 12]  # right of the text, left of the scroll bar
        accent = np.abs(right - (0xFF, 0x6B, 0x3B)).sum(axis=1) < 60
        rows = np.flatnonzero(accent)
        return (int(rows[0]), px[rows[0]:rows[-1] + 1, px.shape[1] // 4:-12]) if len(rows) else (-1, None)

    def changes(self, what, java, *commands, read=None):
        """The commands, with Apps open: the list follows, and the row in focus stays. READ: at most
        so many .jad files of the card are read (those of the flash image have no time, so all of
        them are, each time)."""
        top, row = self.focused()
        mark = self.phone.size()
        for c in commands:
            if 'fs: FAIL' in (self.cmd(f'fs {c}', r'fs: (rm|mv|touch|FAIL) [^\n]*\n') or 'fs: FAIL'):
                return self.fail(what, f'fs {c}')
        deadline = emu.PhoneDeadline(self.name, 30)
        while not deadline.expired():
            got = self.builds(mark)
            if got and got[-1][1] == java and self.phone.wait(CHECKED, mark, 1):
                break
            emu.phone_sleep(self.name, 0.5)
        else:
            return self.fail(what, f'lists built {self.builds(mark)}, want {java} programs')
        emu.phone_sleep(self.name, 2)
        reads = sum(int(m[3]) for m in CHECKED.finditer(self.phone.log.read_bytes()[mark:])
                    if m[1] == b'/card')
        now, row_now = self.focused()
        print(f'apps_list_test: {what}: built {self.builds(mark)}, {reads} read on the card, '
              f'focus {top} -> {now}', flush=True)
        if top < 0 or now != top or not np.array_equal(row, row_now):
            shutil.copyfile(self.rundir / 'focus.png', self.rundir / f'{what.replace(" ", "-")}.png')
            self.fail(what, f'the row in focus went from {top} to {now}, or changed')
        return read is None or reads <= read or self.fail(what, f'{reads} .jad files read, want at most {read}')

    def run(self):
        both = GAMES + CARD_GAMES
        self.phone.command('test-cfg trace=1 noanim=1 hold=1')
        self.opens('first start', both)
        self.phone.key('end')
        emu.phone_sleep(self.name, 5)  # a list that was just made is written
        if not self.restart():
            return
        self.phone.command('test-cfg trace=1 noanim=1 hold=1')
        if not self.opens('restart', both):
            return
        for _ in range(12):  # past FW89's first apps, into the games
            self.phone.key('down')
        j = '/data/Java'
        self.changes('added above', both + 1, f'touch {j}/AAA.jar')
        self.changes('renamed', both + 1, f'mv {j}/AAA.jar {j}/zzz.jar')
        self.changes('deleted', both, f'rm {j}/zzz.jar')
        self.changes('new name in the jad', both, f'rm {j}/Game013/game013.jad',
                     f'mv /data/other.jad {j}/Game013/game013.jad')
        self.changes('folder renamed', both, f'mv {j}/Game012 {j}/A12')
        self.changes('added on the card', both + 1, 'touch /card/Java/AAA.jar', read=1)
        self.changes('deleted on the card', both, 'rm /card/Java/AAA.jar', read=0)
        for op, java in ('card-out', GAMES), ('card-in', both):
            mark = self.phone.size()
            if not self.action(op, op, ''):
                return
            emu.phone_sleep(self.name, 6)
            got = self.builds(mark)
            reads = [int(m[3]) for m in CHECKED.finditer(self.phone.log.read_bytes()[mark:])
                     if m[1] == b'/card']
            print(f'apps_list_test: {op}: built {got}, read {reads}', flush=True)
            if not got or got[-1][1] != java or any(reads):
                self.fail(op, f'lists built {got} with {reads} .jad files of the card read, want {java} and none')
        self.phone.key('end')
        for file in 'java.idx', 'java-card.idx':
            self.cmd(f'fs rm {CACHE}/{file}', r'fs: (rm|FAIL) [^\n]*\n')
            out = self.cmd(f'fs write {CACHE}/{file} 700 1', r'fs: (write|FAIL) [^\n]*\n') or ''
            if 'fs: write' not in out:
                self.fail('damaged', f'{file} not written: {out.strip()}')
        if self.restart():
            self.phone.command('test-cfg trace=1 noanim=1 hold=1')
            self.opens('damaged lists', both)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: apps-list-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--bench', metavar='N[+CARD],...', help='only time Apps with so many games')
    a = p.parse_args()
    name = a.name or f'apps-list-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'apps_list_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
    work = ROOT / 'build' / f'{a.board}-debug' / f'{name}-work'
    if a.bench:
        bench(a, base, name, work)
        return
    flash, card = make(a, base, work, GAMES, CARD_GAMES)
    test = Test(a, name, {})
    try:
        uidemo.emu_ok('stop', name)
        if start(name, a.board, flash, card):
            test.run()
        else:
            test.failures.append('no start')
    finally:
        uidemo.emu_ok('stop', name)
    shutil.rmtree(work, ignore_errors=True)
    for f in test.failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"FAIL" if test.failures else "PASS"} {a.board}: apps-list-test')
    sys.exit(1 if test.failures else 0)


if __name__ == '__main__':
    main()
