#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Video recording (D140) on the emulated EL71: `fw89 camera-record` records the Camera's
pipeline in both formats (MPEG-4 Part 2 + AAC-LC in fragmented MP4, Motion JPEG + IMA ADPCM in
AVI) at 176x144 and 320x240 from the test pattern (the emulator has no camera:
doc/emu-gaps/2026-12-19-camera-cif.md) with tools/emu/micfeed.py's 1 kHz tone as the microphone;
FW89's video player then plays the first recording of each format with its sound, and on the
host FFmpeg decodes every file completely and finds the tone in their sound. Prints the frame
rates and the recorder's CPU share in the emulator and estimated for the handset (the owner:
the real ARM is 3 to 4 times slower)."""
import argparse
import math
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

import files_test
import uidemo
import video_test as v
from flac_dsp_test import ROOT, run
from mic_test import start_mic

sys.path.insert(0, str(ROOT / 'tools/emu'))
import emu  # noqa: E402

SECONDS = 6
FORMATS = ('mp4', 'avi')
CODECS = {'mp4': ('mpeg4', 'aac'), 'avi': ('mjpeg', 'adpcm_ima_wav')}
RECORD = re.compile(r'record: (mp4|avi) (\d+)x(\d+), (\d+) pictures \((\d+) key, (\d+) skipped\) '
                    r'in (\d+) ms, busy (\d+) ms \((\d+) %\), sound (-?\d+): (\d+) frames, '
                    r'silence (\d+), cut (\d+), dropped (\d+), mic (\d+) samples in (\d+) ms; '
                    r'(\d+) bytes, (\d+) fragments: (-?\d+)')


def host_check(path):
    """FFmpeg decodes every frame of both tracks; the sound carries the 1 kHz tone."""
    out = subprocess.run(['ffprobe', '-v', 'error', '-show_entries',
                          'stream=codec_name,width,height,sample_rate,duration', '-of', 'csv=p=0',
                          str(path)], check=True, capture_output=True, text=True).stdout.split()
    subprocess.run(['ffmpeg', '-v', 'error', '-xerror', '-i', str(path), '-f', 'null', '-'],
                   check=True, capture_output=True)
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', str(path), '-map', '0:a', '-f', 's16le',
                          '-ac', '1', '-ar', '8000', '-'], check=True, capture_output=True).stdout
    pcm = [int.from_bytes(raw[i:i + 2], 'little', signed=True) for i in range(0, len(raw), 2)]
    # The strongest tone from 300 to 2000 Hz (Goertzel, 5 Hz steps): a gap in the emulator's
    # microphone feed under load lowers the level, not the pitch.
    body = pcm[len(pcm) // 4:len(pcm) * 3 // 4]
    def power(f):
        k = 2 * math.cos(2 * math.pi * f / 8000)
        s1 = s2 = 0.0
        for x in body:
            s1, s2 = x + k * s1 - s2, s1
        return s1 * s1 + s2 * s2 - k * s1 * s2
    hz = max(range(300, 2001, 5), key=power)
    print(f'host: {path.name}: {" ".join(out)}; sound {len(pcm) / 8000:.2f} s at {hz:.0f} Hz')
    video, audio = CODECS[path.suffix[1:]]
    if not any(o.startswith(video) for o in out) or not any(o.startswith(audio) for o in out):
        raise ValueError(f'{path.name}: streams {out}')
    if abs(hz - 1000) > 30:
        raise ValueError(f'{path.name}: the sound is not the 1 kHz tone ({hz:.0f} Hz)')


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', default='el71', choices=['el71'])
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--name', default='camera-record')
    p.add_argument('--preview', type=int, default=4,
                   help="the BGR preview every Nth picture, as the Camera (0: none)")
    a = p.parse_args()
    base = os.getenv(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base or not shutil.which('ffmpeg'):
        return 77
    os.environ['PMB887X_MEMORY_TIMING'] = '1'
    work = ROOT / f'build/{a.board}-debug' / Path(a.name).name
    shutil.rmtree(work, ignore_errors=True)
    (work / 'empty').mkdir(parents=True)
    flash, card = work / 'flash.bin', work / 'card.img'
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--debug', '--board', a.board,
         '--base', Path(base).resolve(), '--out', flash])
    v.make_card(card, work / 'empty')
    log = ROOT / 'build/run' / a.name / 'serial.log'
    feed = start_mic(a.name, a.board, flash, work / 'mic.wav', '--sdcard', card, '--wav')
    played = None
    try:
        if not feed or not uidemo.emu_ok('wait', a.name, '--serial', r'fw89_main: ui -?\d+',
                                         '--timeout', 240):
            raise ValueError('boot failed')
        if not uidemo.emu_ok('wait', a.name, '--serial', r'storaged: mounted /card', '--timeout',
                             60) or not uidemo.boot_screen_gone(a.name):
            raise ValueError('no card')
        for fmt in FORMATS:
            for size in (0, 1):
                if not uidemo.emu_ok('serial', a.name, '--send',
                                     f'fw89 camera-record {SECONDS} {size} test {a.preview} '
                                     f'{fmt}\r',
                                     '--expect', r'camera-record: (PASS|FAIL)', '--timeout', 120):
                    raise ValueError(f'camera-record {fmt} {size} did not finish')
        player = v.Video(argparse.Namespace(board=a.board), a.name)
        played = {}
        for fmt in FORMATS:
            st = player.open(f'/card/Videos/VID_0001.{fmt}')
            if st:
                deadline = emu.PhoneDeadline(a.name, 30)
                while not deadline.expired() and st and st['pos'] < 3000:
                    time.sleep(1)
                    st = player.state() or st
            played[fmt] = st
        text = log.read_text(errors='replace')
    finally:
        uidemo.emu_ok('stop', a.name)
        if feed:
            feed.kill()
    for line in text.splitlines():
        if line.startswith(('record:', 'camera-record:')):
            print(line.strip())
    if 'camera-record: FAIL' in text or text.count('camera-record: PASS') != 2 * len(FORMATS):
        raise ValueError('a recording failed')
    for fmt, st in played.items():
        print(f'player {fmt}: {st}')
        if not st or st['err'] or not st['shown'] or not st['sound'] or st['pos'] < 3000:
            raise ValueError(f'FW89 video player did not play the {fmt} recording with sound')
    for m in RECORD.finditer(text):
        fmt = m.group(1)
        w, h, pics, _, skipped, ms, _, busy, sound, frames, silence, cut, dropped, got, span = \
            map(int, m.groups()[1:16])
        fps = pics * 1000 / int(ms)
        # The handset: busy time 3-4 times longer; frames/s follows until the 15 frames/s cap.
        hand = [min(15.0, fps * 100 / max(1, busy * k)) if busy * k > 100 else fps for k in (4, 3)]
        print(f'{fmt} {w}x{h}: {fps:.1f} frames/s, recorder busy {busy} % of the emulator; handset '
              f'(3-4x) about {hand[0]:.1f}-{hand[1]:.1f} frames/s; sound {sound}, '
              f'{frames} sound frames, silence {silence}, dropped {dropped}, mic {got} samples in '
              f'{span} ms; {skipped} pictures too brief for a frame slot')
        if sound or dropped or not frames:
            raise ValueError(f'{w}x{h}: sound {sound}, dropped {dropped}')
        # Late reads are no gaps (audiod's capture clock): silence only for the time the
        # microphone gave no samples (the emulated DSP falls behind under host load,
        # doc/emu-gaps/2026-12-19-mic-clock-under-load.md), and two blocks more at most.
        missing = max(0, span * 8 - got)
        if silence > missing + 320:
            raise ValueError(f'{w}x{h}: {silence} samples of silence, {missing} missing')
    out = work / 'card'
    files_test.card_files(log.parent / 'sdcard.img', out)
    for fmt in FORMATS:
        for name in (f'VID_0001.{fmt}', f'VID_0002.{fmt}'):
            host_check(out / 'Videos' / name)
    print('PASS')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as e:
        sys.exit(f'FAIL {e}')
