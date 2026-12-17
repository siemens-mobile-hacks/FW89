#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate FW89 DSP profiling clips under an SD card root.
Requires FFmpeg with the libmp3lame encoder.

    python3 tools/dsp_profile_media.py --out tmp/profile-card

Each pair uses the same 997 Hz tone. The 16 kHz clips are mono and the
44.1 kHz clips are stereo. All four MP4s share one MPEG-4 video stream.
"""

import argparse
import subprocess
import tempfile
from pathlib import Path


def ffmpeg(dest, *args, force=False):
    subprocess.run([
        'ffmpeg', '-nostdin', '-hide_banner', '-loglevel', 'error', '-y' if force else '-n',
        *args, '-fflags', '+bitexact', str(dest),
    ], check=True)


def generate(root, force):
    clips = []
    for rate, channels, bitrate in [(16000, 1, '48k'), (44100, 2, '128k')]:
        for prefix, encoder, ext in [('a', 'aac', 'aac'), ('m', 'libmp3lame', 'mp3')]:
            name = f'{prefix}{rate // 1000}'
            video = root / 'Videos' / 'dsp' / f'{name}.mp4'
            audio = root / 'Audio' / 'dsp' / f'{name}.{ext}'
            clips.append((video, audio, rate, channels, bitrate, encoder))

    jpeg = root / 'Videos' / 'dsp' / 'work.jpg'
    if jpeg.is_symlink() or (jpeg.exists() and not (force and jpeg.is_file())):
        raise FileExistsError(f'refusing to overwrite {jpeg}')
    for video, audio, *_ in clips:
        for path in (video, audio):
            if path.is_symlink() or (path.exists() and not (force and path.is_file())):
                raise FileExistsError(f'refusing to overwrite {path}')

    with tempfile.TemporaryDirectory() as tmp:
        # A moving crop adds frame-wide motion to the animated test pattern.
        picture = Path(tmp) / 'picture.mp4'
        pattern = ("testsrc2=size=480x360:rate=25:duration=12,"
                   "crop=320:240:'abs(mod(n*11,320)-160)':'abs(mod(n*7,240)-120)'")
        ffmpeg(picture, '-f', 'lavfi', '-i', pattern, '-c:v', 'mpeg4', '-pix_fmt', 'yuv420p',
               '-threads:v', '1', '-flags:v', '+bitexact', '-bf', '0', '-g', '12', '-q:v', '5')

        jpeg.parent.mkdir(parents=True, exist_ok=True)
        ffmpeg(jpeg, '-i', str(picture), '-frames:v', '1', '-threads:v', '1',
               '-flags:v', '+bitexact', '-q:v', '3', force=force)
        print(jpeg)
        for video, audio, rate, channels, bitrate, encoder in clips:
            video.parent.mkdir(parents=True, exist_ok=True)
            audio.parent.mkdir(parents=True, exist_ok=True)
            tone = f'sine=frequency=997:sample_rate={rate}:duration='
            opts = ['-c:a', encoder, '-ac', str(channels), '-b:a', bitrate,
                    '-threads:a', '1', '-flags:a', '+bitexact']
            ffmpeg(video, '-i', str(picture), '-f', 'lavfi', '-i', tone + '12',
                   '-c:v', 'copy', *opts, '-movflags', '+faststart', force=force)
            ffmpeg(audio, '-f', 'lavfi', '-i', tone + '3', *opts, force=force)
            print(video)
            print(audio)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--out', type=Path, required=True, metavar='DIR', help='SD card root')
    parser.add_argument('--force', action='store_true', help='replace existing fixture files')
    args = parser.parse_args()
    try:
        generate(args.out, args.force)
    except (OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'{parser.prog}: {error}\n')


if __name__ == '__main__':
    main()
