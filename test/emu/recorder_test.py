#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The voice recorder (doc/ui/README.md) on the phone: test/emu/recorder.walk, with goldens
test/emu/<board>/goldens/recorder-*.png. On the EL71 tools/emu/micfeed.py feeds the microphone a
1 kHz tone, which the recordings on the card must hold (ffmpeg decodes them); the emulated S75 has
no microphone and records silence (doc/emu-gaps/2026-12-06-microphone-input-silent.md). It records,
pauses, goes on behind the idle screen, plays, renames and deletes, and keeps the file when a call
comes, the card is pulled or the power goes. In a second start the phone is switched off while it records:
the recording must be on the card up to that moment. The "@" lines are test/emu/files_test.py's, and:
  @shot NAME            a shot without the parts in TIMES
  @recorded PATH A B    PATH is there and lasts A to B seconds (its size says so)
  @no-data-in DIR       DIR holds no file
  @call                 dials, waits for the recording to end, hangs up
  @open                 closes the recorder and opens it, New recording focused
  @power-cut            stops the emulator

  test/emu/recorder_test.py --board el71|s75 [--name N] [--no-build] [--update-goldens]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image

import files_test
import uidemo
from files_test import ROOT

files_test.TREE = [('note.txt', 'dat', 100)]
RATE, HEADER = 16000, 44  # 16-bit PCM, the recorder's best quality
# What runs on by itself: x0, y0, x1, y1 as parts of the screen.
TIMES = {'recording': [(0, .3, 1, .9)], 'paused': [(0, .3, 1, .9)], 'ask': [(0, 0, 1, .36), (0, .6, 1, .85)],
         'switcher': [(0, .12, 1, .75)], 'list': [(0, .3, 1, .6)],
         'options': [(0, .1, 1, .46)], 'delete': [(0, .1, 1, .85)]}


def seconds(size):
    return (size - HEADER) / 2 / RATE


class Run(files_test.Run):
    WALK = Path(__file__).resolve().parent / 'recorder.walk'

    def masked_shot(self, where, shot):
        out = self.rundir / f'recorder-{shot}.png'
        golden = uidemo.emu_golden(self.a.board, out.name, self.a.update_goldens)
        if err := uidemo.wait_registered(self.name):
            return self.fail(where, err)
        if not uidemo.emu_ok('shot', self.name, out):
            return self.fail(where, f'no screenshot {shot}')
        im = Image.open(out).convert('RGB')
        im.save(out.with_name(f'recorder-{shot}-whole.png'))
        for x0, y0, x1, y1 in TIMES[shot]:
            im.paste((0, 0, 0), (int(x0 * im.width), int(y0 * im.height), int(x1 * im.width),
                                 int(y1 * im.height)))
        im.save(out)
        if self.a.update_goldens:
            shutil.copyfile(out, golden)
            return True
        return uidemo.emu_ok('compare', out, golden) or \
            self.fail(where, f'{out.name} differs from its golden')

    def files(self, folder):
        """The names and sizes in folder."""
        out = self.cmd(f'fs ls {folder}', r'fs: (ls done|FAIL[^\n]*)\n') or ''
        return dict(re.findall(r'fs: ls (.+) (\d+)\n', out))

    def action(self, where, op, arg):
        if op == 'shot':
            return self.masked_shot(where, arg)
        if op == 'recorded':
            path, low, high = arg.rsplit(' ', 2)
            folder, name = path.rsplit('/', 1)
            got = self.files(folder)
            s = seconds(int(got[name])) if name in got else -1
            print(f'recorder_test: {path}: {s:.1f} s')
            return float(low) <= s <= float(high) or \
                self.fail(where, f'{path} lasts {s:.1f} s, want {low} to {high}; {got}')
        if op == 'no-data-in':
            got = self.files(arg)
            return not got or self.fail(where, f'{arg} holds {got}')
        if op == 'call':
            self.cmd('call dial 5550100', r'fw89: call dial -?\d+\n')
            files_test.emu.phone_sleep(self.name, 4)
            self.cmd('call hangup', r'fw89: call hangup -?\d+\n')
            files_test.emu.phone_sleep(self.name, 4)
            return True
        if op == 'open':
            for _ in range(8):
                path = self.phone.path or '+'
                if path == 'home':
                    if err := self.phone.command('app-open recorder'):
                        return self.fail(where, err)
                    if self.phone.path == 'recorder/recordings':
                        return True
                    break
                back = '+' in path or path.startswith('recorder/')
                if err := self.phone.key('soft_right' if back else 'end'):
                    return self.fail(where, err)
            return self.fail(where, f'front is {self.phone.path}, not the recorder')
        if op == 'power-cut':
            uidemo.emu_ok('stop', self.name)
            return True
        return super().action(where, op, arg)


def switched_off(run):
    """Switches off with END's menu 8 s into a recording: it is closed before the last sync."""
    if err := run.phone.command('test-cfg trace=1'):
        return run.fail('switch-off', err)
    run.action('switch-off', 'open', '')
    start = run.phone.size()
    run.phone.key('center')
    files_test.emu.phone_sleep(run.name, 8)
    for key in ('end', 'end', 'center'):
        if err := run.phone.key(key):
            return run.fail('switch-off', err)
    if not run.phone.wait(re.compile(rb'power: off'), start, 60):
        return run.fail('switch-off', 'no "power: off"')
    log = run.phone.log.read_bytes()[start:].split(b'powerd: sync')[0].decode(errors='replace')
    ended = re.search(r'audiod: recording ended at the switch-off, closed after \d+ ms', log)
    print(f'recorder_test: {ended[0] if ended else "the recording went on"}')
    return ended or run.fail('switch-off', 'the recording was not closed before the sync')


def check_card(img, work, tone, want, least):
    """The card has WANT recordings; each decodes on the host, lasts LEAST seconds and holds the tone."""
    failures = []
    files_test.card_files(img, work / 'after')
    found = sorted((work / 'after/Recordings').glob('*.wav'))
    if len(found) != len(want):
        failures.append(f'the card has {[f.name for f in found]}, want {", ".join(want)}')
    for f in found:
        r = subprocess.run(['ffmpeg', '-v', 'error', '-i', str(f), '-f', 's16le', '-'],
                           capture_output=True)
        pcm = np.frombuffer(r.stdout, '<i2').astype(float)
        if len(pcm) < RATE * least:
            failures.append(f'{f.name}: {len(pcm)} samples decoded: {r.stderr.decode()[-200:]}')
            continue
        x = pcm[RATE:RATE + 16384] * np.hanning(16384)
        hz = np.argmax(np.abs(np.fft.rfft(x))) * RATE / 16384
        print(f'recorder_test: {f.name}: {len(pcm) / RATE:.1f} s, {hz:.0f} Hz, rms {pcm.std():.0f}')
        if tone and (abs(hz - 1000) > 20 or pcm.std() < 500):
            failures.append(f'{f.name}: {hz:.0f} Hz, rms {pcm.std():.0f}: not the 1 kHz tone')
    return failures


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', choices=['el71', 's75', 'c81'], required=True)
    p.add_argument('--name')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--update-goldens', action='store_true')
    a = p.parse_args()
    name = a.name or f'{ROOT.name}-recorder-{a.board}'
    base = os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'recorder_test: set FW89_FULLFLASH_{a.board.upper()}')
    work = ROOT / f'build/{a.board}-debug/recorder-test'
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    flash, card, mic = work / 'flash.bin', work / 'card.img', work / 'mic.wav'
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--base', Path(base).resolve(), '--out', flash])
    files_test.make_card(card)
    run = Run(a, name, {})
    feed = None
    try:
        uidemo.emu_ok('stop', name)
        extra = []
        if a.board == 'el71':
            feed = subprocess.Popen([sys.executable, str(ROOT / 'tools/emu/micfeed.py'), str(mic),
                                     '--rate', str(RATE), '--freq', '1000', '--level', '-12'],
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            extra = ['--mic', mic]

        def start():
            return (uidemo.emu_ok('start', name, '--device', f'siemens-{a.board}', '--flash', flash,
                                  '--serial', '--sdcard', card, *extra)
                    and uidemo.emu_ok('wait', name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 240)
                    and uidemo.boot_screen_gone(name)) or run.fail('start', 'boot failed')

        if start():
            run.walk()
        uidemo.emu_ok('stop', name)
        if not run.failures:
            run.failures += check_card(run.rundir / 'sdcard.img', work, a.board == 'el71',
                                       ("the call's", "the pulled card's", "the power cut's"), 2.5)
        if not run.failures:
            run = Run(a, name, {})  # the keys count from the start
        if not run.failures and start():
            switched_off(run)
            uidemo.emu_ok('stop', name)
            run.failures += check_card(run.rundir / 'sdcard.img', work, a.board == 'el71',
                                       ("the switch-off's",), 7.5)
    finally:
        uidemo.emu_ok('stop', name)
        if feed:
            feed.kill()
    (run.rundir / 'sdcard.img').unlink(missing_ok=True)
    shutil.rmtree(work, ignore_errors=True)
    for f in run.failures:
        print(f'FAIL {a.board}: {f}')
    print(f'{"PASS" if not run.failures else "FAIL"} {a.board}: recorder')
    sys.exit(1 if run.failures else 0)


if __name__ == '__main__':
    main()
