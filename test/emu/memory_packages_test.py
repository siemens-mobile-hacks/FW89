#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Packages run from the card without installing them (doc/apps-store.md, "Without installing").

Boots build/<board>/ with an empty apps area, or with --ram the RAM-boot image (which leaves
Java and FFmpeg out), and a card with packages:
  - Files opens j2me.pkg89: the choice of Run and Install (installed images only:
    build/check/memory-<case>/open.png), Run loads it; a MIDlet then runs on it;
  - video.pkg89 brings its FFmpeg along from ffmpeg.pkg89 beside it, and an H.264 clip plays
    (with --ram, the image has the video app: ffmpeg.pkg89 alone, a Motion JPEG clip plays and
    an oversized H.264 clip is refused);
  - alone.pkg89, whose library isn't there, says which file it needs and leaves nothing;
  - a collection asks which of its packages to run (choose.png); shout brings textutil;
  - a library others use: the question lists the apps (users.png) and removes them all in one go,
    in memory and, on an installed image, installed ones;
  - an installed library has its users in memory listed too, and an installed module ends the use
    of its copy in memory;
  - with --ram, a built-in app's package runs in its place, and FFmpeg takes the room of Java, which nothing runs of.

  test/emu/memory_packages_test.py --board el71|s75 [--ram] [--name NAME] [--no-build]
"""
import argparse
import errno
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools/emu'), str(ROOT / 'test/emu')]
import emu  # noqa: E402
from key_log import QEMU_KEYS  # noqa: E402
from ramboot_test import SPEED, UI_UP, boot as ram_boot  # noqa: E402

PY = sys.executable
GEN = {'el71': 'sgold2-240x320', 's75': 'sgold2-132x176'}
ANSI = re.compile(r'\x1b\[[0-9;]*m')
BAD = re.compile(r'assert|unclaimed|PANIC|up_assert|wdt: .*(missed|late|ran out)')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=tuple(GEN))
    p.add_argument('--ram', action='store_true', help='the RAM-boot image')
    p.add_argument('--name', help='emulator instance (default: memory-<board>[-ram])')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    a = p.parse_args()
    case = a.board + ('-ram' if a.ram else '')
    name = a.name or f'memory-{case}'
    out = ROOT / 'build/check' / f'memory-{case}'
    out.mkdir(parents=True, exist_ok=True)
    log = ROOT / 'build/run' / name / 'serial.log'
    failures = []

    def run(*cmd):
        print('+', ' '.join(str(c) for c in cmd), flush=True)
        return subprocess.run([str(c) for c in cmd], cwd=ROOT).returncode == 0

    def ctl(*args):
        return run(PY, 'tools/emu/emu.py', *args)

    def text(start=0):
        return ANSI.sub('', log.read_bytes()[start:].decode('utf-8', 'replace')) \
            if log.exists() else ''

    def mark():
        return log.stat().st_size

    def check(ok, what):
        print(f'{"ok" if ok else "FAIL"} memory: {what}', flush=True)
        if not ok:
            failures.append(what)
        return ok

    def wait(pattern, start, timeout=30):
        end = emu.PhoneDeadline(name, timeout)
        while not end.expired():
            m = re.search(pattern, text(start), re.M)
            if m:
                return m
            time.sleep(0.2)
        print(f'memory: no {pattern!r} within {timeout} s', flush=True)
        return None

    def send(line, pattern, timeout=15):
        start = mark()
        ctl('serial', name, '--send', line + r'\n', '--timeout', '1')
        return wait(pattern, start, timeout)

    def term(line, pattern, timeout=60):
        return send(f'fw89 terminal type {line}', pattern, timeout)

    def key(role):
        ctl('key', name, keys[role])
        emu.phone_sleep(name, 1)

    def shot(label):
        ctl('shot', name, out / f'{label}.png')

    def run_file(path, done, timeout=90):
        """Opens PATH in Files as the user would, and Run where Files asks."""
        start = mark()
        check(send(f'fw89 files open {path}', r'files: OK'), f'Files opens {path}')
        emu.phone_sleep(name, 1)
        if not a.ram:
            shot('open')
            key('center')
        return wait(done, start, timeout)

    roles = tomllib.loads((ROOT / f'boards/{a.board}.toml').read_text())['keys']
    keys = {r: QEMU_KEYS[roles[r]] for r in ('center', 'soft_left', 'soft_right', 'down')}
    if not a.no_build and not run(PY, 'tools/fw89.py', 'build', '--board', a.board,
                                  *(['--ram'] if a.ram else [])):
        sys.exit(f'FAIL {case}: memory-packages: the build failed')
    build = ROOT / (f'build/{a.board}-ram' if a.ram else f'build/{GEN[a.board]}')
    work = Path(tempfile.mkdtemp(prefix='memory-packages-'))
    try:
        card = work / 'card'
        (card / 'alone').mkdir(parents=True)
        for f in ('j2me', 'ffmpeg') + (() if a.ram else ('video',)):
            shutil.copy(build / f'packages/{f}.pkg89', card)
        shutil.copy(ROOT / 'test/java/hello.jar', card)
        # The installed image's: the RAM-boot image has this app built in.
        calculator = ROOT / f'build/{GEN[a.board]}/packages/calculator.elf'
        calculator = a.ram and calculator.exists() and calculator
        ex = build / 'sdk/examples'
        shutil.copy(ex / 'counter.elf', card)
        pkg = [PY, 'tools/sdk/fw89pkg.py']
        for o, args in (
                ('alone/alone.pkg89', ['pkg', '--name', 'alone', '--title', 'Alone', ex / 'shout.elf']),
                ('textutil.pkg89', ['pkg', '--name', 'textutil', ex / 'textutil.so']),
                ('talk.pkg89', ['pkg', '--name', 'talk', '--title', 'Talk', ex / 'shout.elf']),
                *([('calculator.pkg89', ['pkg', '--name', 'calculator', calculator])]
                  if calculator else []),
                ('all.pkg89', ['collect', '--name', 'all', card / 'talk.pkg89',
                               card / 'textutil.pkg89', ex / 'counter.elf'])):
            if not run(*pkg, args[0], '-o', card / o, '--version', '1.0', *args[1:]):
                sys.exit(f'FAIL {case}: memory-packages: {o} does not build')
        # FFmpeg's data and code both occupy RAM on a RAM boot. Motion JPEG leaves
        # enough room for the video engine's 1.5 MiB reserve.
        codec = (['mjpeg', '-threads', '1', '-pix_fmt', 'yuvj420p'] if a.ram
                 else ['libx264', '-profile:v', 'baseline', '-pix_fmt', 'yuv420p'])
        if not run('ffmpeg', '-v', 'error', '-f', 'lavfi', '-i',
                   'testsrc2=size=160x120:rate=10:duration=30', '-c:v', *codec, card / 'clip.mp4'):
            sys.exit(f'FAIL {case}: memory-packages: no clip')
        if a.ram and not run('ffmpeg', '-v', 'error', '-f', 'lavfi', '-i',
                             'testsrc2=size=1920x1080:rate=5:duration=1', '-c:v', 'libx264',
                             '-preset', 'veryfast', '-profile:v', 'high', '-refs', '4', '-bf', '3',
                             '-pix_fmt', 'yuv420p', card / 'oversized.mp4'):
            sys.exit(f'FAIL {case}: memory-packages: no oversized clip')
        if a.ram:
            flash = Path(os.environ[f'FW89_FULLFLASH_{a.board.upper()}'])
        else:
            flash = work / 'flash.bin'
            if not run(PY, 'tools/fw89.py', 'flash', '--board', a.board,
                       '--no-samples', '--no-default-packages', '--out', flash):
                sys.exit(f'FAIL {case}: memory-packages: the flash failed')
        try:
            ctl('start', name, '--device', f'siemens-{a.board}', '--flash', flash, '--serial',
                '--rw', '--sdcard', card, *(['--wait-serial'] if a.ram else []))
            if a.ram:
                ram_boot(name, build / f'fw89-{a.board}.bin', SPEED['fw89'], UI_UP, 240,
                         failures)
            else:
                check(wait('input: END released', 0, 150), 'boots')
            emu.phone_sleep(name, 3)
            send('fw89 test-cfg hold=1 noanim=1', 'test-cfg: OK')
            check(send('fw89 terminal mirror', 'terminal: OK'), 'the terminal answers')

            # Java, and a MIDlet on it.
            check(send('fw89 java midlet /card/hello.jar', r'java: [^\n]*\n[^\n]*|javad: [^\n]*'),
                  'java without its package answers')
            check(run_file('/card/j2me.pkg89', r'store: run .*\(0\)'), 'j2me.pkg89 loads')
            check(wait(r'program: j2me loaded|ui: .*j2me|store: \d+ modules in memory', 0, 5) and
                  send('fw89 ui-state', r'ui-state: files/folder', 5),
                  'and Files stays in front: Java by itself has nothing to show')
            shot('java')
            start = mark()
            send('fw89 java midlet /card/hello.jar', r'java: (OK|FAIL)', 30)
            emu.phone_sleep(name, 6)
            check(send('fw89 java status', r'java: status (running|exited|idle)[^\n]*', 10) and
                  not re.search(r'failed -|NoClassDef', text(start)), 'a MIDlet runs on it')
            shot('midlet')
            send('fw89 java stop', r'java: (OK|FAIL)', 30)
            check(term('ls /app/bin', r'terminal\| j2me\.elf'), '/app/bin has j2me.elf')
            send('fw89 terminal type open j2me', r'terminal: OK')
            emu.phone_sleep(name, 1)
            start = mark()
            key('soft_right')
            check(wait('program: j2me unloaded', start, 15), 'Java closes')

            # Video: its library comes along from the same folder.
            check(run_file('/card/ffmpeg.pkg89' if a.ram else '/card/video.pkg89',
                           r'store: run .*\(0\)', 120), 'FFmpeg loads for the video app')
            shot('video-loaded')
            if a.ram:
                check('left memory to make room' in text(),
                      'Java, which nothing runs of, makes room for it')
            check(term('ls /app/lib', r'terminal\| ffmpeg\.so'), 'FFmpeg is there')
            if a.ram:
                start = mark()
                opened = send('fw89 files open /card/oversized.mp4', r'files: OK')
                state = send('fw89 video state',
                             r'^video: oversized\.mp4 closed pos 0 dur 0 shown 0 [^\r\n]*'
                             rf'\berr -{errno.EFBIG}\b', 5)
                check(opened and state and 'video: too large:' in text(start),
                      'the oversized clip is refused')
            start = mark()
            send('fw89 files open /card/clip.mp4', r'files: OK')
            emu.phone_sleep(name, 6)
            shot('video')
            check(send('fw89 ui-state', r'ui-state: video/', 5), 'the clip opens')
            check(send('fw89 video state', r'^video: clip\.mp4 (playing|ended) pos \d+ dur \d+ '
                       r'shown [1-9]\d* [^\r\n]*\berr 0\b', 5) and
                  not re.search(r'video: .*(fail|error)|-65', text(start)), 'and plays')
            for _ in range(2):
                key('soft_right')

            # A library that isn't there.
            m = run_file('/card/alone/alone.pkg89', r'store: run .*\n', 60)
            check(m and 'textutil.pkg89' in m.group(0) and '(0)' not in m.group(0),
                  f'a missing library is named ({m and m.group(0).strip()})')
            shot('missing')
            key('soft_right')

            # A collection: pick one.
            check(send('fw89 files open /card/all.pkg89', r'files: OK'), 'the collection opens')
            emu.phone_sleep(name, 1)
            if not a.ram:
                key('center')
            shot('choose')
            key('down')
            start = mark()
            key('center')
            check(wait(r'store: run Talk: .*\(0\)', start, 60), 'its first package loads')
            emu.phone_sleep(name, 2)
            shot('talk')
            check(term('shout hello', r'terminal\| OLLEH'), 'shout runs with textutil beside it')
            check(term('load /card/all.pkg89', r'terminal\| load /card/all\.pkg89 talk'),
                  'the terminal lists a collection\'s programs')
            check(term('load /card/all.pkg89 counter', r'terminal\| Counter is ready') and
                  term('open counter', r'terminal: OK'), 'and loads the one named')
            check(term('packages', r'terminal\| counter [^\n]*in memory'),
                  '"packages" lists it as in memory')
            if calculator:
                check(run_file('/card/calculator.pkg89', r'store: run .*\(0\)') and
                      wait(r'ui: calculator loaded', 0, 10),
                      'the package of a built-in app runs in its place')

            # The library goes with its users, in one go.
            check(send('fw89 files option /app/lib/textutil.so files.uninstall',
                       r'files: (OK|FAIL)[^\n]*'), 'Files asks about textutil.so')
            emu.phone_sleep(name, 1)
            shot('users')
            start = mark()
            key('soft_left')
            check(wait(r'store: textutil .*\(0\)', start, 60), 'textutil goes with its users')
            emu.phone_sleep(name, 2)
            check(not term('ls /app/bin', r'terminal\| shout\.elf', 3), 'and shout with it')

            if not a.ram:
                check(term('install /card/textutil.pkg89', r'terminal\| .*installed') and
                      term('install /card/talk.pkg89', r'terminal\| .*installed'),
                      'textutil and Talk install')
                start = mark()
                check(term('uninstall textutil', r'terminal\| uninstall -a textutil'),
                      'the terminal lists the users')
                check(term('uninstall -a textutil', r'terminal\| .*uninstalled'),
                      'and uninstalls them all')
                check(term('install /card/textutil.pkg89', r'terminal\| .*installed') and
                      term('load /card/talk.pkg89', r'terminal\| Talk is ready') and
                      term('uninstall textutil', r'terminal\| uninstall -a textutil'),
                      'a program in memory counts as a user of an installed library')
                check(term('uninstall -a textutil', r'terminal\| .*uninstalled') and
                      not term('ls /app/bin', r'terminal\| shout\.elf', 3), 'and goes with it')
                check(term('install /card/counter.elf', r'terminal\| .*installed') and
                      not term('packages', r'terminal\| counter [^\n]*in memory', 3),
                      'an installed module replaces its copy in memory')
            bad = [x for x in text().splitlines() if BAD.search(x)]
            check(not bad, 'no assertion or unclaimed fault' + (f' ({bad[0]})' if bad else ''))
        finally:
            ctl('stop', name)
            if log.exists():
                shutil.copyfile(log, out / 'serial.log')
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print(f'{"FAIL" if failures else "PASS"} {case}: memory-packages', flush=True)
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
