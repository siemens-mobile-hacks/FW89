#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""/data usage and NOR traffic of FW89 in the emulator, for one board (spike S-lfs-block-size).

  measure.py --board el71|s75 --out DIR [--flash FLASH] [--play SECONDS] [--settings N]

Boots FLASH (default build/<board>-debug/flash.bin, as tools/fw89.py flash --debug builds it: a
fresh /data with the sample music) with --rw and the NOR trace (--trace 'FLASH*'), and a card
(made here in DIR/card: a JPEG and a copy of the samples in /card/Music). Then, each a phase of the
trace:
  boot        the first boot, until mediad has scanned
  settings20  20 volume changes ("fw89 audio vol N": each rewrites the audio settings file)
  wallpaper   "fw89 wallpaper /card/wall.jpg" (the picture fitted to the screen, raw RGB565)
  rescan      "fw89 media rescan" with the card's music: the library index and thumbnails
  play        "fw89 media all 0" for --play wall-clock seconds: audiod saves the position every
              30 s of phone time
  copy        a 3 MB file in /data/music, as the Files app would copy it
  apps        two app files of 300-2000 bytes in /data/apps
  small200    200 files of 100-4096 bytes in four directories /data/ta../data/td (stops at the
              first failure, e.g. a full /data), then removed again
  settings    --settings more volume changes: erases per settings update (wear)
After each phase "fw89 fs df"; after boot, rescan and small200 also "fw89 fs tree". Writes
DIR/serial.log, DIR/trace.log, DIR/marks.json and DIR/df.json, and prints one line per phase.
The instance is stopped at the end.
"""
import argparse
import json
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
for up in Path(__file__).resolve().parents:
    if (up / 'tools/emu/emu.py').exists():
        ROOT = up
        break
EMU = [sys.executable, str(ROOT / 'tools/emu/emu.py')]


def emu(*args, check=True):
    r = subprocess.run(EMU + [str(a) for a in args], cwd=ROOT, capture_output=True, text=True)
    if check and r.returncode:
        raise SystemExit(f'emu.py {args[0]}: {(r.stdout + r.stderr).strip()[-400:]}')
    return r


class Phone:
    def __init__(self, name, board):
        self.name = name
        self.board = board
        self.run = ROOT / 'build/run' / name

    def serial(self):
        return (self.run / 'serial.log').read_text(errors='replace').replace('\r', '')

    def cmd(self, line, done, timeout=300, may_fail=False):
        start = len(self.serial())
        r = emu('serial', self.name, '--send', f'fw89 {line}\\r', '--expect',
                rf'(?:{done}|fs: FAIL[^\r\n]*)\r?\n', '--timeout', timeout, check=False)
        if r.returncode:
            raise SystemExit(f'"fw89 {line}": no answer in {timeout} s')
        text = self.serial()[start:]
        if 'fs: FAIL' in text and not may_fail:
            raise SystemExit(f'"fw89 {line}": {text.strip()[-200:]}')
        return text

    def trace_size(self):
        time.sleep(1.0)
        return (self.run / 'trace.log').stat().st_size

    def df(self):
        m = re.search(r'fs: df blocks (\d+) used (\d+) bsize (\d+)', self.cmd('fs df', 'fs: df .*'))
        return dict(blocks=int(m.group(1)), used=int(m.group(2)), bsize=int(m.group(3)))

    def tree(self):
        text = self.cmd('fs tree', r'fs: tree done.*')
        return [ln[len('fs: tree '):] for ln in text.splitlines() if ln.startswith('fs: tree ')]

    def wait_scan(self, timeout=600):
        t0 = time.monotonic()
        while time.monotonic() - t0 < timeout:
            st = self.cmd('media status', r'media: status .*')
            if re.search(r'scanning=0', st):
                return next(ln for ln in st.splitlines() if 'songs=' in ln)
            time.sleep(3)
        raise SystemExit('mediad did not finish scanning')


def make_card(card):
    from PIL import Image, ImageDraw
    shutil.rmtree(card, ignore_errors=True)
    (card / 'Music').mkdir(parents=True)
    img = Image.new('RGB', (640, 480))
    d = ImageDraw.Draw(img)
    for i in range(0, 640, 20):
        d.rectangle([i, 0, i + 19, 479], fill=(i % 256, (i * 3) % 256, 255 - i % 256))
    img.save(card / 'wall.jpg', quality=85)
    for f in sorted((ROOT / 'assets/samples').iterdir()):
        if f.name != 'PROVENANCE':
            shutil.copyfile(f, card / 'Music' / ('card-' + f.name))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--board', required=True, choices=('el71', 's75'))
    ap.add_argument('--out', required=True)
    ap.add_argument('--flash')
    ap.add_argument('--name')
    ap.add_argument('--play', type=int, default=120)
    ap.add_argument('--settings', type=int, default=200)
    a = ap.parse_args()
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    flash = Path(a.flash or ROOT / f'build/{a.board}-debug/flash.bin').resolve()
    name = a.name or f'lfscheck-{a.board}'
    make_card(out / 'card')
    ph = Phone(name, a.board)
    marks, dfs, trees = [], {}, {}

    def mark(phase):
        marks.append([phase, ph.trace_size()])

    emu('start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial', '--rw',
        '--sdcard', out / 'card', '--trace', 'FLASH*', '--trace-time')
    try:
        marks.append(['boot', 0])
        if emu('wait', name, '--serial', r'fw89_main: bus OK', '--timeout', 180,
               check=False).returncode:
            raise SystemExit('no "fw89_main: bus OK"')
        print('boot:', ph.wait_scan(), flush=True)
        dfs['boot'] = ph.df()
        trees['boot'] = ph.tree()

        mark('settings20')
        for i in range(20):
            ph.cmd(f'audio vol {4 + i % 8}', r'audio: .*')
        dfs['settings20'] = ph.df()

        mark('wallpaper')
        ph.cmd('wallpaper /card/wall.jpg', r'wallpaper: \w+.*')
        dfs['wallpaper'] = ph.df()

        mark('rescan')
        ph.cmd('media rescan', r'media: .*')
        time.sleep(3)
        print('rescan:', ph.wait_scan(), flush=True)
        dfs['rescan'] = ph.df()
        trees['rescan'] = ph.tree()

        mark('play')
        ph.cmd('media all 0', r'media: .*')
        time.sleep(a.play)
        st = ph.cmd('audio status', r'audio: .*')
        ph.cmd('audio pause', r'audio: .*')
        print('play:', next(ln for ln in st.splitlines() if 'state=' in ln), flush=True)
        dfs['play'] = ph.df()

        mark('copy')
        ph.cmd('fs fill /data/music 0 1', r'fs: fill .*')  # no samples on a fresh /data
        ph.cmd('fs write /data/music/copied.mp3 3000000 7', r'fs: write .*', timeout=900)
        dfs['copy'] = ph.df()

        mark('apps')
        ph.cmd('fs fill /data/apps 2 300 2000', r'fs: fill .*')
        dfs['apps'] = ph.df()

        mark('small200')
        for d in 'abcd':
            t = ph.cmd(f'fs fill /data/t{d} 50 100 4096', r'fs: fill .*', timeout=900,
                       may_fail=True)
            if 'fs: FAIL' in t:
                dfs['small200-failed-in'] = f't{d}'
                print(f'small200: failed in /data/t{d}:', t.strip().splitlines()[-1], flush=True)
                break
        dfs['small200'] = ph.df()
        trees['small200'] = ph.tree()
        for d in 'abcd':
            ph.cmd(f'fs rm /data/t{d}', r'fs: rm .*', may_fail=True)
        dfs['small200-removed'] = ph.df()

        mark('settings')
        for i in range(a.settings):
            ph.cmd(f'audio vol {4 + i % 8}', r'audio: .*')
        dfs['settings'] = ph.df()
        mark('end')
    finally:
        emu('stop', name, check=False)
        shutil.copyfile(ph.run / 'serial.log', out / 'serial.log')
        shutil.move(str(ph.run / 'trace.log'), out / 'trace.log')
        json.dump(marks, open(out / 'marks.json', 'w'))
        json.dump(dict(df=dfs, tree=trees), open(out / 'df.json', 'w'), indent=1)
    for k, v in dfs.items():
        if isinstance(v, dict):
            print(f'df {k}: {v["used"]} of {v["blocks"]} blocks of {v["bsize"] // 1024} KiB')


if __name__ == '__main__':
    main()
