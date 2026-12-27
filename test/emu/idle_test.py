#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of the idle screen, the main menu and the keypad lock
(doc/ui/README.md) on the phone as built: the debug image with the generated fixtures in
/data/music/samples (tools/fw89.py flash) and a directory card holding two pictures made here.

One instance, in this order:
  1. test/ui/idle.walk (shared with the host test ctest ui.idle.<board>): the idle screen in its
     states, the menu, locking, the lock card, unlocking, against
     test/emu/<board>/goldens/idle-*.png.
  2. test/emu/idle-apps.walk: the card's free space, every app opened from the menu and back to
     the idle screen with END held (the screen ids come from the UI's "ui: shown" lines), the
     switcher, a song started in Music on the idle widget and in the menu, a user wallpaper;
     goldens test/emu/<board>/goldens/idle-apps-*.png.
  3. Keypad lock, an event-log check: after holding #, every key, the media keys and END too,
     reaches the UI ("ui: key press ...") and is blocked ("ui: locked, key N
     blocked") with the lock card in front, while a song plays and while none does, also held and
     from a dark screen, and the volume and the playback stay; holding # unlocks, and they act.
     END held does nothing.
  4. Up leaves the track and playback state unchanged while stopped, playing and paused.
     Right advances to the next song.
  5. Wallpaper: a JPEG is fitted (colours of the picture's two halves where nothing covers it);
     the PNG of step 2 stays over a reset; "default" brings the theme's back.

  test/emu/idle_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build] [--update-goldens]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/emu'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import audio  # noqa: E402
import audiod_test as at  # noqa: E402
import player_test as pt  # noqa: E402
import uidemo  # noqa: E402
import emu  # noqa: E402

SHARED_WALK = ROOT / 'test/ui/idle.walk'
APPS_WALK = Path(__file__).resolve().parent / 'idle-apps.walk'
SAMPLES = 6
CFG = 'test-cfg trace=1 noanim=1 hold=1 clock=09:05 date=2026-12-07 lang=en theme=dark'
BLOCKED = ['center', 'soft_left', 'soft_right', 'up', 'down', 'left', 'right', 'send', 'camera',
           'music', 'app_switcher', 'end', '1', '0', 'star', 'volume_down', 'volume_up',
           'play_pause', 'volume_down:1500', 'play_pause:1000']
LOCKED_LINE = re.compile(rb'ui: locked, key \d+ blocked\r?\n')
# The photo: its top 40 % one colour, the rest another (2000 x 1500, cropped to the screen).
PHOTO_TOP, PHOTO_BOTTOM = (230, 60, 40), (40, 90, 200)
COLOUR_TOL = 24
# Points the idle screen leaves uncovered (fractions of the width and height), above and below
# the photo's split at 40 %.
FREE_POINTS = [(0.92, 0.12), (0.92, 0.48)]
SOUND_DB = -45.0


def make_card(card):
    pics = card / 'Pictures'
    pics.mkdir(parents=True, exist_ok=True)
    y, x = np.mgrid[0:360, 0:480]
    img = np.zeros((360, 480, 3), np.uint8)
    img[..., 0] = (x * 255 // 479).astype(np.uint8)
    img[..., 1] = (y * 255 // 359).astype(np.uint8)
    img[..., 2] = np.where(((x + y) // 24) % 2 == 0, 200, 60).astype(np.uint8)
    Image.fromarray(img).save(pics / 'wall.png')
    photo = Image.new('RGB', (2000, 1500), PHOTO_BOTTOM)
    photo.paste(PHOTO_TOP, (0, 0, 2000, 600))
    photo.save(pics / 'photo.jpg', quality=90)


def log_since(walker, start):
    return walker.log.read_bytes()[start:]


def lock_check(walker, ph, failures):
    """Step 3."""
    def key(name, want):
        err = walker.key(name)
        if err:
            failures.append(f'lock: {name}: {err}')
            return False
        if walker.path != want:
            failures.append(f'lock: {name}: front is {walker.path}, expected {want}')
            return False
        return True

    def media():
        st = ph.status()
        ans = ph.cmd('fw89 sys', r'sys:[^\r\n]* volume=\d+[^\r\n]*' + at.NL, 15)
        volume = re.search(r' volume=(\d+)', ans or '')
        return st and st['state'], volume and volume.group(1)

    if not key('hash:long', 'home+toast'):
        return
    before = media()
    for name in BLOCKED:
        start = walker.size()
        if not key(name, 'home+lock'):
            continue
        seg = log_since(walker, start)
        if b'ui: key press' not in seg:
            failures.append(f'lock: {name}: no "ui: key press" (the key never reached the UI)')
        n = len(LOCKED_LINE.findall(seg))
        if n != 1:
            failures.append(f'lock: {name}: {n} "ui: locked, key ... blocked" lines, want 1')
    emu.phone_sleep(ph.name, 1)
    if media() != before or None in before:
        failures.append(f'lock: the keys changed (playback, volume) {before} to {media()}')
    ph.cmd('fw89 test-cfg hold=0', r'test-cfg: OK', 15)  # which keeps the screen lit
    for name in ('volume_up', 'play_pause'):
        key('hash:long', 'home+toast')
        start = walker.size()
        key('hash:long', 'home+toast')  # locked again: dark after 3 s
        if not walker.wait(re.compile(rb'powerd: screen off'), start, 10):
            failures.append(f'lock: {name}: no dark screen before it')
            continue
        walker.key(name)  # only lights it
        key(name, 'home+lock')
    ph.cmd('fw89 test-cfg hold=1', r'test-cfg: OK', 15)
    if media() != before:
        failures.append(f'lock: in the dark the keys changed {before} to {media()}')
    start = walker.size()
    err = walker.key('end:long')
    emu.phone_sleep(ph.name, 2)
    if err or re.search(rb'powerd: (screen|switch) off', log_since(walker, start)):
        failures.append(f'lock: held END: {err or "not ignored"}')
    key('soft_left', 'home+lock')
    key('hash:long', 'home+toast')
    key('volume_down', 'home+hud')
    key('volume_up', 'home+hud')
    for want in ('playing', 'paused'):
        key('play_pause', 'home+toast')
        emu.phone_sleep(ph.name, 1)
        st = ph.status()
        if not st or st['state'] != want:
            failures.append(f'unlocked: play_pause left audiod {st and st["state"]}, want {want}')
        if want == 'playing':
            key('hash:long', 'home+toast')
            for name in ('play_pause', 'volume_up'):
                key(name, 'home+lock')
            st = ph.status()
            if not st or st['state'] != 'playing':
                failures.append(f'lock: a song was stopped: {st and st["state"]}')
            key('hash:long', 'home+toast')
    key('center', 'menu')
    key('end', 'home')
    print(f'lock: {len(BLOCKED)} keys blocked, volume and playback {before} kept, unlocked',
          flush=True)


def capture(name):
    rate, x = audio.read_wav(ROOT / 'build/run' / name / 'audio.wav')
    return rate, audio.mono(x)


def widget_check(walker, ph, board, failures):
    """Up must not start, pause or resume playback. Right still skips."""
    def press(name):
        err = walker.key(name)
        if err or walker.path != 'home':
            failures.append(f'widget: {name}: {err or "front is " + walker.path}')
            return False
        return True

    def state():
        return ph.status() or {'state': None, 'track': -1}

    def check_up():
        old = state()
        press('up')
        time.sleep(0.5)
        new = state()
        if not old['state'] or (old['state'], old['track']) != (new['state'], new['track']):
            failures.append(f'widget: Up changed playback {old} -> {new}')

    check_up()
    ph.cmd('fw89 media all 0', r'media: all 0', 15)
    emu.phone_sleep(ph.name, 1)
    check_up()
    ph.audio('pause')
    check_up()
    ph.audio('resume')
    st = state()
    before = st['track']
    if not press('right'):
        return
    emu.phone_sleep(ph.name, 1.5)
    st = state()
    print(f'widget: Right: track {before} -> {st["track"]}, {st["state"]}', flush=True)
    if st['track'] == before or st['state'] != 'playing':
        failures.append(f'widget: Right did not go to the next song ({before} -> {st})')
    emu_shot(ph.name, ROOT / 'build/run' / ph.name / 'idle-widget-playing.png')
    ph.audio('pause')


def emu_shot(name, path):
    return uidemo.emu_ok('shot', name, path)


def pixels(path, points):
    im = Image.open(path).convert('RGB')
    w, h = im.size
    return [im.getpixel((int(fx * w), int(fy * h))) for fx, fy in points]


def close(a, b, tol):
    return all(abs(x - y) <= tol for x, y in zip(a, b))


def wallpaper_check(walker, a, rundir, failures):
    """Step 5."""
    err = walker.command('wallpaper /card/Pictures/photo.jpg')
    shot = rundir / 'idle-wallpaper-jpg.png'
    if err or not emu_shot(walker.name, shot):
        failures.append(f'wallpaper: JPEG: {err or "no screenshot"}')
        return
    got = pixels(shot, FREE_POINTS)
    print(f'wallpaper: JPEG: {got} where the picture is {PHOTO_TOP}, {PHOTO_BOTTOM}', flush=True)
    for g, want in zip(got, (PHOTO_TOP, PHOTO_BOTTOM)):
        if not close(g, want, COLOUR_TOL):
            failures.append(f'wallpaper: JPEG: {g} where the picture is {want}')
    err = walker.command('wallpaper /card/Pictures/wall.png')
    before = rundir / 'idle-wallpaper-before-reset.png'
    if err or not emu_shot(walker.name, before):
        failures.append(f'wallpaper: PNG: {err or "no screenshot"}')
        return
    start = walker.size()
    uidemo.emu_ok('mon', walker.name, 'system_reset')
    if not walker.wait(re.compile(rb'fw89_main: ui -?\d+\r?\n'), start, 120):
        failures.append('wallpaper: FW89 did not start again after the reset')
        return
    walker.traced = False
    err = walker.command(CFG)
    after = rundir / 'idle-wallpaper-after-reset.png'
    if err or not emu_shot(walker.name, after):
        failures.append(f'wallpaper: after the reset: {err or "no screenshot"}')
        return
    want, got = pixels(before, FREE_POINTS), pixels(after, FREE_POINTS)
    print(f'wallpaper: PNG before the reset {want}, after {got}', flush=True)
    if want != got:
        failures.append(f'wallpaper: not kept over a reset ({want} before, {got} after)')
    err = walker.command('wallpaper default')
    theme = rundir / 'idle-wallpaper-default.png'
    golden = uidemo.emu_golden(a.board, 'idle-apps-home-card.png', a.update_goldens)
    if err or not emu_shot(walker.name, theme):
        failures.append(f'wallpaper: default: {err or "no screenshot"}')
        return
    want, got = pixels(golden, FREE_POINTS), pixels(theme, FREE_POINTS)
    if want != got:
        failures.append(f'wallpaper: "default" shows {got}, the theme\'s is {want}')


def check(a, base):
    failures = []
    out = ROOT / 'build' / f'{a.board}-debug'
    work = out / 'idle-test'
    if not a.no_build:
        pt.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
    work.mkdir(parents=True, exist_ok=True)
    flash = work / 'flash.bin'
    audio_dir = work / 'data'
    tracks = audio_dir / 'music/samples'
    pt.run([sys.executable, ROOT / 'tools/samples/gen.py', '--out', tracks])
    (tracks / 'PROVENANCE').unlink()
    pt.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
            '--base', base, '--data-dir', audio_dir, '--out', flash])
    card = work / 'card'
    shutil.rmtree(card, ignore_errors=True)
    make_card(card)
    name = a.name
    rundir = ROOT / 'build/run' / name
    walker = uidemo.Phone(name, a.board)
    ph = pt.Phone(name, a.board)
    try:
        if not pt.start(name, a.board, flash, card):
            return ['no "fw89_main: ui" at boot']
        songs = ph.wait_library(SAMPLES)
        print(f'library has {songs} songs', flush=True)
        if songs != SAMPLES:
            return [f'library has {songs} songs, want {SAMPLES}']
        for path in (SHARED_WALK, APPS_WALK):
            walk_failures = []
            uidemo.walk(walker, a, rundir, walk_failures, path)
            failures += walk_failures
            if any(':' in f and not re.search(r'(differs|expected)', f) for f in walk_failures):
                return failures
        lock_check(walker, ph, failures)
        widget_check(walker, ph, a.board, failures)
        wallpaper_check(walker, a, rundir, failures)
    finally:
        uidemo.emu_ok('stop', name)
    for line in walker.log.read_text(errors='replace').splitlines():
        if line.startswith('ui: FAIL') or line.startswith('fw89_main: ui -'):
            failures.append(line.strip())
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81', 's68', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: idle-test-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true',
                   help='write the walks\' screenshots as the goldens')
    a = p.parse_args()
    a.name = a.name or f'idle-test-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'idle_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    failures = check(a, str(Path(base).resolve()))
    for f in failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not failures else "FAIL"} {a.board}: idle-test')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
