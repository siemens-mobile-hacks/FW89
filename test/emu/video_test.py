#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The video player (apps/video, D77) in the emulator: the image, a 128 MiB FAT32 card with
clips made here by the system's ffmpeg in Videos/, the sound recorded as WAV (EL71: on a stereo
headset; S75: the loudspeaker, D11). The player is driven by its console command ("fw89 video
open PATH", as Files opens it; "state" prints its position, frames and A/V offset).

  - sync: sync.mp4 (H.264, AAC; a white frame and a 1 kHz beep at every whole second) plays:
    the position advances with the clock, frames are shown, and every "av" (the last frame shown
    against the sound's clock) is within SYNC_MS. In the capture, the beeps follow each other
    1000 ms apart (BEEP_TOL_MS): the sound plays whole and at its rate.
  - pause: the position holds for 2 s, and the capture has no beep in that time.
  - seek: to 6000 ms and playing: the position is at the key frame there and runs on; the
    clip then ends ("ended").
  - drops: heavy.mp4 (H.264 480 x 360 at 30 frames/s, detail everywhere: too much for the
    emulated phone) drops frames (dropped > 0) while its 440 Hz tone plays without a gap in the
    capture.
  - --only modes checks switching resolution while paused, rotation, direct display and
    the global display setting on EL71 and S75.
  - --only aac: stereo AAC at 44.1 kHz plays to its end with the tones in the capture, its
    frames synthesized by aac-dsp's DSP jobs.
  - --only fir: stereo AAC at 22.05 kHz uses the DSP for interpolation (audio.dsp_decoders = 2).
    Both tests check both tones in the output.
  - --only opus: stereo Opus at 48 kHz with MPEG-4 video. Checks the PCM
    output, the duration and the number of pictures reaching the screen.
    Pass --yuv on EL71 for the 30 fps stress clip. RGB uses 15 fps.
  - --only cardloss: a 60 s clip from /card plays 20 s without a card error line; then the card
    stops answering ("fw89 card fault 4"): platform/sd and storaged log the loss and storaged
    mounts /card again. Every other run fails on any card error line (sd:, storaged: removed).
  - large: large.mp4 (H.264 Baseline with one reference, 640 x 480) plays on the S75
    with 7.6 MB free (D77). Frames are shown and the position advances.
  - wide: the same for wide.mp4 (1024 x 576) with the 12.4-12.6 MB
    the emulated phones have free.
  - huge: huge.mp4 (H.264 High, 1920 x 1080, four references and B-frames: some 40 MB by the
    estimate, within the 2048 x 2048 limit) is refused with -EFBIG, "Video too large".
  - codecs: each of these opens, shows pictures, its position advances, and its 440 Hz tone is
    in the capture (or, for mp2.mkv, it plays without sound, "sound 0"): opus.mkv (H.264,
    Opus), vorbis.mkv (H.264, Vorbis), aac51.mkv (two H.264 streams, a 5.1 AAC track first and
    a stereo one that plays), flv.flv (H.264 High, AAC), hevc.mp4 (HEVC, AAC), mp2.mkv (H.264,
    MP2, which has no decoder here).
  - fullscreen: in full screen ("video rotate", as #) the time over the picture is hidden while
    playing, shown after a seek, and hidden again 2 s later.
  - orient: orient.mp4 (320 x 240, its top half white, its bottom half black) in full screen,
    paused: the screenshot's left half is white and its right half black, the picture turned
    counter-clockwise as the stock player does (doc/hw/stock-video-rotation.md).
  - overlay: sync.mp4 playing, * turns the technical overlay on ("fw89 video overlay" prints
    its lines): the file's name, the frames shown in the last second within the file's 15 a second and its
    counts within what "state" says, 240x180 drawn at the view's size, the H.264 profile
    abbreviated to fit, "AAC LC 16k mono". Paused, a screenshot with it and one without differ
    only in a box at the picture's top left holding white text; * again turns it off. The same
    in full screen, where that corner is the screen's bottom left.
  - stack: after the FLV (whose probe opens FFmpeg's AAC decoder, which builds its tables with
    12 KB of stack and overflowed the ui thread on the phone), "fw89 stack all": the ui
    thread's high-water mark is under UI_STACK_MAX; the open runs on the engine's thread.
  - deep: crafted metadata (video_craft.py): deep.flv (AMF nested 40 levels) and keys.flv (a
    60,000-entry keyframe index) play with the engine's stack under VIDEO_STACK_MAX; deep.mp4
    (boxes nested 40 levels) is refused as damaged (-EINVAL); then the stack check above.
  Before each open, "heap" prints the free heap ("fw89 heap").
  Check the boot setting first (YUV on for EL71, off for S75). Exercise RGB565 by default
  and DIF conversion of VUY words with --yuv. Check the actual display path in the trace.

  test/emu/video_test.py --board el71|s75 [--base FLASH] [--name N] [--no-build] [--yuv]
                         [--only drops|aac|fir|opus|large|codecs|overlay|summary|cardloss|modes]
                         [--files DIR [--seconds N]]
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / 'test/fixtures/card'))
sys.path.insert(0, str(ROOT / 'tools/emu'))
import audio  # noqa: E402
import files_test  # noqa: E402
import gen  # noqa: E402
import uidemo  # noqa: E402
import video_craft  # noqa: E402
from key_log import QEMU_KEYS  # noqa: E402
import emu  # noqa: E402

CARD_MIB = 128
STATE = re.compile(r'video: (.+?) (\w+) pos (\d+) dur (\d+) shown (\d+) dropped (\d+) av (-?\d+) '
                   r'view (\d+)x(\d+) turns (\d) err (-?\d+)'
                   r'(?: decoded (\d+) sound (\d) osd (\d))?')
OVERLAY = re.compile(r'video overlay: (on|off)(?: \| (.*?) \| (.*?) \| (.*?) \| (.*?) \| ([^\r\n]*))?\r?\n')
OV_FPS = re.compile(r'(\d+|-)/(\d+)fps drop (\d+)(k?)/(\d+)(k?)')
SYNC_MS = 100
BEEP_TOL_MS = 30
SEEK_MS = 6000
TONE_MIN_MS = 7000  # of the 8 s tone
EFBIG = 27
UI_STACK_MAX = 12 * 1024  # of 16360; LVGL's drawing alone takes about 5 KB
VIDEO_STACK_MAX = 56 * 1024  # of the engine's 65512
EINVAL = 22
S75_FADE_MS = 2500  # the S75 stock graph fades in (doc/hw/dsp-audio-s75.md fact 14)


def ff(*args):
    subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-y', *map(str, args)], check=True)


def make_clips(d):
    """sync.mp4: 10 s at 15 frames/s, a white frame and a 100 ms 1 kHz beep at each second;
    heavy.mp4: 8 s at 30 frames/s of a zooming Mandelbrot, 480 x 360 at 1.5 Mbit/s, with a
    steady 440 Hz tone; large.mp4 and wide.mp4: 8 s at 10 frames/s, 640 x 480 and 1024 x 576
    Baseline with one reference, with sound; huge.mp4: 1 s of 1920 x 1080 High with four
    references and B-frames."""
    ff('-f', 'lavfi', '-i', "color=c=0x202020:s=240x180:r=15:d=10,"
       "geq=lum='if(lt(mod(N,15),1),235,lum(X,Y))':cb=128:cr=128",
       '-f', 'lavfi', '-i', "aevalsrc='if(lt(mod(t,1),0.1),0.5*sin(2*PI*1000*t),0)':s=16000:d=10",
       '-c:v', 'libx264', '-profile:v', 'baseline', '-g', '15', '-sc_threshold', '0',
       '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-b:a', '48k', '-ac', '1', '-shortest',
       d / 'sync.mp4')
    ff('-f', 'lavfi', '-i', 'mandelbrot=s=480x360:r=30', '-t', '8',
       '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=16000:duration=8',
       '-c:v', 'libx264', '-profile:v', 'main', '-b:v', '1500k', '-g', '30', '-pix_fmt', 'yuv420p',
       '-c:a', 'aac', '-b:a', '48k', '-ac', '1', '-shortest', d / 'heavy.mp4')
    ff('-f', 'lavfi', '-i', 'testsrc2=s=640x480:r=10:d=8',
       '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=16000:duration=8',
       '-c:v', 'libx264', '-profile:v', 'baseline', '-refs', '1', '-b:v', '600k', '-g', '10',
       '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-b:a', '48k', '-ac', '1', '-shortest',
       d / 'large.mp4')
    ff('-f', 'lavfi', '-i', 'testsrc2=s=1024x576:r=10:d=8',
       '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=16000:duration=8',
       '-c:v', 'libx264', '-profile:v', 'baseline', '-refs', '1', '-b:v', '1000k', '-g', '10',
       '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-b:a', '48k', '-ac', '1', '-shortest',
       d / 'wide.mp4')
    ff('-f', 'lavfi', '-i', 'testsrc2=s=1920x1080:r=5:d=1', '-c:v', 'libx264', '-preset',
       'veryfast', '-profile:v', 'high', '-refs', '4', '-bf', '3', '-pix_fmt', 'yuv420p',
       d / 'huge.mp4')
    for name, v, a in CODEC_CLIPS:
        ff('-f', 'lavfi', '-i', 'testsrc2=s=176x144:r=10:d=8', '-f', 'lavfi', '-i',
           'sine=frequency=440:sample_rate=48000:duration=8', *v, '-g', '10', '-pix_fmt',
           'yuv420p', *a, '-shortest', d / name)
    flv = (d / 'flv.flv').read_bytes()
    (d / 'deep.flv').write_bytes(video_craft.deep_flv(flv))
    (d / 'keys.flv').write_bytes(video_craft.keys_flv(flv))
    (d / 'deep.mp4').write_bytes(video_craft.deep_mp4((d / 'hevc.mp4').read_bytes()))
    ff('-f', 'lavfi', '-i', 'color=c=black:s=320x240:r=10:d=2,'
       'drawbox=x=0:y=0:w=320:h=120:color=white:t=fill', '-c:v', 'libx264', '-pix_fmt',
       'yuv420p', d / 'orient.mp4')
    # Moscow-style: a second video stream, a 5.1 track before a stereo one
    ff('-f', 'lavfi', '-i', 'testsrc2=s=176x144:r=10:d=8', '-f', 'lavfi', '-i',
       'sine=frequency=440:sample_rate=48000:duration=8', '-f', 'lavfi', '-i',
       'testsrc2=s=320x240:r=10:d=8', '-map', '0:v', '-map', '1:a', '-map', '1:a', '-map', '2:v',
       '-c:v', 'libx264', '-g', '10', '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-ac:a:0', '6',
       '-ac:a:1', '2', '-disposition:a:0', 'default', '-disposition:a:1', '0', '-shortest',
       d / 'aac51.mkv')


# name, video options, sound options: 8 s at 10 frames/s with a 440 Hz tone (codecs)
CODEC_CLIPS = (
    ('vorbis.mkv', ['-c:v', 'libx264'], ['-c:a', 'libvorbis']),
    ('opus.mkv', ['-c:v', 'libx264'], ['-c:a', 'libopus', '-b:a', '48k']),
    ('flv.flv', ['-c:v', 'libx264', '-profile:v', 'high'], ['-c:a', 'aac', '-ar', '44100']),
    ('hevc.mp4', ['-c:v', 'libx265', '-tag:v', 'hvc1', '-x265-params', 'log-level=error'],
     ['-c:a', 'aac']),
    ('mp2.mkv', ['-c:v', 'libx264'], ['-c:a', 'mp2', '-ar', '48000']),
)


def opus_fps(args):
    return 30 if args.yuv and args.board == 'el71' else 15


def make_card(out, clips):
    used = sum(f.stat().st_size for f in clips.iterdir())
    mib = CARD_MIB
    while mib < (used >> 20) * 9 // 8 + 64:
        mib *= 2  # the emulator's cards are a power of two
    size = mib << 20
    with open(out, 'wb') as f:
        f.truncate(size)
        f.write(gen.mbr(size // gen.SECTOR))
    subprocess.run(['mkfs.vfat', '-F', '32', '-S', str(gen.SECTOR), '-s', '2', '-i', gen.VOLUME_ID,
                    '-n', gen.LABEL, '--offset', str(gen.PART_START), str(out),
                    str((size - gen.PART_START * gen.SECTOR) // 1024)],
                   check=True, stdout=subprocess.DEVNULL)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        top = Path(tmp) / 'Videos'
        top.mkdir()
        for p in sorted(clips.iterdir()):
            shutil.copyfile(p, top / p.name)
        files_test.mtools(['mcopy', '-s', '-m', '-i', gen.part_spec(out), str(top), '::'])


def tone_windows(x, rate, freq, win):
    """The level of freq in each window of win seconds (Goertzel), and its threshold."""
    n = int(rate * win)
    k = len(x) // n
    w = x[:k * n].reshape(k, n)
    t = np.arange(n) / rate
    ref = np.exp(-2j * np.pi * freq * t)
    level = np.abs(w @ ref) / n
    return level, max(level.max(initial=0.0) * 0.25, 1e-4)


def stereo_span(levels, fade, *, opus=False):
    """Windows from first to last simultaneous tone, including any gaps."""
    # One common threshold keeps leakage from the other tone from passing.
    threshold = max(1e-4, max(level.max() for level in levels) * 0.18)
    weaker = np.minimum(*levels)
    both = weaker > threshold
    # The mixed 440/660 Hz Opus tones cross the ordinary threshold
    # several times during the S75 speaker ramp. Require a clear onset,
    # then apply the ordinary threshold throughout the interval.
    loud = np.flatnonzero(weaker > threshold * 1.5 if fade and opus else both)
    if not loud.size:
        return both[:0]
    start, stop = loud[0], loud[-1] + 1
    if fade and not opus:
        # The S75 speaker ramps up. A 20 ms bin contains 8.8 cycles of
        # 440 Hz, so the estimate can recross the threshold on the way up.
        # Hold within 5% for the next two bins only, never across silence.
        end = min(start + 3, stop, S75_FADE_MS // 20)
        both[start:end] = weaker[start:end] > threshold * 0.95
    return both[start:stop]


class Video:
    def __init__(self, a, name):
        self.a = a
        self.name = name
        self.run = files_test.Run(a, name, {})
        self.failures = []
        self.marks = {}

    def fail(self, what):
        print(f'FAIL {what}', flush=True)
        self.failures.append(what)
        return False

    def state(self):
        out = self.run.cmd('video state', r'video: [^\n]*\n', 20) or ''
        m = STATE.search(out)
        if not m:
            return None
        g = m.groups()
        return {'name': g[0], 'state': g[1], 'pos': int(g[2]), 'dur': int(g[3]),
                'shown': int(g[4]), 'dropped': int(g[5]), 'av': int(g[6]), 'turns': int(g[9]),
                'view': (int(g[7]), int(g[8])), 'err': int(g[10]),
                'decoded': int(g[11] or 0), 'sound': g[12] == '1', 'osd': g[13] == '1'}

    def send(self, text):
        """A command that prints nothing: its echo is enough."""
        return uidemo.emu_ok('serial', self.name, '--send', f'fw89 {text}\\r', '--expect',
                             re.escape(text), '--timeout', 10)

    def heap(self):
        out = self.run.cmd('heap', r'fw89: heap [^\n]*\n', 20) or ''
        m = re.search(r'fw89: heap ([^\n]*)', out)
        print(f'heap: {m.group(1) if m else "?"}', flush=True)
        free = re.search(r'free=(\d+)', out)
        return int(free[1]) if free else None

    def hide(self):
        """END leaves the app in the switcher but releases its decoder for other apps."""
        before = self.heap()
        if not uidemo.emu_ok('key', self.name, f'{QEMU_KEYS["END_CALL"]}:150'):
            return self.fail('hide: END key failed')
        deadline = emu.PhoneDeadline(self.name, 20)
        while not deadline.expired():
            out = self.run.cmd('ui-state', r'ui-state: [^\n]*\n', 10) or ''
            if 'ui-state: home ' in out:
                break
            time.sleep(0.2)
        else:
            return self.fail('hide: did not return home')
        st = self.state()
        if not st or st['state'] != 'closed':
            return self.fail(f'hide: decoder still open ({st})')
        after = self.heap()
        # The four 32 KiB file windows alone account for 128 KiB.
        if before is None or after is None or after - before < 128 * 1024:
            return self.fail(f'hide: free heap {before} -> {after}')
        print(f'heap: hiding video released {after - before} bytes', flush=True)
        return True

    def open(self, path, wait=30):
        self.heap()
        uidemo.emu_ok('serial', self.name, '--send', f'fw89 video open {path}\\r', '--expect',
                      r'\n', '--timeout', 30)
        deadline = emu.PhoneDeadline(self.name, wait)
        while not deadline.expired():
            st = self.state()
            if st and st['name'] == Path(path).name and st['state'] == 'playing' and st['shown']:
                return st
            time.sleep(0.5)
        return None

    def modes(self):
        """Change decoding and output at a paused keyframe, then play the same file."""
        def mode(args, smooth, direct, reduced, compact=0):
            line = f'video mode: smooth={smooth} direct={direct} reduced={reduced} compact={compact}'
            if not self.run.cmd(f'video mode{args}', line, 30):
                return self.fail(f'mode{args}: expected {line}')
            return True

        def settled(turns, view=None):
            self.send('video settle')
            st = self.state()
            print(f'mode: {st}', flush=True)
            if not (st and st['state'] == 'paused' and st['turns'] == turns and
                    (view is None or st['view'] == view) and
                    st['sound'] and abs(st['pos'] - 2000) < 150):
                return self.fail('mode: wrong position, orientation or sound after reopen')
            return True

        self.send('video cue /card/Videos/mode.mp4')
        if not mode('', 0, 0, 0):
            return
        self.send('video seek 2000')
        if not settled(0) or not mode(' smooth on', 1, 0, 1) or not settled(0):
            return
        self.send('video rotate')
        if not mode(' compact on', 1, 0, 1, 1) or not settled(1, (120, 160)):
            return
        if not mode(' compact off', 1, 0, 1):
            return
        native = (240, 320) if self.a.board == 'el71' else (132, 176)
        if not settled(1) or not mode(' smooth off', 0, 0, 0) or not settled(1, native):
            return
        if not mode(' smooth on', 1, 0, 1):
            return
        if self.a.board in ('s75', 'c81'):
            if not mode(' direct on', 1, 1, 1) or not settled(1):
                return
            if not self.run.cmd('gfx-proto', r'gfx-proto: [^\n]*\byuv=off\b', 10):
                return self.fail('mode: global YUV switch changed')
        self.send('video play')
        # The emulator can flush the serial line in the middle of the counters.
        if not uidemo.emu_ok('wait', self.name, '--serial', r'video summary: end [^\n]*\n',
                             '--timeout', 90):
            return self.fail('mode: did not finish')
        log = (ROOT / 'build/run' / self.name / 'serial.log').read_text(errors='replace')
        summary = re.findall(r'video summary: end [^\n]*', log)[-1]
        print(f'mode: {summary}', flush=True)
        if not re.search(r'\bvuy=[1-9]', summary):
            return self.fail('mode: no direct VUY transfer')
        if self.a.board in ('s75', 'c81'):
            mode(' direct off', 1, 0, 1)
        if not mode(' smooth off', 0, 0, 0):
            return

        if self.a.board == 'el71':
            if not self.run.cmd('video mode full on', r'video mode: .*full=1', 30):
                return self.fail('mode: could not enable full screen on open')
            st = self.open('/card/Videos/native.mkv')
            print(f'native: {st}', flush=True)
            if not (st and st['turns'] == 1 and st['view'] == native and st['sound']
                    and not st['osd']):
                return self.fail('mode: expected unobscured native EL71 picture with sound')
            if not uidemo.emu_ok('wait', self.name, '--serial',
                                 r'video summary: end MS Video 1 320x240@8\.00 [^\n]*'
                                 r'vuy=0 rgb=[1-9][^\n]*\n', '--timeout', 90):
                return self.fail('mode: missing direct RGB playback at 320x240')
            if not self.run.cmd('video mode full off', r'video mode: .*full=0', 30):
                return self.fail('mode: could not restore normal startup')
            return
        if self.a.board not in ('s75', 'c81'):
            return

        # The clock covers some compact frames at first. Once it hides, use
        # normal RGB565 writes even for limited-range MPEG-4 with YUV off.
        self.send('video cue /card/Videos/mode.mp4')
        if not mode(' compact on', 0, 0, 0, 1):
            return
        self.send('video play')
        if not uidemo.emu_ok('wait', self.name, '--serial',
                             r'video summary: end [^\n]*vuy=0 rgb=[1-9][^\n]*\n', '--timeout', 90):
            return self.fail('mode: no RGB-only presentation')
        log = (ROOT / 'build/run' / self.name / 'serial.log').read_text(errors='replace')
        summary = re.findall(r'video summary: end [^\n]*', log)[-1]
        print(f'mode: {summary}', flush=True)
        if not re.search(r'\bcopied=[1-9]', summary) or 'gfx-rgb: on' not in log:
            return self.fail('mode: expected both composed and direct RGB frames')
        if not self.run.cmd('gfx-proto', r'gfx-proto: [^\n]*\byuv=off\b', 10):
            return self.fail('mode: RGB path changed the global YUV switch')

    def cardloss(self):
        """The S75 owner's card drop: a minute-long clip read from /card, then the card stops
        answering mid-play ("fw89 card fault 4": a read and three CMD13s unanswered). Every step
        must reach the console, and storaged must mount the card again once it answers."""
        log = ROOT / 'build/run' / self.name / 'serial.log'
        st = self.open('/card/Videos/long.mp4')
        if not st:
            return self.fail('cardloss: long.mp4 did not start')
        emu.phone_sleep(self.name, 20)
        before = log.read_bytes().decode(errors='replace')
        bad = re.findall(r'^(?:sd: |storaged: (?:removed|card stopped))[^\n]*', before, re.M)
        if bad:
            return self.fail(f'cardloss: card errors in 20 s of playback: {bad[:3]}')
        start = len(before)
        if not self.run.cmd('card fault 4', r'card: fault 4\n', 10):
            return self.fail('cardloss: no "card: fault"')
        deadline = emu.PhoneDeadline(self.name, 60)
        want = [r'sd: card stopped answering after read \d+\+\d+',
                r'storaged: card stopped answering \(cd low\)',
                r'storaged: removed /card \(card stopped answering\)',
                r'storaged: mounted /card']
        while not deadline.expired():
            after = log.read_bytes().decode(errors='replace')[start:]
            if all(re.search(w, after) for w in want):
                break
            time.sleep(0.5)
        else:
            missing = [w for w in want if not re.search(w, after)]
            return self.fail(f'cardloss: missing {missing}: {after[-400:]!r}')
        video = re.findall(r'^video: (?:read|seek) [^\n]*', after, re.M)
        lines = [l for l in after.splitlines() if l.startswith(('sd: ', 'storaged: ', 'video: '))]
        print(f'cardloss: lost and mounted again, {len(lines)} lines, video read errors '
              f'{len(video)}: {lines[:6]}', flush=True)
        return True

    def wav_seconds(self):
        """The capture's length so far, in seconds (from the file's size: the header's sizes
        are written at the end)."""
        p = ROOT / 'build/run' / self.name / 'audio.wav'
        if not p.exists() or p.stat().st_size < 64:
            return 0.0
        head = p.read_bytes()[:4096]
        fmt, data = head.find(b'fmt '), head.find(b'data')
        if fmt < 0 or data < 0:
            return 0.0
        byte_rate = struct.unpack('<I', head[fmt + 16:fmt + 20])[0]
        return max(p.stat().st_size - (data + 8), 0) / byte_rate

    def capture(self, label):
        path = ROOT / 'build/run' / self.name / 'audio.wav'
        capture = audio.read_capture(path, self.failures, label)
        if capture is None:
            print(f'FAIL {self.failures[-1]}', flush=True)
        return capture

    def sync(self):
        st = self.open('/card/Videos/sync.mp4')
        if not st:
            return self.fail('sync: sync.mp4 did not start playing')
        self.marks['sync'] = self.wav_seconds()
        avs, p0, w0 = [], st['pos'], self.marks['sync']
        for _ in range(10):
            time.sleep(0.5)
            st = self.state()
            if not st or st['state'] != 'playing':
                break
            avs.append(st['av'])
            # The pause step needs 2.5 s of the clip left, by the phone's clock: on a busy host
            # ten polls can outlast it.
            if st['pos'] >= st['dur'] - 3000:
                break
        ok = True
        if not st:
            return self.fail('sync: no state')
        # Against the phone's clock: the sound captured meanwhile.
        ran, heard = st['pos'] - p0, (self.wav_seconds() - w0) * 1000
        print(f'sync: pos {p0} -> {st["pos"]} with {heard:.0f} ms captured, shown {st["shown"]}, '
              f'dropped {st["dropped"]}, av {avs}', flush=True)
        # The pause and seek checks can still use the player's state if capture failed.
        if ran < 2000 or abs(ran - heard) > 500:
            self.fail(f'sync: the position ran {ran} ms while {heard:.0f} ms were captured')
        if st['shown'] < 15:
            ok = self.fail(f'sync: {st["shown"]} frames shown')
        if not avs or max(abs(v) for v in avs) > SYNC_MS:
            ok = self.fail(f'sync: av {avs} beyond {SYNC_MS} ms')
        return ran >= 2000 and ok

    def pause(self):
        # The key is the video's while it is in front, not the music queue's.
        uidemo.emu_ok('key', self.name, uidemo.Phone(self.name, self.a.board).keys['play_pause'])
        # Paused by the phone's account, however long the command took to land on a busy host.
        deadline = emu.PhoneDeadline(self.name, 10)
        a = self.state()
        while a and a['state'] == 'playing' and not deadline.expired():
            time.sleep(0.3)
            a = self.state()
        self.marks['pause'] = self.wav_seconds()
        emu.phone_sleep(self.name, 2)
        b = self.state()
        self.marks['resume'] = self.wav_seconds()
        if not a or not b:
            return self.fail('pause: no state')
        print(f'pause: {a["state"]} pos {a["pos"]} -> {b["state"]} pos {b["pos"]}', flush=True)
        if a['state'] != 'paused' or b['state'] != 'paused' or abs(b['pos'] - a['pos']) > 50:
            return self.fail(f'pause: {a["state"]} {a["pos"]}, then {b["state"]} {b["pos"]}')
        return True

    def seek(self):
        # Judged while still paused (from pause()): a loaded host answers the state query late,
        # and a playing video would be past the mark by then.
        self.send(f'video seek {SEEK_MS}')
        emu.phone_sleep(self.name, 1.0)
        st = self.state()
        if not st:
            return self.fail('seek: no state')
        print(f'seek: {st["state"]} pos {st["pos"]} shown {st["shown"]}', flush=True)
        ok = True
        if not SEEK_MS - 1000 <= st['pos'] <= SEEK_MS + 1000 or st['state'] != 'paused':
            ok = self.fail(f'seek: {st["state"]} at {st["pos"]} after seeking to {SEEK_MS}')
        self.send('video play')
        deadline = emu.PhoneDeadline(self.name, 15)
        while not deadline.expired():
            st = self.state()
            if st and st['state'] == 'ended':
                break
            emu.phone_sleep(self.name, 1)
        self.marks['ended'] = self.wav_seconds()
        if not st or st['state'] != 'ended':
            ok = self.fail(f'seek: not ended ({st and st["state"]})')
        return ok

    def aac(self):
        # A fresh boot with no music playing, so DSP work comes from this video alone.
        st = self.open('/card/Videos/stereo.mp4')
        if not st:
            return self.fail('aac: video failed to start')
        deadline = emu.PhoneDeadline(self.name, 60)
        while st['state'] == 'playing' and not deadline.expired():
            emu.phone_sleep(self.name, 1)
            st = self.state() or st
        print(f'aac: {st}', flush=True)
        if st['state'] != 'ended' or st['err'] or not st['shown'] or not st['sound']:
            return self.fail('aac: incomplete playback')
        serial = self.run.cmd('dsp-info', r'dsp-info: aac [^\n]*\n', 20) or ''
        aac = re.search(r'dsp-info: aac frames=(\d+) fallback=(\d+) errors=(\d+)', serial)
        if not aac or not int(aac[1]) or int(aac[3]):
            return self.fail('aac: the soundtrack made no DSP jobs (aac-dsp, D122)')
        print(f'aac: {aac[0]}', flush=True)
        if self.a.only == 'fir':
            pattern = r'dsp-info: fir samples=(\d+) fallback=(\d+) errors=(\d+) slices=(\d+)'
            fir = re.search(pattern, serial)
            if not fir or not int(fir[1]) or int(fir[3]) or not int(fir[4]):
                return self.fail('fir: missing DSP activity or command error')
            print(f'fir: {fir[0]}', flush=True)
            if not re.search(r'dsp-info: pcm .*underruns=0\b', serial):
                return self.fail('fir: missing PCM statistics or underrun')
        uidemo.emu_ok('stop', self.name)
        run = ROOT / 'build/run' / self.name
        log = (run / 'serial.log').read_text(errors='replace')
        clip = log[log.rfind('fw89 video open /card/Videos/stereo.mp4'):]
        # While layer 1's packet channel holds the DSP's words, frames go to Helix's own synthesis;
        # each switch restarts the overlap, a dip of about a frame (doc/aac-dsp.md, D108).
        switches = 2 if 'gprs pdch tn' in clip or 'gprs pdch off' in clip else 0
        if switches:
            print('aac: a packet channel ran during the clip', flush=True)
        capture = self.capture(self.a.only)
        return capture is not None and self.stereo_audio(*capture, dips=switches)

    def opus(self):
        # A slow video thread can starve the PCM writer even with no DSP underrun.
        if not self.open('/card/Videos/stereo.mkv'):
            return self.fail('opus: video failed to start')
        if not uidemo.emu_ok('wait', self.name, '--serial', 'video summary: end ', '--timeout', 60):
            return self.fail('opus: no EOF report')
        st = self.state()
        if not st or st['state'] != 'ended' or st['err'] or not st['sound']:
            return self.fail(f'opus: incomplete playback ({st})')
        serial = self.run.cmd('dsp-info', r'dsp-info: pcm [^\n]*\n', 20) or ''
        if not re.search(r'dsp-info: pcm .*underruns=0\b', serial):
            return self.fail('opus: missing PCM statistics or underrun')
        uidemo.emu_ok('stop', self.name)
        run = ROOT / 'build/run' / self.name
        log = (run / 'serial.log').read_text(errors='replace')
        line = re.search(r'video summary: end [^\n]*', log)
        if not line:
            return self.fail('opus: no playback summary')
        print(line[0], flush=True)
        counts = dict(re.findall(r'\b(ms|ui)=(\d+)', line[0]))
        # Require 30% of the source pictures to reach the display. A
        # stalled playback clock can otherwise inflate frame counts.
        frames = 9 * opus_fps(self.a)
        if int(counts.get('ui', 0)) * 10 < frames * 3 or abs(int(counts.get('ms', 0)) - 9000) > 500:
            return self.fail('opus: too few pictures or incorrect playback duration')
        capture = self.capture('opus')
        if capture is None:
            return False
        return self.stereo_audio(*capture, name='opus', tones=(440, 660), duration_ms=9000)

    def stereo_audio(self, rate, x, *, name='aac', tones=(440, 880), duration_ms=10000, dips=0):
        # The S75 speaker mixes both channels. On the EL71 headset also check channel order.
        stereo = self.a.board == 'el71'
        if len(x) < rate or (stereo and (x.ndim != 2 or x.shape[1] != 2)):
            return self.fail(f'{name}: incomplete capture')
        levels = [tone_windows(x[:, i] if stereo else audio.mono(x), rate, hz, 0.02)[0]
                  for i, hz in enumerate(tones)]
        span = stereo_span(levels, not stereo, opus=name == 'opus')
        if not span.size:
            return self.fail(f'{name}: missing stereo tone')
        holes = int((~span).sum())
        print(f'{name}: both tones {span.size * 20} ms, missing windows {holes}', flush=True)
        if holes > dips or span.size * 20 < duration_ms - 500 - (0 if stereo else S75_FADE_MS):
            return self.fail(f'{name}: short or interrupted stereo tone')
        return True

    def drops(self):
        self.marks['heavy'] = self.wav_seconds()
        st = self.open('/card/Videos/heavy.mp4')
        if not st:
            return self.fail('drops: heavy.mp4 did not start playing')
        deadline = emu.PhoneDeadline(self.name, 30)
        while not deadline.expired():
            emu.phone_sleep(self.name, 1)
            st = self.state() or st
            if st['state'] != 'playing':
                break
        emu.phone_sleep(self.name, 1)
        self.marks['heavy_end'] = self.wav_seconds()
        print(f'drops: {st["state"]} pos {st["pos"]} shown {st["shown"]} '
              f'dropped {st["dropped"]} av {st["av"]}', flush=True)
        if st['state'] != 'ended':
            return self.fail(f'drops: {st["state"]}, not ended')
        if st['dropped'] == 0:
            return self.fail('drops: no frame dropped (the emulator kept up)')
        return True

    def plays(self, part):
        """part.mp4 opens, shows frames and its position advances (slowly is fine)."""
        st = self.open(f'/card/Videos/{part}.mp4', wait=60)
        if not st:
            return self.fail(f'{part}: {part}.mp4 did not start playing ({self.state()})')
        p0 = st['pos']
        emu.phone_sleep(self.name, 6)
        st = self.state() or st
        print(f'{part}: {st["state"]} pos {p0} -> {st["pos"]} shown {st["shown"]} '
              f'dropped {st["dropped"]} err {st["err"]}', flush=True)
        if st['err'] or st['state'] not in ('playing', 'ended') or st['pos'] <= p0:
            return self.fail(f'{part}: {st["state"]} at {st["pos"]} (from {p0}), err {st["err"]}')
        self.send('video pause')
        return True

    def large(self):
        return self.plays('large')

    def wide(self):
        return self.plays('wide')

    def huge(self):
        self.heap()
        uidemo.emu_ok('serial', self.name, '--send', 'fw89 video open /card/Videos/huge.mp4\\r',
                      '--expect', r'\n', '--timeout', 30)
        deadline, st = emu.PhoneDeadline(self.name, 30), None
        while not deadline.expired():
            st = self.state()
            if st and st['name'] == 'huge.mp4' and st['state'] == 'closed':
                break
            time.sleep(0.5)
        print(f'huge: {st and st["state"]} err {st and st["err"]}', flush=True)
        if not st or st['state'] != 'closed' or st['err'] != -EFBIG:
            return self.fail(f'huge: {st and st["state"]}, err {st and st["err"]}, '
                             f'not refused with {-EFBIG}')
        return True

    def survey(self, names, seconds):
        """Each file in turn for `seconds`: a line of what it did (--files)."""
        wav = ROOT / 'build/run' / self.name / 'audio.wav'
        for name, orig in names:
            path = f'/card/Videos/{name}'
            self.heap()
            uidemo.emu_ok('serial', self.name, '--send', f'fw89 video open {path}\\r', '--expect',
                          r'\n', '--timeout', 30)
            self.run.cmd('cpu-info reset', r'cpu-info: reset[^\n]*\n', 20)
            t0, w0 = time.monotonic(), self.wav_seconds()
            first = last = None
            while time.monotonic() - t0 < seconds:
                emu.phone_sleep(self.name, 1)
                st = self.state()
                if st and st['name'] == name:
                    last = st
                    if first is None and st['shown']:
                        first = (time.monotonic() - t0, st)
                    if st['state'] in ('closed', 'ended', 'failed'):
                        break
            w1 = self.wav_seconds()
            # The phone's clock and CPU load: the host's speed doesn't change them.
            cpu = self.run.cmd('cpu-info', r'cpu-info: running[^\n]*\n', 20) or ''
            m = re.search(r'governor=\S+ ms=(\d+).*?cpu-info: running ms=\d+ pct=(\d+)', cpu,
                          re.S)
            phone_ms, busy = (int(m.group(1)), int(m.group(2))) if m else (0, -1)
            level = -120.0
            if wav.exists() and w1 > w0 + 0.5:
                try:
                    rate, x = audio.read_wav(wav)
                    seg = audio.mono(x)[int(w0 * rate):int(w1 * rate)]
                    level = audio.to_db(audio.rms(seg)) if seg.size else level
                except ValueError:
                    pass
            self.send('video pause')
            if not last:
                print(f'survey: {orig}: no state', flush=True)
                continue
            ran = time.monotonic() - t0
            fps = last['shown'] * 1000 / last['pos'] if last['pos'] else 0
            dfps = last['decoded'] * 1000 / last['pos'] if last['pos'] else 0
            print(f'survey: {orig}: {last["state"]} err {last["err"]} pos {last["pos"]} ms in '
                  f'{ran:.0f} s ({phone_ms} ms by the phone, cpu {busy}%), shown '
                  f'{last["shown"]} dropped {last["dropped"]} decoded '
                  f'{last["decoded"]} ({fps:.1f} shown/s, {dfps:.1f} decoded/s), sound '
                  f'{int(last["sound"])}, capture {level:.0f} dBFS, first picture '
                  f'{"%.0f s" % first[0] if first else "never"}', flush=True)

    def codecs(self):
        ok = True
        for name, want_sound in (('opus.mkv', True), ('vorbis.mkv', True), ('aac51.mkv', True),
                                 ('flv.flv', True), ('hevc.mp4', True), ('mp2.mkv', False)):
            w0 = self.wav_seconds()
            st = self.open(f'/card/Videos/{name}', wait=60)
            if not st:
                ok = self.fail(f'codecs: {name} did not start playing ({self.state()})')
                continue
            p0 = st['pos']
            emu.phone_sleep(self.name, 4)
            st = self.state() or st
            w1 = self.wav_seconds()
            self.send('video pause')
            level = -120.0
            wav = ROOT / 'build/run' / self.name / 'audio.wav'
            if w1 > w0 + 1:
                try:
                    rate, x = audio.read_wav(wav)
                    seg = audio.mono(x)[int((w0 + 0.5) * rate):int(w1 * rate)]
                    if seg.size:
                        lv, _thr = tone_windows(seg, rate, 440, 0.05)
                        level = audio.to_db(float(np.median(lv)) * 2)
                except ValueError:
                    pass
            print(f'codecs: {name}: {st["state"]} pos {p0} -> {st["pos"]} shown {st["shown"]} '
                  f'decoded {st["decoded"]} sound {int(st["sound"])} 440 Hz {level:.0f} dBFS',
                  flush=True)
            if st['err'] or st['state'] not in ('playing', 'ended') or st['pos'] <= p0:
                ok = self.fail(f'codecs: {name} {st["state"]} at {st["pos"]}, err {st["err"]}')
            if st['sound'] != want_sound:
                ok = self.fail(f'codecs: {name} sound {int(st["sound"])}')
            if want_sound and level < -50:
                ok = self.fail(f'codecs: {name}: no 440 Hz in the capture ({level:.0f} dBFS)')
        return ok

    def summary(self):
        """One record on short Right, one on EOF, none extra on hide. No overlay."""
        if not self.open('/card/Videos/first.mp4'):
            return self.fail('summary: first clip failed')
        self.send('video rotate')
        emu.phone_sleep(self.name, 1)
        if not uidemo.emu_ok('key', self.name, f'{QEMU_KEYS["NAV_RIGHT"]}:120'):
            return self.fail('summary: short Right failed')
        if not uidemo.emu_ok('wait', self.name, '--serial', 'video summary: stop ', '--timeout', 20):
            return self.fail('summary: no stop report')
        emu.phone_sleep(self.name, 1)
        self.send('video seek 3000')
        if not uidemo.emu_ok('wait', self.name, '--serial', 'video summary: end ', '--timeout', 45):
            return self.fail('summary: no EOF report')
        st = self.state()
        if not st or st['name'] != 'second.mp4' or not self.hide():
            return self.fail(f'summary: next clip or hide failed ({st})')
        log = (ROOT / 'build/run' / self.name / 'serial.log').read_text(errors='replace')
        lines = re.findall(r'video summary: [^\n]+', log)
        if len(lines) != 2:
            return self.fail(f'summary: expected two reports, got {lines}')
        for reason, line in zip(('stop', 'end'), lines):
            print(line, flush=True)
            if not line.startswith(f'video summary: {reason} ') or '160x90@25.00' not in line or \
                    '.mp4' in line:
                return self.fail(f'summary: incorrect clip identification ({line})')
            f = dict(x.split('=') for x in line.split() if '=' in x)
            expected_segments = 1 if reason == 'stop' else 2
            if int(f['segments']) != expected_segments or int(f['ui']) != int(f['copied']) + int(f['direct']) or \
                    int(f['direct']) != int(f['vuy']) + int(f['rgb']) or \
                    int(f['vuy' if self.a.yuv else 'copied']) <= 0 or \
                    int(f['rgb']) or int(f['ui']) > int(f['shown']):
                return self.fail(f'summary: inconsistent frame counts ({line})')
            for k in ('shown', 'ui', 'direct'):
                if abs(float(f[k + '_fps']) - 1000 * int(f[k]) / int(f['ms'])) > 0.0051:
                    return self.fail(f'summary: incorrect {k} rate ({line})')
        return True

    def fullscreen(self):
        st = self.open('/card/Videos/opus.mkv', wait=60)
        if not st:
            return self.fail('fullscreen: opus.mkv did not start playing')
        self.send('video rotate')
        emu.phone_sleep(self.name, 1)
        a = self.state()
        self.send('video seek 1000')
        time.sleep(0.5)
        b = self.state()
        emu.phone_sleep(self.name, 2.5)
        c = self.state()
        self.send('video rotate')
        self.send('video pause')
        if not a or not b or not c:
            return self.fail('fullscreen: no state')
        print(f'fullscreen: turns {a["turns"]} osd {int(a["osd"])}, after a seek '
              f'{int(b["osd"])}, 3 s later {int(c["osd"])}', flush=True)
        if a['turns'] != 1 or a['osd'] or not b['osd'] or c['osd']:
            return self.fail('fullscreen: the time over the picture not hidden, shown after a '
                             'seek and hidden again')
        return True

    def overlay_lines(self):
        """The overlay's name and four lines, [] when it is off, None without an answer."""
        out = self.run.cmd('video overlay', r'video overlay: [^\n]*\n', 20) or ''
        m = OVERLAY.search(out)
        if not m:
            return None
        return [] if m.group(1) == 'off' else [g or '' for g in m.groups()[1:]]

    def star(self, on):
        """*, then until the console (the UI's thread, which draws the change in the same
        call) says the overlay is on or off. Never "video settle" while paused: it holds the UI
        thread for its whole 5 s waiting for a picture."""
        uidemo.emu_ok('key', self.name, f'{QEMU_KEYS["STAR"]}:150')
        deadline = emu.PhoneDeadline(self.name, 10)
        while not deadline.expired():
            lines = self.overlay_lines()
            if lines is not None and bool(lines) == on:
                return True
            time.sleep(0.3)
        return self.fail(f'overlay: not {"on" if on else "off"} after *')

    def paused(self):
        deadline = emu.PhoneDeadline(self.name, 10)
        while not deadline.expired():
            st = self.state()
            if st and st['state'] == 'paused':
                return
            time.sleep(0.3)

    def shot(self, name, steady=False):
        """A screenshot; steady: once two taken 0.5 s apart are the same (the UI draws a
        change after the command that made it has answered)."""
        out = ROOT / 'build/run' / self.name / f'{name}.png'
        last = None
        for _ in range(10):
            uidemo.emu_ok('shot', self.name, str(out))
            im = np.asarray(Image.open(out).convert('RGB'), dtype=np.int32)
            if not steady or (last is not None and np.array_equal(im, last)):
                return im
            last = im
            time.sleep(0.5)
        return im

    def overlay_box(self, on, off, what):
        """Where screenshots on and off differ: (x0, y0, x1, y1), or a failure."""
        diff = np.abs(on - off).max(axis=2) > 40
        ys, xs = np.nonzero(diff)
        if not ys.size:
            self.fail(f'overlay: {what}: no difference with the overlay on')
            return None
        x0, y0, x1, y1 = xs.min(), ys.min(), xs.max(), ys.max()
        box = on[y0:y1 + 1, x0:x1 + 1]
        white = int(np.sum(box.min(axis=2) >= 230))
        print(f'overlay: {what}: box {x0},{y0} to {x1},{y1}, {white} white pixels', flush=True)
        if white < 40:
            self.fail(f'overlay: {what}: {white} white pixels in the box')
            return None
        return x0, y0, x1, y1

    def overlay_check(self, lines, st, turned):
        ok = True
        if lines[0] != 'sync.mp4':
            ok = self.fail(f'overlay: name {lines[0]!r}')
        lines = lines[1:]
        m = OV_FPS.fullmatch(lines[0])
        if not m:
            return self.fail(f'overlay: line 1 {lines[0]!r}')
        fps = int(m.group(1)) if m.group(1) != '-' else -1
        dropped = int(m.group(3)) * (1000 if m.group(4) else 1)
        shown = int(m.group(5)) * (1000 if m.group(6) else 1)
        # Sampled up to a second before "state": at most that many frames fewer.
        if m.group(2) != '15' or not 1 <= fps <= 16:
            ok = self.fail(f'overlay: {fps} frames shown of {m.group(2)} a second')
        if not st['shown'] - 2 * 15 <= shown <= st['shown'] or dropped > st['dropped']:
            ok = self.fail(f'overlay: drop {dropped}/{shown}, state {st["dropped"]}/{st["shown"]}')
        w, h = st['view']
        size = f'240x180=>{h}x{w}' if turned else f'240x180=>{w}x{h}'
        if lines[1] != size:
            ok = self.fail(f'overlay: line 2 {lines[1]!r}, not {size!r}')
        if not re.fullmatch(r'H\.264 (CBP|Constrained Baseline) \d\.\d \d+k', lines[2]):
            ok = self.fail(f'overlay: line 3 {lines[2]!r}')
        if not re.fullmatch(r'AAC LC 16k mono \d+k', lines[3]):
            ok = self.fail(f'overlay: line 4 {lines[3]!r}')
        return ok

    def overlay(self):
        """The technical overlay (*) on sync.mp4, in the view and in full screen."""
        st = self.open('/card/Videos/sync.mp4')
        if not st:
            return self.fail('overlay: sync.mp4 did not start playing')
        ok = True
        for turned in (False, True):
            what = 'full screen' if turned else 'view'
            if turned:
                self.send('video rotate')
                self.send('video seek 0')
            self.star(True)
            emu.phone_sleep(self.name, 2)
            lines, st = self.overlay_lines(), self.state()
            print(f'overlay: {what}: {lines}', flush=True)
            if not lines or not st:
                ok = self.fail(f'overlay: {what}: not on after * ({lines})')
                continue
            st['view'] = self.view()
            ok = self.overlay_check(lines, st, turned) and ok
            self.shot(f'overlay-{"full" if turned else "view"}-playing')
            self.send('video pause')
            self.paused()
            on = self.shot(f'overlay-{"full" if turned else "view"}', steady=True)
            off_ok = self.star(False)
            off = self.shot(f'overlay-{"full" if turned else "view"}-off', steady=True)
            box = self.overlay_box(on, off, what) if off_ok else None
            if not box:
                ok = False
            # The name's letters start below their line's top.
            elif turned and (box[0] > 10 or box[3] < on.shape[0] - 5):
                ok = self.fail(f'overlay: full screen: {box} not at the bottom left')
            elif not turned and (box[0] > 4 or box[1] > on.shape[0] // 2):
                ok = self.fail(f'overlay: view: {box} not at the top left')
            self.send('video play')
            if turned:
                self.send('video rotate')
        self.send('video pause')
        return ok

    def view(self):
        out = self.run.cmd('video state', r'video: [^\n]*\n', 20) or ''
        m = re.search(r' view (\d+)x(\d+) ', out)
        return (int(m.group(1)), int(m.group(2))) if m else (0, 0)

    def orient(self):
        st = self.open('/card/Videos/orient.mp4', wait=60)
        if not st:
            return self.fail('orient: orient.mp4 did not start playing')
        self.send('video pause')
        self.send('video rotate')
        self.send('video settle')
        out = ROOT / 'build/run' / self.name / 'orient.png'
        uidemo.emu_ok('shot', self.name, str(out))
        st = self.state()
        self.send('video rotate')
        im = np.asarray(Image.open(out).convert('L'), dtype=np.float64)
        h, w = im.shape
        band = im[h // 4:h * 3 // 4]
        left, right = band[:, w // 8:w * 3 // 8].mean(), band[:, w * 5 // 8:w * 7 // 8].mean()
        print(f'orient: turns {st and st["turns"]}, left {left:.0f} right {right:.0f}',
              flush=True)
        if not (left > 200 and right < 50):
            return self.fail(f'orient: the picture\'s top is not at the left (left {left:.0f}, '
                             f'right {right:.0f})')
        return True

    def stacks(self):
        out = self.run.cmd('stack all', r'fw89: stack all done[^\n]*\n', 20) or ''
        return {m.group(1): (int(m.group(2)), int(m.group(3))) for m in
                re.finditer(r'fw89: stack \d+ (ui|video) (\d+) of (\d+)', out)}

    def stack(self):
        used = self.stacks()
        print(f'stack: {used}', flush=True)
        if 'ui' not in used or used['ui'][0] > UI_STACK_MAX:
            return self.fail(f'stack: the ui thread used {used.get("ui")} (max {UI_STACK_MAX})')
        return True

    def deep(self):
        """Hostile metadata: the FLVs play with the engine's stack within VIDEO_STACK_MAX, the
        MP4 nested past FFmpeg's limit is refused as damaged; the ui thread stays shallow."""
        ok = True
        for name in ('deep.flv', 'keys.flv'):
            st = self.open(f'/card/Videos/{name}', wait=60)
            used = self.stacks()
            print(f'deep: {name}: {st and st["state"]} shown {st and st["shown"]}, stack {used}',
                  flush=True)
            if not st:
                ok = self.fail(f'deep: {name} did not play ({self.state()})')
            elif 'video' not in used or used['video'][0] > VIDEO_STACK_MAX:
                ok = self.fail(f'deep: {name}: the engine used {used.get("video")}')
            self.send('video pause')
        uidemo.emu_ok('serial', self.name, '--send', 'fw89 video open /card/Videos/deep.mp4\\r',
                      '--expect', r'\n', '--timeout', 30)
        deadline, st = emu.PhoneDeadline(self.name, 30), None
        while not deadline.expired():
            st = self.state()
            if st and st['name'] == 'deep.mp4' and st['state'] == 'closed':
                break
            time.sleep(0.5)
        print(f'deep: deep.mp4: {st and st["state"]} err {st and st["err"]}', flush=True)
        if not st or st['state'] != 'closed' or st['err'] != -EINVAL:
            ok = self.fail(f'deep: deep.mp4 {st and st["state"]} err {st and st["err"]}, '
                           f'not refused with {-EINVAL}')
        return self.stack() and ok

    def audio(self):
        uidemo.emu_ok('stop', self.name)
        capture = self.capture('audio')
        if capture is None:
            return False
        rate, x = capture
        x = audio.mono(x)
        ok = 'resume' not in self.marks or self.sync_audio(rate, x)
        return ('heavy_end' not in self.marks or self.drops_audio(rate, x)) and ok

    def sync_audio(self, rate, x):
        ok = True
        # The beeps of sync.mp4 before the pause: onsets 1000 ms apart.
        lo, hi = (int(self.marks.get(k, 0) * rate) for k in ('sync', 'pause'))
        level, thr = tone_windows(x[lo:hi], rate, 1000, 0.005)
        if not level.size:
            return self.fail('audio: no capture for sync.mp4 before pause')
        on = np.flatnonzero((level[1:] > thr) & (level[:-1] <= thr)) * 5 + lo * 1000 // rate
        gaps = np.diff(on)
        print(f'audio: beeps at {on.tolist()} ms, gaps {gaps.tolist()}', flush=True)
        if len(gaps) < 2 or np.any(np.abs(gaps - 1000) > BEEP_TOL_MS):
            ok = self.fail(f'audio: the beeps are {gaps.tolist()} ms apart')
        # No beep while paused (the pause's first 0.3 s may hold the last of the sound).
        lo, hi = int((self.marks['pause'] + 0.3) * rate), int(self.marks['resume'] * rate)
        if hi > lo:
            level, _ = tone_windows(x[lo:hi], rate, 1000, 0.005)
            if level.size and level.max() > thr:
                ok = self.fail('audio: a beep while paused')
        return ok

    def drops_audio(self, rate, x):
        # heavy.mp4's tone, whole while frames are dropped.
        lo, hi = int(self.marks['heavy'] * rate), int(self.marks['heavy_end'] * rate)
        if len(x[lo:hi]) < int(rate * 0.02):
            return self.fail('audio: no capture for heavy.mp4')
        level, thr = tone_windows(x[lo:hi], rate, 440, 0.02)
        loud = np.flatnonzero(level > thr)
        if loud.size == 0:
            return self.fail('audio: no 440 Hz tone for heavy.mp4')
        span = level[loud[0]:loud[-1] + 1]
        holes = int(np.sum(span <= thr))
        print(f'audio: heavy tone {span.size * 20} ms, {holes} windows of 20 ms without it',
              flush=True)
        least = TONE_MIN_MS - (S75_FADE_MS if self.a.board in ('s75', 'c81') else 0)
        if span.size * 20 < least or holes:
            return self.fail(f'audio: the tone lasts {span.size * 20} ms with {holes} holes')
        return True

    def exercise(self, survey):
        if survey:
            self.survey(survey, self.a.seconds)
        elif self.a.only == 'modes':
            self.modes()
        elif self.a.only in ('aac', 'fir'):
            self.aac()
        elif self.a.only == 'opus':
            self.opus()
        elif self.a.only == 'drops':
            if self.drops():
                self.audio()
        elif self.a.only == 'large':
            self.large()
            self.wide()
            self.huge()
        elif self.a.only == 'summary':
            self.summary()
        elif self.a.only == 'cardloss':
            self.cardloss()
        elif self.a.only == 'overlay':
            self.overlay()
            self.hide()
        elif self.a.only == 'codecs':
            self.codecs()
            self.deep()
            self.fullscreen()
            self.orient()
        else:
            if self.sync() and self.pause():
                self.seek()
            self.drops()
            self.large()
            self.wide()
            self.huge()
            self.codecs()
            self.deep()
            self.fullscreen()
            self.orient()
            self.overlay()
            self.hide()
            self.audio()


def start(name, board, flash, card, extra=()):
    uidemo.emu_ok('stop', name)
    if not uidemo.emu_ok('start', name, '--device', f'siemens-{board}', '--flash', flash,
                         '--serial', '--sdcard', card, '--wav', *extra):
        return False
    if not uidemo.emu_ok('wait', name, '--serial', r'fw89_main: ui -?\d+', '--timeout', 240):
        return False
    if board == 'el71':
        # Or the headset takes the console's lines (doc/hw/accessory.md fact 14).
        uidemo.emu_ok('serial', name, '--send', r'fw89 audio keep-uart\r', '--expect',
                      'audio: keep-uart', '--timeout', 60)
        if not uidemo.emu_ok('mon', name, 'qom-set', '/machine/peripheral/IO_CONNECTOR',
                             'accessory', 'headset-stereo'):
            return False
        time.sleep(0.5)
        # The console line typed right after a plug is lost: an empty one first.
        uidemo.emu_ok('serial', name, '--send', r'\r', '--expect', r'\n', '--timeout', 3)
    if not uidemo.emu_ok('wait', name, '--serial', r'storaged: mounted /card', '--timeout', 60):
        return False
    return uidemo.boot_screen_gone(name)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: video-<board>)')
    p.add_argument('--no-build', action='store_true', help='use the existing image')
    p.add_argument('--only', choices=['drops', 'aac', 'fir', 'opus', 'large', 'codecs', 'overlay', 'summary',
                                      'cardloss', 'modes'],
                   help='only that part (large: and wide and huge)')
    p.add_argument('--files', type=Path,
                   help='instead of the test: play each video in this folder (never committed) '
                        'and print what it did')
    p.add_argument('--seconds', type=int, default=20, help='--files: seconds for each')
    p.add_argument('--yuv', action='store_true', help='test DIF YUV conversion (default: RGB565)')
    a = p.parse_args()
    name = a.name or f'video-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        sys.exit(f'video_test: set FW89_FULLFLASH_{a.board.upper()} or --base')
    out = ROOT / 'build' / a.board
    work = out / ('video-test-yuv' if a.yuv else 'video-test')
    if a.only in ('aac', 'fir', 'opus', 'modes'):
        work = out / f'video-test-{a.only}-{Path(name).name}'
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board])
    shutil.rmtree(work, ignore_errors=True)
    (work / 'clips').mkdir(parents=True)
    survey = []
    if a.files:
        for i, f in enumerate(sorted(p for p in a.files.iterdir() if p.is_file())):
            # The console splits its line at spaces: short names on the card.
            short = f'f{i:02d}{f.suffix.lower()}'
            try:
                os.link(f, work / 'clips' / short)
            except OSError:
                shutil.copyfile(f, work / 'clips' / short)
            survey.append((short, f.name))
    elif a.only == 'modes':
        ff('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=15:duration=8',
           '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=32000:duration=8',
           '-c:v', 'mpeg4', '-threads:v', '1', '-g', '15', '-bf', '0', '-q:v', '5',
           '-c:a', 'aac', '-b:a', '48k', work / 'clips' / 'mode.mp4')
        if a.board == 'el71':
            subprocess.run([sys.executable, ROOT / 'tools/video/convert.py', '--preset', 'el71',
                            work / 'clips' / 'mode.mp4', work / 'clips' / 'native.mkv'], check=True)
    elif a.only in ('aac', 'fir'):
        rate = 44100 if a.only == 'aac' else 22050
        ff('-f', 'lavfi', '-i', 'testsrc2=size=240x176:rate=15:duration=10',
           '-f', 'lavfi', '-i', f'aevalsrc=0.25*sin(2*PI*440*t)|0.25*sin(2*PI*880*t):s={rate}:d=10',
           '-c:v', 'mpeg4', '-g', '15', '-threads', '1', '-b:v', '320k', '-pix_fmt', 'yuv420p',
           '-c:a', 'aac', '-b:a', '128k', '-shortest', work / 'clips' / 'stereo.mp4')
    elif a.only == 'opus':
        fps = opus_fps(a)
        ff('-f', 'lavfi', '-i', f'testsrc2=size=160x120:rate={fps}:duration=9',
           '-f', 'lavfi', '-i', 'aevalsrc=0.125*sin(2*PI*440*t)|0.125*sin(2*PI*660*t):s=48000:d=9',
           '-c:v', 'mpeg4', '-g', '12', '-bf', '0', '-threads:v', '1', '-b:v', '210k',
           '-c:a', 'libopus', '-threads:a', '1', '-b:a', '96k', '-ac', '2',
           work / 'clips' / 'stereo.mkv')
    elif a.only == 'cardloss':
        ff('-f', 'lavfi', '-i', 'testsrc2=size=240x176:rate=15:duration=60',
           '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=16000:duration=60',
           '-c:v', 'mpeg4', '-g', '15', '-threads', '1', '-b:v', '600k', '-pix_fmt', 'yuv420p',
           '-c:a', 'aac', '-b:a', '48k', '-ac', '1', '-shortest', work / 'clips' / 'long.mp4')
    elif a.only == 'summary':
        first = work / 'clips' / 'first.mp4'
        ff('-f', 'lavfi', '-i', 'testsrc2=size=160x90:rate=25:duration=7', '-c:v', 'libx264',
           '-profile:v', 'baseline', '-refs', '1', '-g', '25', first)
        shutil.copyfile(first, work / 'clips' / 'second.mp4')
    else:
        make_clips(work / 'clips')
    flash = work / 'flash.bin'
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board,
                '--base', Path(base).resolve(), '--out', flash])
    card = work / 'card.img'
    make_card(card, work / 'clips')
    if a.only in ('aac', 'fir'):  # by default the ARM decodes and interpolates
        cfg = work / 'fw89-test.cfg'
        cfg.write_text('audio.dsp_decoders = 2\n')
        files_test.mtools(['mcopy', '-i', gen.part_spec(card), str(cfg), '::'])
    v = Video(a, name)
    default = 'on' if a.board == 'el71' else 'off'
    wanted = default if a.only == 'modes' else 'on' if a.yuv else 'off'
    ready = False
    try:
        if not start(name, a.board, flash, card):
            v.fail('start: no "fw89_main: ui" or no card at boot')
        elif not v.run.cmd('gfx-proto', rf'gfx-proto: [^\n]*\byuv={default}\b', 10):
            v.fail(f'yuv: expected {a.board} to boot with yuv={default}')
        elif wanted != default and not v.run.cmd(f'gfx-proto yuv {wanted}',
                                                 rf'gfx-proto: [^\n]*\byuv={wanted}\b', 10):
            v.fail(f'yuv: failed to switch to yuv={wanted}')
        else:
            ready = True
            v.exercise(survey)
    finally:
        uidemo.emu_ok('stop', name)
    if ready:
        log = (ROOT / 'build/run' / name / 'serial.log').read_bytes().decode(errors='replace')
        said = re.findall(r'gfx-yuv: ([a-z ]+)', log)
        print(f'yuv: the direct path said {sorted(set(said))}, "on" {said.count("on")} times',
              flush=True)
        lost = re.findall(r'^(?:sd: |storaged: (?:removed|card stopped))[^\n]*', log, re.M)
        # A read that a busy host makes overrun the emulated FIFO succeeds at its first retry
        # (doc/emu-gaps/2026-12-19-sd-read-overrun.md): no error of the phone's.
        overruns = [x for x in lost if re.match(r'sd: (clock \d+ -> \d+ Hz after an error|'
                                                r'read \d+\+[12] failed \(-5\), retrying)', x)]
        retried = [x.split()[2] for x in overruns if ' read ' in x]
        if len(set(retried)) == len(retried) <= 5:
            lost = [x for x in lost if x not in overruns]
            if retried:
                print(f'card: {len(retried)} reads overran the emulated FIFO, each read at the first retry')
        if lost and a.only != 'cardloss':
            v.fail(f'card: errors during playback: {lost[:3]}')
        if a.yuv and 'on' not in said:
            v.fail('yuv: the DIF conversion never engaged')
        if a.only != 'modes' and not a.yuv and ('off' not in said or 'on' in said):
            v.fail('rgb: expected the DIF conversion to stay off')
    (ROOT / 'build/run' / name / 'sdcard.img').unlink(missing_ok=True)
    shutil.rmtree(work, ignore_errors=True)
    print(f'{"PASS" if not v.failures else "FAIL"} {a.board}: video-test')
    sys.exit(1 if v.failures else 0)


if __name__ == '__main__':
    main()
