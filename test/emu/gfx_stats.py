#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Per-frame graphics cost by stage ("fw89 gfx-stats", debug image) in the emulator, for the
display-path spike (doc/display-path.md). Boots the debug image with game.jar (a
GameCanvas redrawing the whole screen every 50 ms) and a card with view.mp4 (240 x 180, 15
frames/s), then for each prototype setting ("fw89 gfx-proto"):
  - idle: the idle screen for IDLE_S (the clock's tick and the status bar);
  - menu: the main menu, DOWN pressed MENU_KEYS times;
  - list: "fw89 ui-bench" (a full-screen list redrawn and stepped);
  - java: game.jar (or --jar's) for RUN_S;
  - javapop: the same with a popup over the game ("ui-alert low-battery"), which LVGL draws on
    the MIDlet's frame;
  - heap: "fw89 free" on the idle screen, while the MIDlet runs, and back on the idle screen
    after it ended;
  - video: view.mp4 at the view's size, then full screen ("video rotate"), RUN_S each.
Before the settings, on a boot of its own (--only ...,yuvcmp): still.mp4 (one picture of
testsrc2, every frame the same) playing in the view and in full screen, a screenshot with the
prototype "yuv" off (the CPU's conversion) and one with it on (the DIF's colour matrix), and
the colour difference between them over the picture (yuvcmp-*.png).
Prints each scenario's gfx-stats lines with the setting, and writes them to build/check/
gfx-stats-<board>/stats.txt. Numbers are the emulator's: see the spike for what they mean.

  test/emu/gfx_stats.py --board el71|s75|s68|c81 [--protos off,dma2d,...] [--name N] [--no-build]
                        [--only idle,menu,list,java,javapop,heap,video,argb,yuvcmp]
                        [--jar PATH [--start-keys center,center,...]] [--run-s S]

--jar runs another MIDlet in the java scenarios (a game from the owner's corpus, never
committed), after pressing --start-keys (roles, 2 s apart) to get it past its menus.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
sys.path.insert(0, str(ROOT / 'tools/emu'))
import uidemo  # noqa: E402
import video_test  # noqa: E402
from key_log import QEMU_KEYS, qemu_keys  # noqa: E402
import emu  # noqa: E402

IDLE_S, RUN_S, MENU_KEYS = 6, 6, 8
PROTOS = ('dma2d', 'direct', 'area', 'yuv')
SETTINGS = 'off,dma2d,direct,area,direct+area,dma2d+direct+area'
ANSI = re.compile(r'\x1b\[[0-9;]*m')


class Phone:
    def __init__(self, name, keys):
        self.name, self.keys = name, keys
        self.log = ROOT / 'build/run' / name / 'serial.log'

    def cmd(self, text, end, timeout=30):
        start = self.log.stat().st_size
        uidemo.emu_ok('serial', self.name, '--send', f'fw89 {text}\\r', '--expect', end,
                      '--timeout', timeout)
        out = ANSI.sub('', self.log.read_bytes()[start:].decode(errors='replace'))
        return out.replace('\r', '')

    def key(self, role, wait=0.4):
        uidemo.emu_ok('key', self.name, self.keys[role])
        emu.phone_sleep(self.name, wait)

    def stats(self):
        out = self.cmd('gfx-stats', r'gfx-stats: done')
        return [line for line in out.splitlines() if line.startswith('gfx-stats: ')
                and 'done' not in line]


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: gfx-<board>)')
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--protos', default=SETTINGS,
                   help='settings to measure: off, a prototype, or several joined by +')
    p.add_argument('--only', default='idle,menu,list,java,video,argb')
    p.add_argument('--jar', type=Path, help='the MIDlet of the java scenarios (default game.jar)')
    p.add_argument('--start-keys', default='', help='roles pressed after its start, 2 s apart')
    p.add_argument('--run-s', type=float, default=RUN_S, help='seconds each scenario is measured')
    a = p.parse_args()
    run_s = a.run_s
    name = a.name or f'gfx-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'gfx_stats: set FW89_FULLFLASH_{a.board.upper()} or --base')
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board,
                    '--debug'])
    out = ROOT / 'build/check' / f'gfx-stats-{a.board}'
    shutil.rmtree(out, ignore_errors=True)
    (out / 'clips').mkdir(parents=True)
    (out / 'data/Java').mkdir(parents=True)
    for f in ('game.jar', 'game.jad'):
        shutil.copyfile(ROOT / 'test/java' / f, out / 'data/Java' / f)
    jar = 'game'
    if a.jar:
        jar = 'corpus'
        shutil.copyfile(a.jar, out / 'data/Java/corpus.jar')
        if a.jar.with_suffix('.jad').exists():
            shutil.copyfile(a.jar.with_suffix('.jad'), out / 'data/Java/corpus.jad')
    video_test.ff('-f', 'lavfi', '-i', 'testsrc2=s=240x180:r=15:d=60', '-c:v', 'libx264',
                  '-profile:v', 'baseline', '-g', '15', '-pix_fmt', 'yuv420p', out / 'clips/view.mp4')
    video_test.ff('-f', 'lavfi', '-i', 'testsrc2=s=240x180:r=15:d=1', '-frames:v', '1',
                  out / 'still.png')
    video_test.ff('-loop', '1', '-framerate', '15', '-i', out / 'still.png', '-t', '60',
                  '-c:v', 'libx264', '-profile:v', 'baseline', '-g', '1', '-qp', '16',
                  '-pix_fmt', 'yuv420p', out / 'clips/still.mp4')
    card = out / 'card.img'
    video_test.make_card(card, out / 'clips')
    flash = out / 'flash.bin'
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--base', Path(base).resolve(), '--data-dir', out / 'data', '--no-samples',
                '--out', flash])
    import tomllib
    roles = tomllib.loads((ROOT / f'boards/{a.board}.toml').read_text())['keys']
    ph = Phone(name, qemu_keys(a.board, roles))
    only = a.only.split(',')
    report = []

    def record(setting, scenario, lines):
        for line in lines:
            text = f'{a.board} {setting} {scenario} {line.split(": ", 1)[1]}'
            print(text, flush=True)
            report.append(text)

    def boot():
        uidemo.emu_ok('stop', name)
        if not uidemo.emu_ok('start', name, '--device', f'siemens-{a.board}', '--flash', flash,
                             '--serial', '--sdcard', card):
            sys.exit('gfx_stats: the emulator did not start')
        uidemo.emu_ok('wait', name, '--serial', r'storaged: mounted /card', '--timeout', 240)
        emu.phone_sleep(name, 3)
        ph.cmd('test-cfg hold=1 noanim=1', r'\n', 5)

    def free():
        out = ph.cmd('free', r'fw89: free midlet-heap \d+')
        return ['gfx-stats: ' + line.split('fw89: ', 1)[1] for line in out.splitlines()
                if line.startswith('fw89: free ')]

    def home(scenario):
        """Each scenario starts on the idle screen."""
        for _ in range(3):
            if re.search(r'ui-state: home\b', ph.cmd('ui-state', r'ui-state: [^\n]*\n', 10)):
                return
            ph.key('end', 1.5)
        print(f'gfx_stats: not on the idle screen before {scenario}', flush=True)

    def yuvcmp():
        """Screenshots of the same picture converted by the CPU and by the DIF."""
        import numpy as np
        from PIL import Image

        def shot(tag):
            emu.phone_sleep(name, 4)  # the time over the picture hides 3 s after a change
            path = out / f'yuvcmp-{tag}.png'
            uidemo.emu_ok('shot', name, path)
            return np.asarray(Image.open(path).convert('RGB'), dtype=np.int32)

        home('yuvcmp')
        ph.cmd('gfx-proto yuv off', r'gfx-proto: ')
        ph.cmd('video open /card/Videos/still.mp4', r'\n', 30)
        for view in ('view', 'full'):
            if view == 'full':
                ph.cmd('video rotate', r'video rotate')
            cpu = shot(f'{view}-cpu')
            ph.cmd('gfx-proto yuv on', r'gfx-proto: ')
            dif = shot(f'{view}-dif')
            ph.cmd('gfx-proto yuv off', r'gfx-proto: ')
            back = shot(f'{view}-cpu-again')
            # Over the whole screen: only the picture can differ.
            m = re.search(r' view (\d+)x(\d+) ', ph.cmd('video state', r'video: [^\n]*\n'))
            pw, pht = (int(m.group(1)), int(m.group(2))) if m else (0, 0)
            d = dif - cpu
            diff = (d != 0).any(axis=2)
            lines = [f'gfx-stats: yuvcmp {view} picture {pw}x{pht}, the CPU\'s again '
                     f'{"the same" if np.array_equal(cpu, back) else "DIFFERS"}, '
                     f'{int(diff.sum())} of {pw * pht} picture pixels differ '
                     f'({100.0 * diff.sum() / max(pw * pht, 1):.1f} %)']
            for c, (ch, step) in enumerate((('R', 8), ('G', 4), ('B', 8))):
                steps, counts = np.unique(np.round(d[..., c][diff] / step), return_counts=True)
                hist = {int(k): int(v) for k, v in zip(steps, counts)}
                lines.append(f'gfx-stats: yuvcmp {view} {ch} DIF - CPU in steps of {step}: {hist}')
            record('-', 'yuvcmp', lines)
        ph.cmd('video rotate', r'video rotate')

    try:
        boot()
        if 'yuvcmp' in only:
            yuvcmp()
            boot()
        if 'argb' in only:
            shots = []
            for mode in ('rgb', 'argb'):
                res = ph.cmd(f'gfx-argb {mode}', r'gfx-argb: [^\n]*\n', 120)
                record('-', f'argb-{mode}', [line for line in res.splitlines()
                                             if line.startswith('gfx-argb: ')][-1:])
                shots.append(out / f'argb-{mode}.png')
                uidemo.emu_ok('shot', name, shots[-1])
            same = subprocess.run([sys.executable, ROOT / 'tools/emu/emu.py', 'compare',
                                   *shots], cwd=ROOT).returncode == 0
            record('-', 'argb', [f'gfx-stats: screenshots {"equal" if same else "DIFFER"}'])
            ph.cmd('ui-resume', r'\n', 5)
            emu.phone_sleep(name, 1)
        for i, setting in enumerate(a.protos.split(',')):
            if i or 'argb' in only:
                boot()
            on = [] if setting == 'off' else setting.split('+')
            for proto in [*PROTOS, *(p for p in on if p not in PROTOS)]:
                ph.cmd(f'gfx-proto {proto} {"on" if proto in on else "off"}', r'gfx-proto: ')
            if 'idle' in only:
                home('idle')
                ph.cmd('gfx-stats reset', r'gfx-stats: reset')
                emu.phone_sleep(name, IDLE_S)
                record(setting, 'idle', ph.stats())
            if 'menu' in only:
                home('menu')
                ph.key('center', 1.5)
                ph.cmd('gfx-stats reset', r'gfx-stats: reset')
                for _ in range(MENU_KEYS):
                    ph.key('down', 0.5)
                record(setting, 'menu', ph.stats())
                ph.key('end', 1.5)
            if 'list' in only:
                ph.cmd('gfx-stats reset', r'gfx-stats: reset')
                bench = ph.cmd('ui-bench', r'ui-bench: heap', 60)
                record(setting, 'list', ph.stats())
                for line in bench.splitlines():
                    if 'list render' in line:
                        record(setting, 'list', ['gfx-stats: ' + line])
            if {'java', 'javapop', 'heap'} & set(only):
                home('java')
                if 'heap' in only:
                    record(setting, 'heap-idle', free())
                ph.cmd(f'j2me run {jar}', r'\n', 10)
                emu.phone_sleep(name, RUN_S)
                for role in filter(None, a.start_keys.split(',')):
                    ph.key(role, 2)
                if 'heap' in only:
                    record(setting, 'heap-java', free())
                for scenario in ('java', 'javapop'):
                    if scenario not in only:
                        continue
                    if scenario == 'javapop':
                        ph.cmd('ui-alert low-battery 10', r'ui-alert: ')
                        emu.phone_sleep(name, 1)
                    ph.cmd('gfx-stats reset', r'gfx-stats: reset')
                    emu.phone_sleep(name, run_s)
                    record(setting, scenario, ph.stats())
                    uidemo.emu_ok('shot', name, out / f'{scenario}-{setting}.png')
                    if scenario == 'javapop':
                        ph.cmd('ui-alert none', r'ui-alert: ')
                ph.cmd('java stop', r'java: stop', 30)
                emu.phone_sleep(name, 2)
                if 'heap' in only:
                    # END alone minimises Java and leaves the last frame pinned.
                    if 'j2me/run' in ph.cmd('ui-state', r'ui-state: [^\n]*\n'):
                        ph.key('center', 1)
                    home('heap')
                    emu.phone_sleep(name, 2)
                    record(setting, 'heap-after', free())
            if 'video' in only:
                home('video')
                ph.cmd('video open /card/Videos/view.mp4', r'\n', 30)
                emu.phone_sleep(name, 4)
                ph.cmd('gfx-stats reset', r'gfx-stats: reset')
                emu.phone_sleep(name, RUN_S)
                record(setting, 'video-view', ph.stats())
                ph.cmd('video rotate', r'video rotate')
                emu.phone_sleep(name, 2)
                ph.cmd('gfx-stats reset', r'gfx-stats: reset')
                emu.phone_sleep(name, RUN_S)
                record(setting, 'video-full', ph.stats())
                ph.cmd('video state', r'video: [^\n]*\n')
    finally:
        uidemo.emu_ok('stop', name)
    (out / 'stats.txt').write_text('\n'.join(report) + '\n')
    print(f'gfx_stats: {out / "stats.txt"}', flush=True)


if __name__ == '__main__':
    main()
