# SPDX-License-Identifier: MIT
"""enc_h264 (services/encode, minih264e) against FFmpeg: a panning test scene made by the host's
ffmpeg is coded by test/host/encode/m4venc.c --h264 and muxed with enc_mp4 (avc1). ffprobe must
see Constrained Baseline at the right size and rate, FFmpeg must decode every frame without an
error, and the pictures must stay close to the source (no drift between key frames).

python3 test/host/encode/check_h264.py M4VENC DIR    (needs ffmpeg, ffprobe; exits 77 without)
"""
import json
import shutil
import subprocess
import sys
from pathlib import Path

FPS, SECONDS = 15, 3
FRAMES = FPS * SECONDS


def run(*args):
    return subprocess.run([str(a) for a in args], check=True, capture_output=True)


def psnr_y(a, b, w, h):
    n = w * h * 3 // 2
    x, y = Path(a).read_bytes(), Path(b).read_bytes()
    assert len(x) == len(y), (len(x), len(y))
    total, count = 0, 0
    for f in range(len(x) // n):
        xa, ya = x[f * n:f * n + w * h], y[f * n:f * n + w * h]
        total += sum((p - q) ** 2 for p, q in zip(xa, ya))
        count += w * h
    import math
    return 10 * math.log10(255 ** 2 / max(total / count, 1e-9))


def main():
    if not shutil.which('ffmpeg') or not shutil.which('ffprobe'):
        print('skipped: no ffmpeg')
        return 77
    tool, out = Path(sys.argv[1]), Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    for w, h in ((176, 144), (320, 240)):
        src, mp4, dec = out / f'src{w}.yuv', out / f'h264-{w}.mp4', out / f'dec{w}.yuv'
        run('ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-i',
            f'testsrc2=size={2 * w}x{2 * h}:rate={FPS}', '-frames:v', FRAMES, '-vf',
            f'crop={w}:{h}:3*n:n,format=yuv420p', '-f', 'rawvideo', src)
        run(tool, '--h264=10', src, w, h, FPS, FRAMES, 28, FPS, mp4, out / 'unused.yuv')
        info = json.loads(run('ffprobe', '-v', 'error', '-count_frames', '-show_streams', '-of',
                              'json', mp4).stdout)['streams'][0]
        assert info['codec_name'] == 'h264' and info['profile'] == 'Constrained Baseline', info
        assert (info['width'], info['height']) == (w, h), info
        assert int(info['nb_read_frames']) == FRAMES and info['r_frame_rate'] == f'{FPS}/1', info
        r = subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', str(mp4), '-f', 'rawvideo',
                            '-pix_fmt', 'yuv420p', str(dec)], capture_output=True, text=True)
        assert r.returncode == 0 and not r.stderr.strip(), r.stderr
        db = psnr_y(src, dec, w, h)
        print(f'{w}x{h}: {mp4.stat().st_size} bytes, Y PSNR {db:.1f} dB')
        assert db > 30, db
    print('PASS')
    return 0


if __name__ == '__main__':
    sys.exit(main())
