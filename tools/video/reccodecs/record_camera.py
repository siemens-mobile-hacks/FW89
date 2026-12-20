#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The recorder's frame rate through the real camera path (D140, amendment "recording codecs
compared"): the emulated EL71 with an OV9650 (`siemens-el71+ov9650`) sees a looped clip
(`--camera video:FILE`, played in guest time), and `fw89 camera-record` records it through the
CIF capture, the preview every 4th picture and the encoder, in MP4 (MPEG-4 Part 2 + AAC-LC) and
AVI (Motion JPEG + IMA ADPCM) at 176x144 and 320x240, with micfeed's tone as the microphone.
Prints each recording's frame rate, the recorder's busy share and the handset estimate (3-4
times slower), and the file's bytes a second; FFmpeg decodes every file on the host.
  record_camera.py CLIP [--name N] [--seconds S] [--formats mp4,avi] [--no-build]"""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'test/emu'))

import camera_record_test as crt  # noqa: E402
import files_test  # noqa: E402
import uidemo  # noqa: E402
import video_test as v  # noqa: E402
from flac_dsp_test import run  # noqa: E402
from mic_test import start_mic  # noqa: E402


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('clip', type=Path)
    p.add_argument('--name', default='reccodecs-camera')
    p.add_argument('--seconds', type=int, default=8)
    p.add_argument('--formats', default='mp4,avi')
    p.add_argument('--preview', type=int, default=4)
    p.add_argument('--no-build', action='store_true')
    a = p.parse_args()
    base = os.getenv('FW89_FULLFLASH_EL71')
    if not base or not shutil.which('ffmpeg'):
        return 77
    os.environ['PMB887X_MEMORY_TIMING'] = '1'
    formats = a.formats.split(',')
    work = ROOT / 'build/el71-debug' / a.name
    shutil.rmtree(work, ignore_errors=True)
    (work / 'empty').mkdir(parents=True)
    flash, card = work / 'flash.bin', work / 'card.img'
    if not a.no_build:
        run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', 'el71', '--debug'])
    run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--debug', '--board', 'el71',
         '--base', Path(base).resolve(), '--out', flash])
    v.make_card(card, work / 'empty')
    log = ROOT / 'build/run' / a.name / 'serial.log'
    feed = start_mic(a.name, 'el71+ov9650', flash, work / 'mic.wav', '--sdcard', card, '--wav',
                     '--camera', f'video:{a.clip.resolve()}')
    try:
        if not feed or not uidemo.emu_ok('wait', a.name, '--serial', r'fw89_main: ui -?\d+',
                                         '--timeout', 240):
            raise ValueError('boot failed')
        if not uidemo.emu_ok('wait', a.name, '--serial', r'storaged: mounted /card', '--timeout',
                             60) or not uidemo.boot_screen_gone(a.name):
            raise ValueError('no card')
        for fmt in formats:
            for size in (0, 1):
                if not uidemo.emu_ok('serial', a.name, '--send',
                                     f'fw89 camera-record {a.seconds} {size} camera {a.preview} '
                                     f'{fmt}\r', '--expect', r'camera-record: (PASS|FAIL)',
                                     '--timeout', 300):
                    raise ValueError(f'camera-record {fmt} {size} did not finish')
        text = log.read_text(errors='replace')
    finally:
        uidemo.emu_ok('stop', a.name)
        if feed:
            feed.kill()
    for line in text.splitlines():
        if line.startswith(('record:', 'camera-record:', 'camera:')):
            print(line.strip())
    if 'camera-record: FAIL' in text:
        raise ValueError('a recording failed')
    for m in crt.RECORD.finditer(text):
        fmt = m.group(1)
        w, h, pics, keys, skipped, ms, busy_ms, busy = map(int, m.groups()[1:9])
        size = int(m.group(17))
        fps = pics * 1000 / int(ms)
        hand = [min(15.0, fps * 100 / max(1, busy * k)) if busy * k > 100 else fps for k in (4, 3)]
        print(f'{fmt} {w}x{h}: {fps:.1f} frames/s, busy {busy} %, {busy_ms / max(1, pics):.0f} ms '
              f'a picture; handset (3-4x) {hand[0]:.1f}-{hand[1]:.1f} frames/s; '
              f'{size * 8 / int(ms):.0f} kbit/s with sound')
    out = work / 'card'
    files_test.card_files(log.parent / 'sdcard.img', out)
    for f in sorted((out / 'Videos').glob('VID_*')):
        subprocess.run(['ffmpeg', '-v', 'error', '-xerror', '-i', str(f), '-f', 'null', '-'],
                       check=True, capture_output=True)
        print(f'host: {f.name} decodes, {f.stat().st_size} bytes')
    print('PASS')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError) as e:
        sys.exit(f'FAIL {e}')
