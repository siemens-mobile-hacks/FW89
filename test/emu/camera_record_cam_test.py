#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Video recording (D140) from the emulated camera: `fw89 camera-record SECONDS SIZE camera 8
FORMAT` (the preview every 8th picture, as the Camera) with the OV9650 seeing test/emu/camera_input.py's clip (--camera video:clip, played in
guest time) and tools/emu/micfeed.py's 1 kHz tone as the microphone, at 176x144 and 320x240, in
MP4 (MPEG-4 Part 2, AAC-LC) and AVI (Motion JPEG, IMA ADPCM). On the host each file is decoded
completely and
- every picture is matched with the clip's frames as the recording's geometry shows them (the
  CIF's 1280x960 window at 320x240; 176x144 is its whole height at 11:9, scaled): the best match
  must be within PSNR_MIN dB (Y) and be the frame the picture's own frame-number bits name;
- the matched frames must advance with the pictures' times as the clip does, 15 a second
  (SLOPE_SLACK), none further than SPREAD_MAX frames from that line: the camera's frames and the
  recording's clock agree;
- the colour-bar edges along the bottom must sit where the geometry puts them, within EDGE_PX,
  so 176x144 shows the field of view of 320x240 less only the sides (4:3 to 11:9);
- the sound is micfeed's tone (camera_record_test.host_check) and none was dropped;
- the MP4 at 176x144 has at least MIN_FPS pictures a second by its timestamps: the sensor's
  video timing (15 frames/s, siecamera_video_timing) and the recorder keep up.
Prints the frame rates, the recorder's per-picture split and the handset estimate (the owner:
the real ARM is 3 to 4 times slower).

  test/emu/camera_record_cam_test.py --board el71|e71 [--name N] [--no-build]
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
from flac_dsp_test import ROOT, run
from mic_test import start_mic

SECONDS = 6
PREVIEW = 8  # the Camera's: every 8th picture (D140)
MIN_FPS = {('mp4', 176): 13.5}  # measured 14.7
RUNS = (('mp4', 0), ('mp4', 1), ('avi', 0), ('avi', 1))
DEVICE = {'el71': 'siemens-el71+ov9650', 'e71': 'siemens-e71'}
PSNR_MIN = {'mp4': 26.0, 'avi': 28.0}
SLOPE_SLACK = 0.5  # clip frames a second
SPREAD_MAX = 2.5  # clip frames: one of sampling, one sensor frame (1.2) of latency, measured 2.0
EDGE_PX = 2
SPLIT = re.compile(r'record: per picture ([\d.]+) ms: capture ([\d.]+), convert ([\d.]+), '
                   r'encode ([\d.]+), write ([\d.]+), sound ([\d.]+), preview ([\d.]+), '
                   r'pacing ([\d.]+)')


def preview_ref(img):
    """The 320x240 preview of a clip frame: the sensor's picture, the CIF's 1280x960 window
    (rows 32 on), a quarter in each direction (float RGB)."""
    return ci.box(ci.sensor_yuv(ci.sensor(img))[32:992], 320, 240)


def scaled_ref(prev, w, h):
    """FW89's video picture of a 320x240 preview (platform/camera scaled_pair): 4:3 sizes are the
    centre, others the whole height at w:h, nearest sample."""
    if w * 240 == h * 320:
        return prev[(240 - h) // 2:(240 - h) // 2 + h, (320 - w) // 2:(320 - w) // 2 + w]
    src_w = (w * 240 + h // 2) // h
    x0 = (320 - src_w) // 2
    cols = [x0 + (2 * x + 1) * src_w // (2 * w) for x in range(w)]
    rows = [(2 * y + 1) * 240 // (2 * h) for y in range(h)]
    return prev[rows][:, cols]


def edges_expected(w, h):
    """The bar edges along the bottom in a w x h picture: clip x 20k is preview x 40k."""
    if w * 240 == h * 320:
        return [40 * k - (320 - w) / 2 for k in range(1, 8)]
    src_w = (w * 240 + h // 2) // h
    x0 = (320 - src_w) // 2
    return [(40 * k - x0) * w / src_w for k in range(1, 8)]


def edges_found(frame, h):
    """The strongest luma steps along a row in the bars (clip rows 100-128: the bottom 6 %)."""
    row = ci.luma(frame[int(h * 0.95)])
    step = np.abs(np.diff(row))
    found = []
    for x in np.argsort(step)[::-1]:
        if step[x] < 20 or len(found) == 7:
            break
        if all(abs(x - f) > 4 for f in found):
            found.append(int(x))
    return sorted(f + 0.5 for f in found)


def frame_bits(frame, w, h):
    """The frame number the picture's top cells show (clip cells x 8 + 24b, rows 0-16)."""
    n = 0
    for bit in range(6):
        cx = 16 + 24 * bit  # the cell's centre in clip pels
        px = cx * 2  # preview
        if w * 240 != h * 320:
            src_w = (w * 240 + h // 2) // h
            px = (px - (320 - src_w) // 2) * w / src_w
        else:
            px -= (320 - w) / 2
        y = int((40 - 32) / 4 * h / 240)  # sensor row 40: preview row 2
        n = n << 1 | (ci.luma(frame[max(y, 1), int(px)]) > 128)
    return n


def decode(path, w, h):
    """The pictures (RGB, float) and their times in seconds."""
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', str(path), '-map', '0:v', '-vsync',
                          'passthrough', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'],
                         check=True, capture_output=True).stdout
    frames = np.frombuffer(raw, np.uint8).reshape(-1, h, w, 3).astype(np.float64)
    out = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v', '-show_entries',
                          'frame=pts_time', '-of', 'csv=p=0', str(path)],
                         check=True, capture_output=True, text=True).stdout.split()
    times = [float(t) for t in out if t not in ('', 'N/A')]
    return frames, times


def check_file(path, fmt, w, h, refs):
    crt.host_check(path)
    frames, times = decode(path, w, h)
    if len(frames) != len(times) or len(frames) < 10:
        raise ValueError(f'{path.name}: {len(frames)} pictures, {len(times)} times')
    clip = [scaled_ref(r, w, h) for r in refs]
    matched, worst = [], 99.0
    for i, f in enumerate(frames):
        scores = [ci.psnr(ci.luma(f), ci.luma(c)) for c in clip]
        best = int(np.argmax(scores))
        bits = frame_bits(f, w, h)
        worst = min(worst, scores[best])
        if scores[best] < PSNR_MIN[fmt] or bits != best:
            raise ValueError(f'{path.name} picture {i}: best clip frame {best} at '
                             f'{scores[best]:.1f} dB, its bits say {bits}')
        matched.append(best)
    # The clip's frame numbers, unwrapped, against the pictures' times: 15 a second, and no
    # picture further from that line than the sampling allows (the sensor takes the clip's
    # current frame at each of its own frames, 80 ms apart, and shows it a frame later).
    unwrapped = [matched[0]]
    for m in matched[1:]:
        step = (m - unwrapped[-1]) % ci.CLIP_FRAMES
        unwrapped.append(unwrapped[-1] + step)
    slope, icept = np.polyfit(times, unwrapped, 1)
    spread = np.ptp(np.array(unwrapped) - np.array(times) * ci.CLIP_FPS)
    if abs(slope - ci.CLIP_FPS) > SLOPE_SLACK or spread > SPREAD_MAX:
        raise ValueError(f'{path.name}: clip frames advance {slope:.2f} a second (want '
                         f'{ci.CLIP_FPS}), spread {spread:.2f} frames')
    edges = edges_found(frames[len(frames) // 2], h)
    want = edges_expected(w, h)
    if len(edges) != 7 or max(abs(a - b) for a, b in zip(edges, want)) > EDGE_PX:
        raise ValueError(f'{path.name}: bar edges at {edges}, expected {[round(x, 1) for x in want]}')
    fps = (len(frames) - 1) / (times[-1] - times[0])
    ssim = np.mean([ci.ssim(ci.luma(f), ci.luma(clip[m])) for f, m in zip(frames, matched)])
    print(f'camera {path.name} {w}x{h}: {len(frames)} pictures, {fps:.1f} frames/s, clip frames '
          f'{matched[0]}..{matched[-1]} at {slope:.2f} a second (spread {spread:.2f}), Y PSNR worst {worst:.1f} '
          f'dB, SSIM mean {ssim:.3f}, bar edges {edges[0]:.1f}..{edges[-1]:.1f} '
          f'(want {want[0]:.1f}..{want[-1]:.1f})')
    return fps


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', default='el71', choices=sorted(DEVICE))
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--name', default='camera-record-cam')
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
    clip = ci.write(work / 'input')['clip']
    log = ROOT / 'build/run' / a.name / 'serial.log'
    feed = start_mic(a.name, a.board, flash, work / 'mic.wav', '--sdcard', card, '--wav',
                     '--device', DEVICE[a.board], '--camera', f'video:{clip}')
    try:
        if not feed or not uidemo.emu_ok('wait', a.name, '--serial', r'fw89_main: ui -?\d+',
                                         '--timeout', 240):
            raise ValueError('boot failed')
        if not uidemo.emu_ok('wait', a.name, '--serial', r'storaged: mounted /card', '--timeout',
                             60) or not uidemo.boot_screen_gone(a.name):
            raise ValueError('no card')
        for fmt, size in RUNS:
            if not uidemo.emu_ok('serial', a.name, '--send',
                                 f'fw89 camera-record {SECONDS} {size} camera {PREVIEW} {fmt}\r',
                                 '--expect', r'camera-record: (PASS|FAIL)', '--timeout', 180):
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
    for m, split in zip(crt.RECORD.finditer(text), SPLIT.finditer(text)):
        fmt, w, h = m.group(1), int(m.group(2)), int(m.group(3))
        pics, ms, busy, sound, dropped = (int(m.group(i)) for i in (4, 7, 9, 10, 14))
        fps = pics * 1000 / ms
        per, cap, conv, enc, wr, snd, prev, pace = map(float, split.groups())
        # The handset: the ARM's work 3-4 times longer; the capture wait is the sensor's (66.5 ms
        # frames at the video timing) and stays, but the work hides less of it.
        arm = per - cap - pace
        hand = [1000 / max(arm * k, 66.5) for k in (4, 3)]
        print(f'{fmt} {w}x{h}: {fps:.1f} frames/s, {per:.1f} ms a picture (capture wait {cap}, '
              f'convert {conv}, encode {enc}, write {wr}, sound {snd}, preview {prev}, pacing '
              f'{pace}), busy {busy} %; handset (3-4x) about {hand[0]:.1f}-{hand[1]:.1f} frames/s')
        if sound or dropped:
            raise ValueError(f'{fmt} {w}x{h}: sound {sound}, dropped {dropped}')
    refs = [preview_ref(ci.clip_frame(n)) for n in range(ci.CLIP_FRAMES)]
    out = work / 'card'
    files_test.card_files(log.parent / 'sdcard.img', out)
    index = {}
    for fmt, size in RUNS:
        index[fmt] = index.get(fmt, 0) + 1
        w, h = (176, 144) if size == 0 else (320, 240)
        fps = check_file(out / 'Videos' / f'VID_{index[fmt]:04d}.{fmt}', fmt, w, h, refs)
        if fps < MIN_FPS.get((fmt, w), 0):
            raise ValueError(f'{fmt} {w}x{h}: {fps:.1f} frames/s, want {MIN_FPS[(fmt, w)]}')
    shutil.rmtree(work, ignore_errors=True)
    print('PASS')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as e:
        sys.exit(f'FAIL {e}')
