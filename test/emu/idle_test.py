#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Acceptance run of the idle screen, the main menu and the keypad lock
(doc/tasks/T6.1-idle-menu.md) on the phone as built: the debug image with the built-in samples in
/data/music/samples (tools/fw89.py flash) and a directory card holding two pictures made here.

One instance, in this order:
  1. test/ui/idle.walk (shared with the host test ctest ui.idle.<board>): the idle screen in its
     states, the menu, locking, the lock card, unlocking, against
     test/emu/<board>/goldens/idle-*.png.
  2. test/emu/idle-apps.walk: the card's free space, every app opened from the menu and back to
     the idle screen with END held (the screen ids come from the UI's "ui: shown" lines), the
     switcher, a song started in Music on the idle widget and in the menu, a user wallpaper;
     goldens test/emu/<board>/goldens/idle-apps-*.png.
  3. Keypad lock, an event-log check: after holding #, every key other than the media keys,
     END held and # held reaches the UI ("ui: key press ...") and is blocked ("ui: locked, key N
     blocked") with the lock card in front; volume and play/pause act; holding # unlocks.
  4. The idle widget controls playback (EL71 on a stereo headset, S75 on its loudspeaker): Up
     plays (sound in the capture), Up pauses (no sound is captured while paused, and audiod's
     position stands still), Up resumes (sound again), Right goes to the next song.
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

SHARED_WALK = ROOT / 'test/ui/idle.walk'
APPS_WALK = Path(__file__).resolve().parent / 'idle-apps.walk'
SAMPLES = 6
CFG = 'test-cfg trace=1 noanim=1 hold=1 clock=09:05 date=2026-12-07 lang=en theme=dark'
BLOCKED = ['center', 'soft_left', 'soft_right', 'up', 'down', 'left', 'right', 'send', 'camera',
           'music', 'app_switcher', 'end', '1', '0', 'star']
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

    if not key('hash:long', 'home+toast'):
        return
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
    for name in ('volume_down', 'volume_up'):
        start = walker.size()
        key(name, 'home+hud')
        if LOCKED_LINE.search(log_since(walker, start)):
            failures.append(f'lock: {name} was blocked')
    for want in ('playing', 'paused'):
        start = walker.size()
        key('play_pause', 'home+toast')
        if LOCKED_LINE.search(log_since(walker, start)):
            failures.append('lock: play_pause was blocked')
        time.sleep(1)
        st = ph.status()
        if not st or st['state'] != want:
            failures.append(f'lock: play_pause left audiod {st and st["state"]}, want {want}')
    start = walker.size()
    key('end:long', 'home')  # locked: the screen off, the lock kept (D20)
    if not walker.wait(re.compile(rb'powerd: screen off'), start, 10):
        failures.append('lock: held END did not turn the screen off')
    else:
        key('soft_left', 'home')  # only lights it
    key('soft_left', 'home+lock')
    key('hash:long', 'home+toast')
    key('center', 'menu')
    key('end', 'home')
    print(f'lock: {len(BLOCKED)} keys blocked, volume and play/pause acted, unlocked', flush=True)


def capture(name):
    rate, x = audio.read_wav(ROOT / 'build/run' / name / 'audio.wav')
    return rate, audio.mono(x)


def widget_check(walker, ph, board, failures):
    """Step 4: Up plays, pauses and resumes; Right skips."""
    def press(name):
        err = walker.key(name)
        if err or walker.path != 'home':
            failures.append(f'widget: {name}: {err or "front is " + walker.path}')
            return False
        return True

    def state():
        st = ph.status()
        return st or {'state': None, 'pos': -1, 'track': -1}

    if board == 'el71':
        ph.plug('headset-stereo')
        time.sleep(1)
    ph.audio('vol 20')
    if not press('up'):
        return
    time.sleep(4)
    st = state()
    rate, x = capture(ph.name)
    loud = audio.rms_db(x[-rate:]) if len(x) >= rate else -200
    print(f'widget: Up: audiod {st["state"]} at {st["pos"]} ms; last second {loud:.1f} dBFS',
          flush=True)
    if st['state'] != 'playing' or loud < SOUND_DB:
        failures.append(f'widget: Up did not play ({st["state"]}, {loud:.1f} dBFS)')
    if not press('up'):
        return
    time.sleep(0.5)
    paused = state()
    n_paused = len(capture(ph.name)[1])
    time.sleep(3)
    later = state()
    rate, x = capture(ph.name)
    gap = x[n_paused:]
    gap_db = audio.rms_db(gap) if len(gap) else None
    print(f'widget: Up: audiod {paused["state"]} at {paused["pos"]} ms, 3 s later at '
          f'{later["pos"]} ms; {len(gap)} frames captured meanwhile'
          f'{f" at {gap_db:.1f} dBFS" if gap_db is not None else ""}', flush=True)
    if paused['state'] != 'paused' or later['pos'] != paused['pos']:
        failures.append(f'widget: Up did not pause ({paused} then {later})')
    if len(gap) and not audio.is_silent(gap):
        failures.append(f'widget: sound captured while paused ({gap_db:.1f} dBFS)')
    n_resumed = len(x)
    if not press('up'):
        return
    time.sleep(4)
    st = state()
    rate, x = capture(ph.name)
    after = x[max(n_resumed, len(x) - rate):]
    loud = audio.rms_db(after) if len(after) else -200
    print(f'widget: Up: audiod {st["state"]} at {st["pos"]} ms; {loud:.1f} dBFS after resuming',
          flush=True)
    if st['state'] != 'playing' or st['pos'] <= later['pos'] or loud < SOUND_DB:
        failures.append(f'widget: Up did not resume ({st}, {loud:.1f} dBFS)')
    before = st['track']
    if not press('right'):
        return
    time.sleep(1.5)
    st = state()
    print(f'widget: Right: track {before} -> {st["track"]}, {st["state"]}', flush=True)
    if st['track'] == before or st['state'] != 'playing':
        failures.append(f'widget: Right did not go to the next song ({before} -> {st})')
    emu_shot(ph.name, ROOT / 'build/run' / ph.name / 'idle-widget-playing.png')
    press('up')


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
    golden = ROOT / 'test/emu' / a.board / 'goldens' / 'idle-apps-home-card.png'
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
    pt.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
            '--base', base, '--out', flash])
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
    p.add_argument('--board', required=True, choices=['el71', 's75', 's68'])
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
