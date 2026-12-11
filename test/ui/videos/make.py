#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Writes the videos of test/ui/video.walk (and test/emu/video_test.py's card) into this
directory, drawn here and encoded with the system's ffmpeg (libx264 and its native H.263 and
AAC encoders): a QCIF H.263 3GP and a 16:9 H.264 MP4, 4 s at 10 frames/s with a key frame every
second and a 440 Hz tone; one H.264 frame of 2560 x 2048 (too large); and the MP4 cut short. Run
it with the venv's Python after changing it; the files are committed.
"""
import subprocess
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
FPS = 10
SECONDS = 4


def frames(w, h, n):
    y, x = np.mgrid[0:h, 0:w]
    base = np.stack([40 + 160 * x / w, 60 + 120 * y / h, 200 - 120 * x / w], -1)
    for i in range(n):
        img = base.copy()
        bx = int((w - w // 6) * i / max(n - 1, 1))
        img[h // 3:2 * h // 3, bx:bx + w // 6] = (250, 240, 60)
        # The second, as blocks along the bottom: one white block per second gone.
        for s in range(i // FPS + 1):
            img[h - h // 8:h - 2, 4 + s * (w // 8):(s + 1) * (w // 8)] = (255, 255, 255)
        yield np.clip(img, 0, 255).astype(np.uint8).tobytes()


def encode(name, w, h, n, vargs, audio=True):
    out = HERE / name
    cmd = ['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{w}x{h}',
           '-r', str(FPS), '-i', '-']
    if audio:
        cmd += ['-f', 'lavfi', '-i', f'sine=frequency=440:sample_rate=16000:duration={SECONDS}',
                '-c:a', 'aac', '-b:a', '32k', '-ac', '1']
    cmd += ['-pix_fmt', 'yuv420p', *vargs, '-map_metadata', '-1', '-fflags', '+bitexact',
            '-flags:v', '+bitexact', '-flags:a', '+bitexact', '-shortest', str(out)]
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE)
    for f in frames(w, h, n):
        p.stdin.write(f)
    p.stdin.close()
    if p.wait():
        raise SystemExit(f'ffmpeg failed on {name}')
    return out


def main():
    n = FPS * SECONDS
    encode('a-qcif.3gp', 176, 144, n, ['-c:v', 'h263', '-g', str(FPS), '-b:v', '96k'])
    mp4 = encode('b-wide.mp4', 320, 180, n, ['-c:v', 'libx264', '-profile:v', 'baseline',
                                             '-g', str(FPS), '-keyint_min', str(FPS),
                                             '-sc_threshold', '0', '-crf', '30', '-threads', '1'])
    encode('c-big.mkv', 2560, 2048, 1, ['-c:v', 'libx264', '-crf', '40', '-threads', '1'],
           audio=False)
    (HERE / 'zz-broken.mp4').write_bytes(mp4.read_bytes()[:600])


if __name__ == '__main__':
    main()
