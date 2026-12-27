#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The Voice recorder on an SGOLD phone (doc/ui/README.md): it stops a song that plays, nothing plays
while it records, it records with the light off and pauses, and its WAV file, 16 kHz, plays from the
start and from any place. The microphone hears one tone before the pause and another, above what 8 kHz
hold, after it.
A battery that runs empty ends and saves a recording before the phone switches off, and a recording cut
with the power decodes on the host and plays on the phone.

Not tested here: the next start after a crash in a recording. The emulator's PMIC forgets its registers in
every reset, the phone's keeps them (host test hal.test_sgold_light_*).

  test/emu/sgold_recorder.py --name N [--no-build]
"""
import argparse
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import wave

import numpy as np

from files_bench import S66_FFS, sieffsimg
from sgold_audio import with_files
from sgold_battery import BATTERY
from sgold_full import switched_off
from sgold_shell import EMU, FAULT, ROOT, Console, default_apps, monitor, require, run, wait
sys.path.insert(0, str(ROOT))
from tools.sgold.full import package  # noqa: E402
sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402
import micfeed  # noqa: E402

HEADER, FRAME = 44, 320  # a WAV file's, and one of the DSP's frames of 10 ms
RATE, SONG, FIRST, SECOND = 16000, 1320, 700, 5000


class Feed(threading.Thread):
    """micfeed.py with a tone that can change, SPEED times as fast as the phone hears it: at its own pace
    a loaded host leaves the emulated microphone without samples, which it takes as silence
    (doc/emu-gaps/2026-12-19-mic-clock-under-load.md)."""
    SPEED, hz, ended = 4, FIRST, False

    def __init__(self, path):
        super().__init__(daemon=True)
        self.path = path
        path.write_bytes(micfeed.header(RATE))
        self.start()

    def run(self):
        began, done = time.monotonic(), 0
        with open(self.path, 'ab', buffering=0) as f:
            while not self.ended:
                if done / RATE > .5 + self.SPEED * (time.monotonic() - began):
                    time.sleep(.02)
                    continue
                f.write(micfeed.tone(RATE, (self.hz,), -12, done, RATE // 10))
                done += RATE // 10


def heard(path):
    """The tones the loudspeaker played, in their order, each at least 1 s long."""
    raw = subprocess.check_output(['ffmpeg', '-v', 'error', '-i', path, '-ar', '16000', '-ac', '1', '-f',
                                   's16le', '-'])
    x = np.frombuffer(raw, '<i2').astype(float)
    runs = []
    for at in range(0, len(x) - 3999, 4000):
        part = x[at:at + 4000]
        hz = 0
        if np.abs(part).max() > .1 * np.abs(x).max():
            peak = np.argmax(np.abs(np.fft.rfft(part * np.hanning(4000)))) * 4
            hz = next((t for t in (SONG, FIRST, SECOND) if abs(peak - t) <= 8), 0)
        if runs and runs[-1][0] == hz:
            runs[-1][1] += 1
        else:
            runs.append([hz, 1])
    print('recorder: heard', [(hz, n / 4) for hz, n in runs if hz])
    tones = [hz for hz, n in runs if hz and n >= 4]
    return [hz for i, hz in enumerate(tones) if not i or hz != tones[i - 1]]


def read_file(tmp, flash, path):
    """A file of /data in the S66's fullflash."""
    blocks, out = tmp / 'blocks', tmp / 'file'
    blocks.write_text(''.join(f'{b:x}\n' for b in S66_FFS))
    subprocess.run([sieffsimg(), flash, '0', '131072', str(len(S66_FFS)), 'SGOLD', 'FFS', '1024', 'get',
                    path, out], check=True, stdout=subprocess.DEVNULL,
                   env={**os.environ, 'SIEFFSIMG_MAP': str(blocks), 'SIEFFSIMG_RO': '1'})
    return out.read_bytes()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--board', choices=['s66'], default='s66')
    p.add_argument('--name', required=True)
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    base = os.environ.get('FW89_FULLFLASH_S66')
    if not base:
        print('skipped: FW89_FULLFLASH_S66 not set')
        sys.exit(77)
    if not a.no_build:
        run(sys.executable, 'tools/fw89.py', 'build', '--board', 'sgold-132x176', '--debug')
    image = ROOT / 'build/sgold-132x176-debug/fw89-sgold-132x176.img'
    with tempfile.TemporaryDirectory(dir=ROOT / 'build') as directory:
        tmp = Path(directory)
        (tmp / 'files/Music').mkdir(parents=True)
        with wave.open(str(tmp / 'files/Music/song.wav'), 'wb') as out:
            out.setparams((1, 2, RATE, 0, 'NONE', ''))
            x = np.arange(RATE * 20) * (2 * math.pi * SONG / RATE)
            out.writeframes((12000 * np.sin(x)).astype('<i2').tobytes())
        flash = tmp / 'flash.bin'
        package('s66', bytes(with_files(tmp, Path(base).read_bytes(), tmp / 'files')), image.read_bytes(),
                flash)
        default_apps(flash)
        feed = Feed(tmp / 'mic.wav')
        con = Console(a.name)

        written = ROOT / 'build/run' / a.name / 'flash.bin'
        written.unlink(missing_ok=True)

        def start(*more):
            if written.exists():  # what the start before left; the emulator works on a copy
                shutil.copyfile(written, flash)
            run(*EMU, 'start', a.name, '--device', 'siemens-s66+mic', '--flash', flash, '--rw', '--serial',
                '--sim', 'none', '--gsm', 'off', '--mic', feed.path, *more)
            wait(con, r'input: END released', timeout=90)

        try:
            start('--wav')

            def send(line, expect, timeout=30):
                mark = len(con.text())
                emu.serial_send(a.name, line.encode() + b'\r')
                return wait(con, expect, mark, timeout)

            def key(name, expect):
                mark = len(con.text())
                monitor(a.name, f'sendkey {name} 120')
                return wait(con, expect, mark, 30)

            def recordings():
                mark = len(con.text())
                send('ls -l /data/Recordings', r'nsh>|\n[^\n]*\.\w+\r?\n|stat failed')
                emu.phone_sleep(a.name, 1)
                return re.findall(r' (\d+) \d{4}-\S+ \S+ (.+\.\w+)\r?\n', con.text()[mark:])

            send('fw89 app-open recorder', r'app-open: OK')
            send('fw89 audio play /data/Music/song.wav', r'audio: s66 start')
            emu.phone_sleep(a.name, 4)
            key('kp_enter', r'microphone on ok=1')
            send('fw89 audio status', r'status state=stopped')
            send('fw89 audio play /data/Music/song.wav', r'audio: play -16')
            wait(con, r'powerd: screen off', timeout=60)
            emu.phone_sleep(a.name, 3)
            key('down', r'powerd: screen on')
            on = key('kp_enter', r'microphone: PCM 16000 Hz, (\d+) frames, 0 late, 0 lost')
            feed.hz = SECOND
            emu.phone_sleep(a.name, 2)
            key('kp_enter', r'microphone on ok=1')
            emu.phone_sleep(a.name, 10)
            at = len(con.text())
            more = key('f1', r'microphone: PCM 16000 Hz, (\d+) frames, 0 late, 0 lost')
            emu.phone_sleep(a.name, 2)
            above = wait(con, r's66 microphone above 4 kHz (-?\d+) dB, steps (\d+):', at)
            require(int(above[1]) > -12 and 40 < int(above[2]) < 60, f'{above[0]}: a tone of {SECOND} Hz')
            files = recordings()
            require(len(files) == 1 and files[0][1].endswith('.wav'), f'recordings: {files}')
            size, frames = int(files[0][0]), int(on[1]) + int(more[1])
            print(f'recorder: {files[0][1]}: {size} bytes, {frames} frames from the DSP')
            require((size - HEADER) % FRAME == 0 and frames - 8 <= (size - HEADER) / FRAME <= frames, 'frames missing in the file')

            seconds, pause = (size - HEADER) / FRAME / 100, int(on[1]) / 100
            key('kp_enter', r'audio: s66 start')  # the list has it focused, Music plays it
            emu.phone_sleep(a.name, 3)
            got = send('fw89 audio status', r'state=playing pos=\d+ dur=(\d+) ')
            require(abs(int(got[1]) - seconds * 1000) <= 40, f'{got[1]} ms, not {seconds:.2f} s')
            for to in (pause + 4, 5, seconds - 4):
                send(f'fw89 audio seek {int(to * 1000)}', r'audio: seek 0')
                emu.phone_sleep(a.name, 3)
                at = int(send('fw89 audio status', r'state=playing pos=(\d+) ')[1]) / 1000
                require(to + 1 < at < to + 5, f'at {at} s, 3 s after a seek to {to:.1f}')
            send('fw89 audio stop', r'audio: stop 0')
            require(not re.search(FAULT, con.text()), 'a firmware fault')
            require('stack high' not in con.text(), 'over 3/4 of a stack used')
            run(*EMU, 'stop', a.name)
            tones = heard(con.log.parent / 'audio.wav')

            start()
            lost = []
            def runs_empty(closed):
                """The phone goes off by itself, with the recording CLOSED in the log before the sync. On a busy
                host the emulator can end before the console's last lines are out, once at most."""
                mark = len(con.text())
                monitor(a.name, f'qom-set {BATTERY} voltage 3100')
                wait(con, r'powerd: alert empty', mark, 60)
                switched_off(a.name, 60)
                text, sync, _ = con.text()[mark:].partition('powerd: sync')
                require(not re.search(FAULT, text), 'a firmware fault')
                if sync:
                    require(re.search(closed, text), f'no {closed!r} before the sync')
                    return
                lost.append(text)
                print('recorder: the console stood still before the switch-off, its last lines are lost', flush=True)
                require(len(lost) == 1, 'twice no sync in the log')

            before = recordings()
            send('fw89 app-open recorder', r'app-open: OK')
            key('kp_enter', r'microphone on ok=1')
            emu.phone_sleep(a.name, 5)
            runs_empty('microphone off ok=1')

            # No app has this one: audiod ends it.
            start()
            after = recordings()
            print('recorder: the switch-off left', [f for f in after if f not in before])
            require(len(after) == len(before) + 1 and int(after[-1][0]) > 5 * 100 * FRAME + HEADER, f'{before} -> {after}')

            # The power goes in a recording, as in a hang: what was safe by then opens and plays.
            send('fw89 app-open recorder', r'app-open: OK')
            key('kp_enter', r'microphone on ok=1')
            for sound in ('beep 3', 'play /data/Music/song.wav'):
                send(f'fw89 audio {sound}', rf'audio: {sound.split()[0]} -16')
            emu.phone_sleep(a.name, 12)
            run(*EMU, 'stop', a.name)
            start()
            cut = next(f for f in recordings() if f not in after)
            last = read_file(tmp, written, f'/Recordings/{cut[1]}')
            decoded = subprocess.run(['ffmpeg', '-v', 'error', '-i', '-', '-f', 's16le', '-'], input=last,
                                     capture_output=True, check=True).stdout
            kept = len(decoded) / FRAME / 100
            print(f'recorder: the power cut left {kept:.1f} s, length in the header {last[40:44].hex()}')
            require(7 < kept and int.from_bytes(last[24:28], 'little') == RATE, 'the cut recording')
            send('fw89 app-open recorder', r'app-open: OK')
            monitor(a.name, 'sendkey down 120')  # the newest recording is the first under "New recording"
            emu.phone_sleep(a.name, 2)
            key('kp_enter', r'audio: s66 start')
            emu.phone_sleep(a.name, 2)
            got = send('fw89 audio status', r'state=playing pos=\d+ dur=(\d+) ')
            require(abs(int(got[1]) / 1000 - kept) < .1, f'{got[1]} ms played of {kept:.1f} s')
            send('fw89 audio stop', r'audio: stop 0')

            send('fw89 mic 120 16000', r'microphone on ok=1')
            runs_empty(r'microphone off ok=1[^$]*recording ended at the switch-off, closed')
        finally:
            feed.ended = True
            subprocess.run([*EMU, 'stop', a.name], cwd=ROOT, check=False)
    require(tones == [SONG, FIRST, SECOND, FIRST, SECOND], f'heard {tones}')
    print('PASS s66: the Voice recorder')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f'FAIL {exc!r}')
