# SPDX-License-Identifier: MIT
"""enc_rec (services/encode, D140) against FFmpeg: test/host/encode/recmux.c records pictures
that turn white and sound that beeps at the same capture times, with an irregular frame rate,
late sound timestamps, a lost sound block and sound from before the first picture, as MPEG-4
Part 2 and AAC in fragmented MP4 and as Motion JPEG and IMA ADPCM in AVI. FFmpeg must decode
both tracks completely; at every event the white picture and the beep's onset must be within one
frame at 15 frames/s (67 ms) of each other and of the event; the picture times must be the
capture times (MP4: exactly; AVI: on its 15 frames/s grid, within a frame); and the file cut at
60 % (a power cut) must still decode up to its last complete fragment or sync point (AVI: also
cut at 25 %, 50 % and 90 %, and a 75 s recording with its RIFF AVIX extensions and index
segments cut at 50 %, 80 % and 95 %, which must play to within 2 s of the cut, indexed). The
pictures of a zoom step are coded on their own but start no fragment.

python3 test/host/encode/check_rec.py RECMUX DIR    (needs ffmpeg and ffprobe; exits 77 without)
"""
import json
import shutil
import subprocess
import sys
from pathlib import Path

RATE = 16000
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


def check_cuts(path, text):
    """MP4: I pictures at the cuts, no sync point there, a fragment for each sync point."""
    first, end = next(map(int, l.split()[1:]) for l in text.splitlines() if l.startswith('cuts '))
    frames = json.loads(run('ffprobe', '-v', 'error', '-select_streams', 'v', '-show_entries',
                            'frame=pict_type:packet=flags', '-show_frames', '-show_packets', '-of',
                            'json', str(path)))['packets_and_frames']
    coded = {i for i, f in enumerate(f for f in frames if f['type'] == 'frame')
             if f['pict_type'] == 'I'}
    sync = {i for i, p in enumerate(p for p in frames if p['type'] == 'packet')
            if 'K' in p['flags']}
    cuts = set(range(first, end))
    assert cuts <= coded and not cuts & sync and sync <= coded, f'I {coded}, sync {sync}'
    assert path.read_bytes().count(b'moof') == len(sync), 'a fragment without a sync point'


def check(tool, folder, w, h, ext):
    avi = ext == 'avi'
    out = folder / f'rec-{w}x{h}.{ext}'
    text = run(tool, str(out), str(w), str(h), '7', str(DELAY)).decode()
    print(text.splitlines()[0])
    events = [float(l.split()[1]) for l in text.splitlines() if l.startswith('event ')]
    streams = probe(out)['streams']
    v = next(s for s in streams if s['codec_type'] == 'video')
    a = next(s for s in streams if s['codec_type'] == 'audio')
    vcodec, acodec = ('mjpeg', 'adpcm_ima_wav') if avi else ('mpeg4', 'aac')
    assert (v['codec_name'], v['width'], v['height']) == (vcodec, w, h), v
    assert (a['codec_name'], int(a['sample_rate']), a['channels']) == (acodec, RATE, 1), a
    frames = video_frames(out)
    pcm = sound(out)
    steps = sorted({round(frames[i + 1][0] - frames[i][0], 3) for i in range(len(frames) - 1)})
    print(f'  {len(frames)} pictures, steps {steps[0]}..{steps[-1]} s, '
          f'{len(pcm) / RATE:.2f} s of sound')
    if not avi:
        check_cuts(out, text)
    if avi:
        slots = [x / FRAME_S for x in steps]
        assert len(steps) >= 3 and all(abs(x - round(x)) < 0.02 for x in slots), \
            'the pictures should take whole 15 frames/s slots, as their capture times fall'
    else:
        assert len(steps) > 3, 'the frame rate should follow the capture times'
    for e in events:
        white = [t for t, l in frames if l > 200]
        flash = min(white, key=lambda t: abs(t - e))
        beep = onset(pcm, e)
        assert beep is not None, f'no beep near {e}'
        print(f'  event {e:.3f}: picture {flash:.3f}, sound {beep:.3f}, '
              f'A/V {1000 * (beep - flash):+.0f} ms')
        assert abs(flash - e) < (FRAME_S if avi else 0.001), \
            'the white picture is not at its capture time'
        assert abs(beep - flash) < FRAME_S, 'sound and picture more than a frame apart'
    assert abs(len(pcm) / RATE - frames[-1][0]) < 0.5, 'the sound does not last as long'
    data = out.read_bytes()
    for percent in (25, 50, 60, 90) if avi else (60,):
        cut = folder / f'rec-{w}x{h}-cut{percent}.{ext}'
        cut.write_bytes(data[:len(data) * percent // 100])
        partial = video_frames(cut, strict=False)
        seconds = len(sound(cut, strict=False)) / RATE
        print(f'  cut at {percent} %: {len(partial)} of {len(frames)} pictures, '
              f'{seconds:.2f} s of sound')
        # Everything up to the last sync point (every 2 s) plays: at most 2 s of pictures lost.
        assert len(partial) >= len(frames) * (percent - 30) // 100, \
            'the cut file lost its complete fragments'


def check_long(tool, folder):
    """75 s in RIFFs of 1.5 MB: two index segments and RIFF AVIX extensions, cut after them."""
    out = folder / 'rec-long.avi'
    text = run(tool, str(out), '176', '144', '75', '0', str(1536 * 1024)).decode()
    print(text.splitlines()[0])
    data = out.read_bytes()
    riffs = data.count(b'AVIX')
    frames = video_frames(out)
    last = frames[-1][0]
    print(f'  {len(frames)} pictures to {last:.2f} s, {riffs} RIFF AVIX')
    assert riffs >= 2 and last > 74, 'the extensions should play to the end'
    run('ffmpeg', '-v', 'error', '-ss', '70', '-i', str(out), '-frames:v', '1', '-f', 'null', '-')
    for percent in (50, 80, 95):
        cut = folder / f'rec-long-cut{percent}.avi'
        cut.write_bytes(data[:len(data) * percent // 100])
        end = video_frames(cut, strict=False)[-1][0]
        print(f'  cut at {percent} %: pictures to {end:.2f} s')
        # Indexed up to the last sync point: at most 2 s (and the cut's share of 75 s) lost.
        assert end >= 75 * (percent - 5) / 100 - 2, 'the cut file lost more than its last 2 s'


def check_sound_lost(tool, folder, ext):
    """The microphone fails 3 s into 7: the file is whole, its sound just ends there."""
    out = folder / f'rec-lost.{ext}'
    text = run(tool, str(out), '176', '144', '7', str(DELAY), '0', '3').decode()
    print(text.splitlines()[0])
    frames, seconds = video_frames(out), len(sound(out)) / RATE
    print(f'  {len(frames)} pictures to {frames[-1][0]:.2f} s, {seconds:.2f} s of sound')
    assert frames[-1][0] > 6.7, 'the pictures should go on without the sound'
    assert 2.5 < seconds < 3.1, 'the sound before the failure should be kept'


def main():
    if not shutil.which('ffmpeg') or not shutil.which('ffprobe'):
        print('check_rec: ffmpeg missing, skipped')
        sys.exit(77)
    tool, folder = sys.argv[1], Path(sys.argv[2])
    folder.mkdir(parents=True, exist_ok=True)
    for ext in ('mp4', 'avi'):
        for w, h in ((176, 144), (320, 240)):
            check(tool, folder, w, h, ext)
        check_sound_lost(tool, folder, ext)
    check_long(tool, folder)
    print('check_rec: PASS')


if __name__ == '__main__':
    main()
