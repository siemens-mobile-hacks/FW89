#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""What the player's screen draws while a song plays ("fw89 gfx-stats", debug image): with a title
that scrolls it goes on moving, with the screen dark nothing is drawn and the song goes on, the key
that lights the screen has it drawn again, and in front of another app the player draws nothing.

  test/emu/player_draw_test.py --board s75|el71|s68|c81 [--name N] [--no-build]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'test/emu'), str(ROOT / 'tools/emu')]
import emu  # noqa: E402
from uidemo import EMU, Phone, emu_ok, run  # noqa: E402

SECONDS = 6
TITLE = 'A rather long song title that never fits into one line'


def frames(phone, seconds=SECONDS):
    """Frames drawn in SECONDS, once what the last key changed is drawn."""
    emu.phone_sleep(phone.name, 2)
    if not emu_ok('serial', phone.name, '--send', r'fw89 gfx-stats reset\r', '--expect',
                  'gfx-stats: reset'):
        raise RuntimeError('gfx-stats reset: no answer')
    start = phone.size()
    emu.phone_sleep(phone.name, seconds)
    if not emu_ok('serial', phone.name, '--send', r'fw89 gfx-stats\r', '--expect',
                  'gfx-stats: done'):
        raise RuntimeError('gfx-stats: no answer')
    return int(re.search(rb'gfx-stats: window \d+ ms frames (\d+)',
                         phone.log.read_bytes()[start:])[1])


def position(phone):
    start = phone.size()
    emu_ok('serial', phone.name, '--send', r'fw89 audio status\r', '--expect', 'audio: status')
    found = re.search(rb'audio: status state=(\w+) pos=(\d+)', phone.log.read_bytes()[start:])
    return (found[1].decode(), int(found[2])) if found else ('?', 0)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--board', default='s75', choices=('el71', 's75', 'c81', 's68', 'c81'))
    ap.add_argument('--name', default='player-draw')
    ap.add_argument('--no-build', action='store_true')
    a = ap.parse_args()
    fw89 = [sys.executable, ROOT / 'tools/fw89.py']
    if not a.no_build:
        run([*fw89, 'build', '--board', a.board, '--debug'])
    failures = []

    def check(ok, what):
        print(f'draw: {"" if ok else "FAIL "}{what}', flush=True)
        if not ok:
            failures.append(what)

    with tempfile.TemporaryDirectory(prefix='fw89-draw-', dir=ROOT / 'build') as tmp:
        tmp = Path(tmp)
        (tmp / 'data').mkdir()
        (tmp / 'card').mkdir()
        subprocess.run(['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i',
                        'sine=440:duration=600:sample_rate=22050', '-ac', '1', '-b:a', '32k',
                        '-metadata', f'title={TITLE}', '-metadata', 'artist=Artist',
                        str(tmp / 'card/song.mp3')], check=True)
        run([*fw89, 'flash', '--board', a.board, '--debug', '--base',
             os.environ[f'FW89_FULLFLASH_{a.board.upper()}'], '--out', tmp / 'flash.bin',
             '--data-dir', tmp / 'data'])
        run(EMU + ['start', a.name, '--device', f'siemens-{a.board}', '--flash',
                   tmp / 'flash.bin', '--serial', '--gsm', 'off', '--sdcard', tmp / 'card'])
        phone = Phone(a.name, a.board)

        def key(*names):
            for name in names:
                err = phone.key(name)
                if err:
                    raise RuntimeError(err)

        def command(text):
            err = phone.command(text)
            if err:
                raise RuntimeError(err)

        try:
            if not phone.wait(re.compile(rb'fw89_main: ui 0\r?\n'), 0, 180):
                raise RuntimeError('no UI')
            if b'input: END held at start' in phone.log.read_bytes():
                phone.wait(re.compile(rb'input: END released'), 0, 60)
            command('test-cfg trace=1 hold=1 lang=en theme=dark')
            key('center', '0', 'up', 'center', 'center')
            check(phone.path == 'music/now-playing', f'the player is open: {phone.path}')
            # 28 pixels a second, with a pause of 1.2 s at each end.
            lit = frames(phone)
            check(lit > 10 * SECONDS, f'lit, a long title scrolls: {lit} frames in {SECONDS} s')

            command('test-cfg hold=0')
            start = phone.size()
            if not phone.wait(re.compile(rb'powerd: screen off'), start, 150):
                raise RuntimeError('the screen stays lit')
            before = position(phone)
            dark = frames(phone)
            after = position(phone)
            check(dark == 0, f'dark: {dark} frames')
            check(after[0] == 'playing' and after[1] > before[1], f'dark, the song: {before} {after}')

            command('test-cfg hold=1')
            start = phone.size()
            key('down')
            check(b'ui: key woke the screen' in phone.log.read_bytes()[start:], 'a key lights it')
            lit = frames(phone)
            check(lit > 10 * SECONDS, f'lit again: {lit} frames')
            check(phone.path == 'music/now-playing', f'still the player: {phone.path}')

            key('end', 'center', 'hash')
            other = frames(phone)
            check(other <= 2, f'another app in front ({phone.path}): {other} frames')
            check(position(phone)[0] == 'playing', 'the song goes on')
        except RuntimeError as e:
            check(False, str(e))
        finally:
            subprocess.run([*map(str, EMU), 'stop', a.name], check=False)
    print('PASS: drawn only what is seen' if not failures else f'FAIL: {len(failures)}')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
