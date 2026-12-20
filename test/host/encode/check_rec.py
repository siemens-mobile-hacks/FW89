# SPDX-License-Identifier: MIT
"""enc_rec (services/encode, D140) against FFmpeg: test/host/encode/recmux.c records pictures
that turn white and sound that beeps at the same capture times, with an irregular frame rate,
late sound timestamps, a lost sound block and sound from before the first picture. FFmpeg must
decode both tracks completely; at every event the white picture and the beep's onset must be
within one frame at 15 frames/s (67 ms) of each other and of the event; the picture times must
be the capture times (a variable frame rate); and the file cut at 60 % (a power cut) must still
decode up to its last complete fragment.

python3 test/host/encode/check_rec.py RECMUX DIR    (needs ffmpeg and ffprobe; exits 77 without)
"""
import json
import shutil
import subprocess
import sys
from pathlib import Path

RATE = 8000
FRAME_S = 1 / 15
DELAY = 1760  # recmux's DELAY: the codec's delay in samples (AACENC_DELAY)


def run(*args):
    return subprocess.run(args, check=True, capture_output=True).stdout


def probe(path):
    return json.loads(run('ffprobe', '-v', 'error', '-show_streams', '-of', 'json', str(path)))


def video_frames(path, strict=True):
    """(pts, mean luma) of every decoded picture."""
    times = json.loads(run('ffprobe', '-v', 'error', '-select_streams', 'v', '-show_entries',
                           'frame=pts_time', '-of', 'json', str(path)))['frames']
    raw = run('ffmpeg', '-v', 'error', *(['-xerror'] if strict else []), '-i', str(path),
              '-map', '0:v', '-fps_mode', 'passthrough', '-vf', 'scale=16:16', '-f', 'rawvideo',
              '-pix_fmt', 'gray', '-')
    lumas = [sum(raw[i:i + 256]) / 256 for i in range(0, len(raw) - 255, 256)]
    return [(float(t['pts_time']), l) for t, l in zip(times, lumas)]


def sound(path, strict=True):
    raw = run('ffmpeg', '-v', 'error', *(['-xerror'] if strict else []), '-i', str(path),
              '-map', '0:a', '-f', 's16le', '-ac', '1', '-ar', str(RATE), '-')
    return [int.from_bytes(raw[i:i + 2], 'little', signed=True) for i in range(0, len(raw), 2)]


def onset(pcm, around):
    start = max(0, int((around - 0.4) * RATE))
    for i in range(start, min(len(pcm), int((around + 0.4) * RATE))):
        if abs(pcm[i]) > 4000:
            return i / RATE
    return None


def check(tool, folder, w, h):
    out = folder / f'rec-{w}x{h}.mp4'
    text = run(tool, str(out), str(w), str(h), '7', str(DELAY)).decode()
    print(text.splitlines()[0])
    events = [float(l.split()[1]) for l in text.splitlines() if l.startswith('event ')]
    streams = probe(out)['streams']
    v = next(s for s in streams if s['codec_type'] == 'video')
    a = next(s for s in streams if s['codec_type'] == 'audio')
    assert (v['codec_name'], v['width'], v['height']) == ('mpeg4', w, h), v
    assert (a['codec_name'], int(a['sample_rate']), a['channels']) == ('aac', RATE, 1), a
    frames = video_frames(out)
    pcm = sound(out)
    steps = sorted({round(frames[i + 1][0] - frames[i][0], 3) for i in range(len(frames) - 1)})
    print(f'  {len(frames)} pictures, steps {steps[0]}..{steps[-1]} s, '
          f'{len(pcm) / RATE:.2f} s of sound')
    assert len(steps) > 3, 'the frame rate should follow the capture times'
    for e in events:
        white = [t for t, l in frames if l > 200]
        flash = min(white, key=lambda t: abs(t - e))
        beep = onset(pcm, e)
        assert beep is not None, f'no beep near {e}'
        print(f'  event {e:.3f}: picture {flash:.3f}, sound {beep:.3f}, '
              f'A/V {1000 * (beep - flash):+.0f} ms')
        assert abs(flash - e) < 0.001, 'the white picture is not at its capture time'
        assert abs(beep - flash) < FRAME_S, 'sound and picture more than a frame apart'
    assert abs(len(pcm) / RATE - frames[-1][0]) < 0.5, 'the sound does not last as long'
    cut = folder / f'rec-{w}x{h}-cut.mp4'
    data = out.read_bytes()
    cut.write_bytes(data[:len(data) * 6 // 10])
    partial = video_frames(cut, strict=False)
    print(f'  cut at 60 %: {len(partial)} of {len(frames)} pictures, '
          f'{len(sound(cut, strict=False)) / RATE:.2f} s of sound')
    assert len(partial) >= len(frames) // 3, 'the cut file lost its complete fragments'


def main():
    if not shutil.which('ffmpeg') or not shutil.which('ffprobe'):
        print('check_rec: ffmpeg missing, skipped')
        sys.exit(77)
    tool, folder = sys.argv[1], Path(sys.argv[2])
    folder.mkdir(parents=True, exist_ok=True)
    for w, h in ((176, 144), (320, 240)):
        check(tool, folder, w, h)
    print('check_rec: PASS')


if __name__ == '__main__':
    main()
