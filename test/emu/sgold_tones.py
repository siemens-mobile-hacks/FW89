#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The DSP's tone generator and the stock's SRT tones on an emulated SGOLD phone (doc/hw/srt.md, "The player
on SGOLD").

  test/emu/sgold_tones.py --board s66 [--phone cx75] --name N [--no-build]

Installs the debug image on a copy of the phone's fullflash ($FW89_FULLFLASH_<PHONE>) and plays a tone of
the stock's with the generator at two volumes. The DSP commands and PMIC writes must be the phone's
own routing script's for a tone on the loudspeaker (tools/re/sgold_call_trace.py), the notes' blocks those of the
tone's words with the script's level words, and the note must be in the sound output. Then the ringer's targets
must be refused, and the same tone play as a file, "stock:3"."""
import argparse
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import numpy as np

from sgold_shell import Console, EMU, FAULT, ROOT, require, run, wait
sys.path[:0] = [str(ROOT), str(ROOT / 'tools'), str(ROOT / 'tools/re'), str(ROOT / 'tools/emu')]
import audio_scripts  # noqa: E402
import emu  # noqa: E402
import sgold_call_trace  # noqa: E402
import stock_accessory  # noqa: E402
from sgold import audio, routes  # noqa: E402
from tools.sgold.full import package  # noqa: E402

TONE = 1  # 1900 Hz for 600 ms, a pause of 150 ms, until stopped
HZ = 1900


def signed(word):
    return word - 0x10000 if word & 0x8000 else word


def blocks(events):
    """[(level words, Hz, percent)] of the generator's blocks with a voice; None for silence."""
    out = []
    for _, e in events:
        if e[0] != 'dsp' or e[1] != 43 or e[3][0] != 0xFFF7:
            continue
        words = [signed(w) for w in e[3][1:]]
        require(words[0] == 7 and not any(words[4:6] + words[7:9]), f'block {words}')
        if not words[3] and not words[6]:
            out.append(None)
            continue
        w = math.acos(words[3] / 32767)
        out.append((words[1:3], round(w * 8000 / 2 / math.pi), round(100 * words[6] / 32767 / math.sin(w))))
    return out


def heard(path):
    """How many quarters of a second of the sound output are the note's."""
    rate = 8000
    pcm = np.frombuffer(subprocess.check_output(['ffmpeg', '-v', 'error', '-i', path, '-ar', str(rate), '-ac', '1',
                                                 '-f', 's16le', '-']), dtype='<i2')
    count, n = 0, rate // 4
    for at in range(0, len(pcm) - n, n):
        power = np.abs(np.fft.rfft(pcm[at:at + n] * np.hanning(n)))[2:]
        count += power.max() > 1000 and abs((int(power.argmax()) + 2) * 4 - HZ) <= 8
    return count


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--board', choices=['s66'], default='s66')
    parser.add_argument('--phone', choices=sorted(routes.TYPES), default='s66')
    parser.add_argument('--name', required=True)
    parser.add_argument('--no-build', action='store_true')
    a = parser.parse_args()
    base = os.environ.get('FW89_FULLFLASH_' + a.phone.upper())
    if not base:
        print(f'skipped: FW89_FULLFLASH_{a.phone.upper()} not set')
        sys.exit(77)
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    image = (ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img').read_bytes()
    stock = Path(base).read_bytes()
    audio.tones(stock)
    script = audio_scripts.phone_script(audio_scripts.find_sgold_scripts(stock), routes.TYPES[a.phone])
    con = Console(a.name)

    def ask(line, pattern):
        at = len(con.text())
        emu.serial_send(a.name, b'fw89 ' + line.encode() + b'\r')
        return wait(con, pattern, at, 40)

    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        flash = Path(directory) / 'flash.bin'
        package(a.phone, stock, image, flash)
        run(*EMU, 'start', a.name, '--device', stock_accessory.device_of(a.phone, directory), '--flash', flash,
            '--rw', '--serial', '--sim', 'none', '--gsm', 'off', '--trace-io', 'DSP,PMIC', '--trace-time', '--wav')
        try:
            wait(con, r'fw89_main: ui 0', timeout=120)
            emu.phone_sleep(a.name, 4)
            for volume in (8, 20):
                ask(f'audio vol {volume}', r'audio: vol 0')
                ask(f'audio srt {TONE} 1', r'audio: srt 0')
                emu.phone_sleep(a.name, 2.2)
                ask('audio srt stop', r'audio: tone off: 0')
            ask(f'audio srt {TONE} 3', r'audiod: tone -\d+')
            ask(f'audio play stock:{TONE}', r'audio: play 0')
            emu.phone_sleep(a.name, 2)
            ask('audio stop', r'audio: stop 0')
            require(not re.search(FAULT, con.text()), 'fault')
        finally:
            run(*EMU, 'stop', a.name)
            print('\n'.join(re.findall(r'^(?:audio|audiod): [^\r\n]*', con.text(), re.M)))
    events = audio_scripts.read_trace(str(con.log.parent / 'trace.log'), 0, 1e9, sgold=True)
    found, _ = sgold_call_trace.requests(script, events, headset=True)
    said = [sgold_call_trace.name(entry, request) for _, entry, request, _ in found]
    print('tones: ' + ', '.join(said))
    for t, entry, request, wrong in found:
        require(not wrong, f'{sgold_call_trace.name(entry, request)} at {t}: {wrong}')
    tones = [s for s in said if s.startswith('tone')]
    require(len(tones) == 2 and tones[1] == 'tone loudspeaker 4' and tones[0] != tones[1] and
            all(said[i + 1] == 'over' for i, s in enumerate(said) if s in tones), f'requests {said}')
    want = next(e[3][:2] for e in routes.run(script, [('on', routes.at_step(routes.TONES[1], 4))])[0]
                if e[:3] == ('note', 'store', 'Store21'))
    notes = blocks(events)
    print('tones: ' + ', '.join(f'{n[1]} Hz {n[2]} %' if n else '-' for n in notes))
    levels = [25 * int(t.split()[-1]) for t in tones]
    require({n[2] for n in notes if n} == set(levels), f'not at {levels} %')
    require(all(n is None or n[0] == list(want) and abs(n[1] - HZ) <= 2 for n in notes), f'not {HZ} Hz with {want}')
    require(sum(n is not None for n in notes) >= 5 and None in notes, 'too few notes')
    quarters = heard(con.log.parent / 'audio.wav')
    print(f'tones: {quarters / 4} s of {HZ} Hz in the sound output')
    require(quarters >= 8, 'the note is not heard')
    print(f'PASS {a.phone.upper()}: tones')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, StopIteration) as exc:
        sys.exit(f'FAIL {exc!r}')
