#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Java MIDI on the S66 (or S65): test/java/midi.jar through the DSP synth (doc/java.md "Sound").

Every S65/S66 image carries the Siemens MIDI bank with the S66 resources (D118), and audiod
plays javad's MIDI on the 0602 DSP's synth (doc/audiod.md "MIDI"). On a copy of the fullflash whose FFS holds only the jar (/data/Java/jam/Games), the UI
starts the MIDlet (launcher → Java → the jar), which goes through streams, a locator, a tone
sequence, loops, stop, a player taken over by another, Melody, AudioClip and Nokia Sound
(test/java/midlets/midi). javad must not refuse MIDI, the speaker amplifier must switch on, the
capture must sound for JAVA_SOUND_S and the MIDlet must end by itself (exit 0) within RUN_S.
The SGOLD image is a release build, whose javad keeps a MIDlet's output off the console, so the
events themselves can't be read here (midi_test.py checks them on SGOLD2 debug images): each
event the MIDlet misses costs it a timeout of 2-4 s more than the event's natural time, which
RUN_S (the steps' ~18 s and a margin) catches.

  test/emu/sgold_java_midi.py --board s66|s65 --name N [--base FULLFLASH] [--no-build]
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time

import numpy as np

from sgold_shell import default_apps, Console, EMU, ROOT, monitor, require, run, wait
from sgold_audio import amplifier, with_files
from midi_test import JAVA_SOUND_S
import r65_stock
sys.path.insert(0, str(ROOT))
from tools.sgold import audio as resources  # noqa: E402
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/emu'))
import audio  # noqa: E402
import emu  # noqa: E402

SOUND_DB = -75.0  # midi_test.py's
RUN_S = (15.0, 21.5)


def sounding_seconds(wav):
    """Seconds of the capture whose 50 ms windows are louder than SOUND_DB."""
    rate, x = audio.read_wav(wav)
    x = x.mean(axis=1)
    win = rate // 20
    count = 0
    for k in range(0, len(x) - win, win):
        rms = np.sqrt(np.mean(x[k:k + win] ** 2))
        count += rms > 0 and 20 * np.log10(rms) > SOUND_DB
    return count / 20


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--board', choices=['s66', 's65'], required=True)
    p.add_argument('--name', required=True)
    p.add_argument('--base', type=Path, help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '-j', '16')
    base = (a.base or Path(os.environ[f'FW89_FULLFLASH_{a.board.upper()}'])).read_bytes()
    image = (ROOT / 'build/sgold-132x176/fw89-sgold-132x176.img').read_bytes()
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        tmp = Path(directory)
        games = tmp / 'files' / 'Java' / 'jam' / 'Games'
        games.mkdir(parents=True)
        for f in ('midi.jar', 'midi.jad'):
            shutil.copyfile(ROOT / 'test/java' / f, games / f)
        flash = tmp / 'guest.bin'
        package(a.board, with_files(tmp, base, tmp / 'files'), image, flash)
        default_apps(flash)
        run(*EMU, 'start', a.name, '--device', f'siemens-{a.board}', '--flash', flash, '--rw',
            '--serial', '--sim', 'none', '--trace-io', 'PMIC', '--wav', '--trace-time')
        con = Console(a.name)
        path = con.log.parent
        try:
            wait(con, 'fw89_main: ui 0', timeout=120)
            wait(con, 'input: END released')
            emu.phone_sleep(a.name, 3)
            require('fw89_main: audiod 0' in con.text(), 'audio service unavailable')
            # Launcher → Apps (7) → the one MIDlet, after Agave Browser to Disk usage.
            for key in ['kp_enter', '7', *['down'] * 9, 'kp_enter']:
                mark = len(con.text())
                monitor(a.name, f'sendkey {key} 100')
                wait(con, r'sgold: \w+ release', mark)
                emu.phone_sleep(a.name, 1.5)
            wait(con, r'midi\.jar MIDlet +exited', timeout=180)
        finally:
            run(*EMU, 'stop', a.name)
        log = con.text()
        end = re.search(r'midi\.jar MIDlet +exited (-?\d+) in (\d+) ms', log)
        run_s = int(end.group(2)) / 1000
        require(end.group(1) == '0' and RUN_S[0] <= run_s <= RUN_S[1],
                f'MIDlet exit {end.group(1)} after {run_s} s (want 0 in {RUN_S} s)')
        require('javad: MIDI refused' not in log, 'javad refused MIDI')
        require(re.search(r'javad: MIDI played, \d+ bytes', log), 'no "javad: MIDI played"')
        switches = amplifier(path / 'trace.log')
        steps = [f'{g:02X}' for g in r65_stock.R65_SPEAKER[a.board][1]]
        require(switches and switches[0][1] in steps, f'speaker amplifier not on: {switches}')
        seconds = sounding_seconds(path / 'audio.wav')
        require(seconds >= JAVA_SOUND_S, f'{seconds:.1f} s of sound (want {JAVA_SOUND_S} s)')
        require(resources.embedded(image), 'the image has no S66 resources')
        require('audio: s66 midi start 0' in log, 'MIDI not on the DSP synth')
        require(not re.search(r'audio: s66 midi (start|stop) -', log), 'DSP synth errors')
    print(f'PASS {a.board}: Java MIDI through the DSP synth, the MIDlet '
          f'done in {run_s} s, {seconds:.1f} s of sound')


if __name__ == '__main__':
    main()
