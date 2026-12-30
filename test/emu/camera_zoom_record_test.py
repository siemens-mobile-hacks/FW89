#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The zoom during a video recording (doc/video-recording.md, "Zoom") from the emulated camera
seeing test/emu/camera_input.py's mosaic clip, with tools/emu/micfeed.py's tone as the microphone:
the Camera records while its keys zoom, a held key too, and a second time from the zoom left; then
`fw89 camera-record` in both formats at 176x144 and 320x240 stays at 1x, goes through all steps up
and down again and stays at 1x. On the host every file is decoded completely and
- every picture has the size of the file and matches the clip at one zoom step, each of its
  BANDS bands at the same one: none is torn;
- in order the pictures show the steps set, each at most LATE_MAX pictures after it was set (one
  replaced sooner, while the card held the recorder up, may be missing), and the app's go
  up and down as its keys do;
- the clip's frames advance with the pictures' times across the steps, none further than SPREAD_MAX
  frames from that line;
- the sound is the tone (the emulated S75 has no microphone: silence), as long as the pictures
  (SOUND_SLACK), and none was dropped.
Prints the pictures a second before, during and after the steps, and the longest time between two
pictures in each part.

  test/emu/camera_zoom_record_test.py --board el71|e71|s75 [--name N] [--no-build]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np

import camera_input as ci
import camera_record_test as crt
import files_test
import uidemo
import video_test as v
from camera_record_cam_test import decode
from flac_dsp_test import ROOT, run
from mic_test import start_mic

SECONDS = 21
STILL = 6  # parts of 0.875 s at 1x before and after
ZOOMS = '0' * STILL + '123456543210' + '0' * STILL
RUNS = (('mp4', 0), ('mp4', 1), ('avi', 0), ('avi', 1))
SIZES = [(176, 144), (320, 240)]
CROPS = [1280, 1120, 960, 800, 640, 480, 320]  # the field's width at each step
# The S75's software zoom rounds to even pixels of the bridge's 320x240: up to 2 pixels at 4x.
PSNR_MIN = {'el71': 23.0, 'e71': 23.0, 's75': 20.0, 'c81': 20.0}
BANDS = 4
LATE_MAX = 2  # the frame that waits and the one the camera is writing
SPREAD_MAX = 3.0  # clip frames
SOUND_SLACK = 0.25  # s


def reference(window, w, h, crop):
    """A sensor window as a w x h picture at a zoom, at half size (float32 RGB)."""
    scale = window.shape[1] / 1280
    ch, cw = crop * 3 / 4 * scale, crop * 3 / 4 * scale * w / h
    ys = (window.shape[0] - ch) / 2 + (np.arange(h) + 0.5) * ch / h - 0.5
    xs = (window.shape[1] - cw) / 2 + (np.arange(w) + 0.5) * cw / w - 0.5
    y0, x0 = np.floor(ys).astype(int), np.floor(xs).astype(int)
    ty, tx = (ys - y0)[:, None, None], (xs - x0)[None, :, None]
    y0, y1 = (np.clip(y0 + d, 0, window.shape[0] - 1) for d in (0, 1))
    x0, x1 = (np.clip(x0 + d, 0, window.shape[1] - 1) for d in (0, 1))
    top = window[y0][:, x0] * (1 - tx) + window[y0][:, x1] * tx
    bottom = window[y1][:, x0] * (1 - tx) + window[y1][:, x1] * tx
    return ci.box(top * (1 - ty) + bottom * ty, w // 2, h // 2).astype(np.float32)


def sensor_windows(board):
    """The 1280x960 window of each clip frame, on the S75 as its bridge gives it: 320x240."""
    out = []
    for n in range(ci.CLIP_FRAMES):
        window = ci.sensor_yuv(ci.sensor(ci.mosaic_frame(n)))[32:992].astype(np.float32)
        out.append(ci.box(window, 320, 240) if board in ('s75', 'c81') else window)
    return out


class Matcher:
    """The zoom step and clip frame a picture shows, the step of each band, and the worst band's
    PSNR against that clip frame and against the nearest of it and its neighbours."""

    def __init__(self, w, h, windows):
        self.size = w, h
        self.refs = np.stack([reference(window, w, h, crop)
                              for crop in CROPS for window in windows])

    def match(self, frame):
        w, h = self.size
        err = (self.refs - ci.box(frame, w // 2, h // 2).astype(np.float32)) ** 2
        parts = [band.mean((1, 2, 3)) for band in np.array_split(err, BANDS, axis=1)]
        best = int(np.argmin(sum(parts)))
        steps = [int(np.argmin(p)) // ci.CLIP_FRAMES for p in parts]
        step, n = divmod(best, ci.CLIP_FRAMES)
        # A band may show the clip's frame before or after: the sensor's read-out crosses its change.
        near = [step * ci.CLIP_FRAMES + (n + d) % ci.CLIP_FRAMES for d in (0, -1, 1)]
        whole = max(p[best] for p in parts)
        mixed = max(min(p[i] for i in near) for p in parts)
        return step, n, steps, [10 * np.log10(255 ** 2 / max(e, 1e-9)) for e in (whole, mixed)]


def sound(path):
    """Its length in seconds and its strongest frequency; every packet of both tracks decodes."""
    subprocess.run(['ffmpeg', '-v', 'error', '-xerror', '-i', str(path), '-f', 'null', '-'],
                   check=True, capture_output=True)
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', str(path), '-map', '0:a', '-f', 's16le',
                          '-ac', '1', '-ar', '16000', '-'], check=True, capture_output=True).stdout
    pcm = np.frombuffer(raw, '<i2').astype(np.float32)
    spectrum = np.abs(np.fft.rfft(pcm * np.hanning(len(pcm))))
    return len(pcm) / 16000, int(np.argmax(spectrum[1:]) + 1) * 16000 / len(pcm)


def longest(path, times):
    """The longest any picture lasts: the last may, when a slow card held up those after it. An AVI
    repeats a picture with empty chunks, so its last one lasts until the track's end."""
    avi = path.suffix == '.avi'
    out = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v', '-show_entries',
                          'stream=duration' if avi else 'packet=duration_time', '-of', 'csv=p=0',
                          str(path)], check=True, capture_output=True, text=True).stdout.split()
    last = float(out[-1].strip(','))
    return max(max(np.diff(times)), last - times[-1] if avi else last)


def check_file(path, matcher, board):
    """The zoom step of each picture and the pictures' times."""
    w, h = matcher.size
    frames, times = decode(path, w, h)
    if len(frames) != len(times) or len(frames) < 10:
        raise ValueError(f'{path.name}: {len(frames)} pictures, {len(times)} times')
    steps, clip, lowest, crossed = [], [], 99.0, 0
    for i, frame in enumerate(frames):
        step, n, bands, (whole, db) = matcher.match(frame)
        crossed += whole < PSNR_MIN[board] <= db
        if db < PSNR_MIN[board] or bands != [step] * BANDS:
            raise ValueError(f'{path.name} picture {i} at {times[i]:.2f} s: step {step}, its bands '
                             f'{bands}, {db:.1f} dB')
        lowest = min(lowest, db)
        steps.append(step)
        clip.append(n if not clip else clip[-1] + (n - clip[-1]) % ci.CLIP_FRAMES)
    if any(b <= a for a, b in zip(times, times[1:])):
        raise ValueError(f'{path.name}: the times do not advance')
    off = np.array(clip) - np.array(times) * ci.CLIP_FPS
    if np.ptp(off) > SPREAD_MAX:
        raise ValueError(f'{path.name}: clip frames {np.ptp(off):.2f} off the pictures\' times')
    length, hz = sound(path)
    # The emulated S75 has no microphone (doc/emu-gaps/2026-12-06-microphone-input-silent.md).
    if (board not in ('s75', 'c81') and abs(hz - 1000) > 30) or \
            not -SOUND_SLACK < length - times[-1] < SOUND_SLACK + longest(path, times):
        raise ValueError(f'{path.name}: {length:.2f} s of sound at {hz:.0f} Hz, pictures to '
                         f'{times[-1]:.2f} s')
    print(f'zoom {path.name} {w}x{h}: {len(frames)} pictures in {times[-1]:.2f} s, sound '
          f'{length:.2f} s, clip spread {np.ptp(off):.2f} frames, worst {lowest:.1f} dB, '
          f'{crossed} across two clip frames')
    return steps, times


def rates(name, times, first, last):
    """Pictures a second and the longest interval before, during and after pictures first to last."""
    text = []
    for what, a, b in (('before', 0, first), ('during', first, last), ('after', last,
                                                                    len(times) - 1)):
        gaps = np.diff(times[a:b + 1])
        text.append(f'{what} {1 / gaps.mean():.1f} (longest {gaps.max() * 1000:.0f} ms)')
    print(f'zoom {name} pictures a second: ' + ', '.join(text))


def check_steps(name, steps, times, line, taken):
    """The pictures of a camera-record against the steps it printed; an AVI lacks those of the
    pictures taken that fell into one 15th of a second with another."""
    plan = [(int(m[0]), int(m[1])) for m in re.findall(r'(\d)@(\d+)', line)]
    if ''.join(str(z) for z, _ in plan) != ZOOMS:
        raise ValueError(f'{name}: steps {plan}')
    lost = taken - len(steps)
    wanted = [[z for z, at in plan if at <= i][-1] for i in range(taken)]
    late = [i for i in range(len(steps))
            if steps[i] not in wanted[max(0, i - LATE_MAX):i + 1 + lost]]
    kept = {z for z in range(len(CROPS)) if wanted.count(z) > LATE_MAX + lost}
    if lost < 0 or late or not kept <= set(steps):
        raise ValueError(f'{name}: steps {steps}, wanted {wanted}')
    rates(name, times, plan[STILL][1], plan[-STILL][1])


def check_keys(steps):
    """The app's first recording: up twice, up held to the end, down held to 1x, up to 1.6x."""
    runs = [s for i, s in enumerate(steps) if not i or s != steps[i - 1]]
    turns = [runs[0]] + [b for a, b, c in zip(runs, runs[1:], runs[2:]) if (b - a) * (c - b) < 0] \
        + [runs[-1]]
    print(f'zoom keys: steps {runs}')
    if turns != [0, 6, 0, 3]:
        raise ValueError(f'the keys gave the steps {runs}')


APP_RECORDING = r'camera: recording /card/Videos/(VID_\d{8}_\d{6}(?:-[1-9]\d*)?\.mp4) ended'

KEYS = [
    'cfg noanim=1 hold=1', 'expect home', 'key center', 'key 4', 'expect camera/viewfinder',
    'log camera: viewfinder ready', 'key right', 'sleep 1', 'key center', 'sleep 2', 'key up',
    'key up', 'sleep 1', 'key up:3000', 'sleep 1', 'key up', 'key down:4000', 'sleep 1', 'key down',
    'key up', 'key up', 'key up', 'key 2', 'key left', 'sleep 2', 'key center',
    f'log {APP_RECORDING}', 'await camera/viewfinder+toast', 'key center',
    'sleep 3', 'key center', f'log {APP_RECORDING}',
    'await camera/viewfinder+toast', 'key soft_right', 'expect menu', 'key soft_right',
    'expect home']


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', default='el71', choices=['el71', 'e71', 's75', 'c81'])
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--name', default='camera-zoom-record')
    a = p.parse_args()
    base = os.getenv(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base or not shutil.which('ffmpeg'):
        return 77
    os.environ['PMB887X_MEMORY_TIMING'] = '1'
    work = ROOT / f'build/{a.board}' / Path(a.name).name
    shutil.rmtree(work, ignore_errors=True)
    (work / 'empty').mkdir(parents=True)
    flash, card = work / 'flash.bin', work / 'card.img'
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board])
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board,
         '--base', Path(base).resolve(), '--out', flash])
    v.make_card(card, work / 'empty')
    clip = ci.write(work / 'input')['mosaic']
    walk = work / 'camera-zoom.walk'
    walk.write_text('\n'.join(KEYS) + '\n')
    log = ROOT / 'build/run' / a.name / 'serial.log'
    failures = []
    feed = start_mic(a.name, a.board, flash, work / 'mic.wav', '--sdcard', card, '--wav',
                     '--camera', f'video:{clip}')
    try:
        if not feed or not uidemo.emu_ok('wait', a.name, '--serial', r'fw89_main: ui -?\d+',
                                         '--timeout', 240):
            raise ValueError('boot failed')
        if not uidemo.emu_ok('wait', a.name, '--serial', r'storaged: mounted /card', '--timeout',
                             60) or not uidemo.boot_screen_gone(a.name):
            raise ValueError('no card')
        uidemo.walk(uidemo.Phone(a.name, a.board), argparse.Namespace(
            board=a.board, keys_only=True, update_goldens=False), log.parent, failures, walk)
        for fmt, size in RUNS:
            if not uidemo.emu_ok('serial', a.name, '--send',
                                 f'fw89 camera-record {SECONDS} {size} camera 2 {fmt} {ZOOMS}\r',
                                 '--expect', r'camera-record: (PASS|FAIL)', '--timeout', 300):
                raise ValueError(f'camera-record {fmt} {size} did not finish')
        text = log.read_text(errors='replace')
    finally:
        uidemo.emu_ok('stop', a.name)
        if feed:
            feed.kill()
    for line in text.splitlines():
        if line.startswith(('record:', 'camera-record:', 'camera: sensor')):
            print(line.strip())
    if 'camera-record: FAIL' in text or text.count('camera-record: PASS') != len(RUNS):
        raise ValueError('a recording failed')
    if failures:
        raise ValueError('; '.join(failures))
    taken = [int(m.group(4)) for m in crt.RECORD.finditer(text)][2:]
    for m in crt.RECORD.finditer(text):
        if int(m.group(10)) or int(m.group(14)):
            raise ValueError(f'{m.group(1)} {m.group(2)}x{m.group(3)}: sound {m.group(10)}, '
                             f'{m.group(14)} blocks dropped')
    out = work / 'card'
    files_test.card_files(log.parent / 'sdcard.img', out)
    videos = out / 'Videos'
    windows = sensor_windows(a.board)
    matchers = [Matcher(w, h, windows) for w, h in SIZES]
    lines = re.findall(r'camera-record: zoom (.*)', text)
    app = re.findall(APP_RECORDING, text)
    if len(app) != 2 or app[0] == app[1]:
        raise ValueError(f'expected two distinct Camera recordings, got {app}')
    index, errors = {}, []  # The debug command numbers its own recordings.

    def check(name, matcher, then):
        try:
            steps, times = check_file(videos / name, matcher, a.board)
            then(steps, times)
        except (ValueError, OSError) as e:
            errors.append(str(e))

    def kept(steps, _):
        if set(steps) != {3}:
            raise ValueError(f'the next recording is at steps {steps}, not where the last ended')

    check(app[0], matchers[0], lambda s, _: check_keys(s))
    check(app[1], matchers[0], kept)
    for (fmt, size), line, count in zip(RUNS, lines, taken, strict=True):
        index[fmt] = index.get(fmt, 0) + 1
        name = f'VID_{index[fmt]:04d}.{fmt}'
        check(name, matchers[size],
              lambda s, t, n=name, li=line, c=count: check_steps(n, s, t, li, c))
    for e in errors:
        print(f'FAIL {e}')
    if errors:
        return 1
    (log.parent / 'sdcard.img').unlink(missing_ok=True)
    shutil.rmtree(work, ignore_errors=True)
    print('PASS')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as e:
        sys.exit(f'FAIL {e}')
