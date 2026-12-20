#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Video sound across formats and a DSP restart, on the emulated EL71 (the owner, 2026-12-20:
"Videos now play without sound").

`fw89 camera-record` records the owner's pair from the test pattern at 320x240, with
tools/emu/micfeed.py's 1 kHz tone as the microphone: Motion JPEG + IMA ADPCM in AVI and MPEG-4 +
AAC-LC in MP4. FW89's video player then plays them as the owner did, and the emulator's WAV
capture must hold the tone in each play:
  avi:     the AVI from its start, stopped mid-way (paused, then the next file opened);
  mp4:     the MP4 right after it;
  restart: GSM off, as on the owner's handset, so the hang lands where the handset's did: "fw89
           dsp-hang" stops the DSP, then the MP4 opens. Its route request times out, the DSP is
           restarted ("dsp: restarted after hang") and the MP4 must still play with its sound:
           before the fix, audiod paused its track on the output error ("audio: error -110
           source=5 where=3") and the picture went on silent.
           With --gsm-on the MP4 is longer. Check the tone at both ends of the play, since
           requests can stop during layer 1's shutdown or setup after audio has started.
The instance is stopped; on a failure its log stays in build/run/<name>/serial.log.

  test/emu/video_sound_test.py [--board el71] [--name N] [--no-build] [--gsm-on]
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

import uidemo
import video_test as v
from flac_dsp_test import ROOT, run
from mic_test import start_mic

sys.path.insert(0, str(ROOT / 'tools/emu'))
import audio  # noqa: E402
import emu  # noqa: E402

RECORD_S = 5
GSM_RECORD_S = 9
GSM_PLAY_MS = 7000
PLAY_MS = 3000
FREQ = 1000.0
WINDOW_S = 0.1
MIN_TONE_S = 2.0
L1_RESTART = r"layer 1 restarted after the DSP's: off 0 on 0"


def record(name, fmt, seconds):
    if not uidemo.emu_ok('serial', name, '--send', f'fw89 camera-record {seconds} 1 test 4 {fmt}\\r',
                         '--expect', r'camera-record: (PASS|FAIL)', '--timeout', 120):
        raise ValueError(f'camera-record {fmt} did not finish')


def play(player, path, ms=PLAY_MS):
    """Opens path and lets it play ms; the WAV capture's seconds before and after."""
    w0 = player.wav_seconds()
    st = player.open(path)
    deadline = emu.PhoneDeadline(player.name, 30)
    while st and st['state'] == 'playing' and st['pos'] < ms and not deadline.expired():
        time.sleep(0.5)
        st = player.state() or st
    w1 = player.wav_seconds()
    print(f'{Path(path).name}: {st}', flush=True)
    if not st or st['err'] or not st['sound'] or st['pos'] < ms:
        raise ValueError(f'{path} did not play {ms} ms with sound: {st}')
    return w0, w1


def tone_seconds(rate, x, w0, w1):
    """Seconds of the 1 kHz tone, as the dominant sound, between w0 and w1 of the capture."""
    seg = x[int(w0 * rate):int(w1 * rate)].mean(axis=1)
    n = int(rate * WINDOW_S)
    found = 0
    for i in range(0, len(seg) - n + 1, n):
        w = seg[i:i + n]
        if np.sqrt(np.mean(w * w)) < 10 ** (audio.ACTIVE_DB / 20):
            continue
        spectrum = np.abs(np.fft.rfft(w * np.hanning(n)))
        if abs(np.argmax(spectrum) * rate / n - FREQ) <= 30:
            found += 1
    return found * WINDOW_S


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', default='el71', choices=['el71'])
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--gsm-on', action='store_true', help='keep layer 1 active across the hang')
    p.add_argument('--name', default='video-sound')
    a = p.parse_args()
    base = os.getenv(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        return 77
    work = ROOT / f'build/{a.board}-debug' / Path(a.name).name
    shutil.rmtree(work, ignore_errors=True)
    (work / 'empty').mkdir(parents=True)
    flash, card = work / 'flash.bin', work / 'card.img'
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--debug', '--board', a.board,
         '--base', Path(base).resolve(), '--out', flash])
    v.make_card(card, work / 'empty')
    rundir = ROOT / 'build/run' / a.name
    feed = start_mic(a.name, a.board, flash, work / 'mic.wav', '--sdcard', card, '--wav')
    plays = {}
    try:
        if not feed or not uidemo.emu_ok('wait', a.name, '--serial', r'fw89_main: ui -?\d+',
                                         '--timeout', 240):
            raise ValueError('boot failed')
        if not uidemo.emu_ok('wait', a.name, '--serial', r'storaged: mounted /card', '--timeout',
                             60) or not uidemo.boot_screen_gone(a.name):
            raise ValueError('no card')
        record(a.name, 'avi', RECORD_S)
        record(a.name, 'mp4', GSM_RECORD_S if a.gsm_on else RECORD_S)
        player = v.Video(argparse.Namespace(board=a.board), a.name)
        plays['avi'] = play(player, '/card/Videos/VID_0001.avi')
        player.send('video pause')
        plays['mp4'] = play(player, '/card/Videos/VID_0001.mp4')
        player.send('video pause')
        if not a.gsm_on:
            player.send('radio off')
            if not uidemo.emu_ok('wait', a.name, '--serial', r'radio: off', '--timeout', 60):
                raise ValueError('radio off did not finish')
        offset = (rundir / 'serial.log').stat().st_size
        player.send('dsp-hang')
        ms = GSM_PLAY_MS if a.gsm_on else PLAY_MS
        w0, w1 = play(player, '/card/Videos/VID_0001.mp4', ms)
        if a.gsm_on:
            if w1 - w0 < 6:
                raise ValueError('short capture across layer 1 restart')
            plays['restart'] = w0, w0 + 3
            plays['late'] = w1 - 3, w1
        else:
            plays['restart'] = w0, w1
    finally:
        uidemo.emu_ok('stop', a.name)
        if feed:
            feed.kill()
    log = (rundir / 'serial.log').read_bytes()
    text = log.decode(errors='replace')
    for line in text.splitlines():
        if re.match(r'(dsp: (hung|restarted)|audio: (error|routing)|audiod: output)', line):
            print(line.strip())
    restart = log[offset:].decode(errors='replace')
    if 'dsp: restarted after hang' not in restart:
        raise ValueError('the DSP was not restarted after the hang')
    if a.gsm_on and not re.search(L1_RESTART, restart):
        raise ValueError('layer 1 did not restart after the hang')
    if re.search(r'audio: error -?\d+ source=5', text):
        raise ValueError('audiod reported an output error')
    rate, x = audio.read_wav(rundir / 'audio.wav')
    failed = []
    for what, (w0, w1) in plays.items():
        s = tone_seconds(rate, x, w0, w1)
        print(f'{what}: {s:.1f} s of the {FREQ:.0f} Hz tone in {w1 - w0:.1f} s of capture', flush=True)
        if s < MIN_TONE_S:
            failed.append(what)
    if failed:
        raise ValueError(f'no sound in {", ".join(failed)}')
    shutil.rmtree(rundir, ignore_errors=True)
    shutil.rmtree(work, ignore_errors=True)
    print('PASS')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as e:
        sys.exit(f'FAIL {e}')
