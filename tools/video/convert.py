#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Convert a video for FW89 with FFmpeg. See doc/video.md for measured tradeoffs."""
import argparse
import subprocess
from pathlib import Path


# Long side, frame rate, alignment, pixel format, encoder options.
PRESETS = {
    'lite': (96, 8, 4, 'rgb555le', ['msvideo1']),
    'phone': (128, 10, 4, 'rgb555le', ['msvideo1']),
    'mpeg4': (160, 25, 2, 'yuv420p', ['mpeg4', '-q:v', '5', '-bf', '0']),
    'h264': (160, 15, 2, 'yuv420p', ['libx264', '-profile:v', 'baseline', '-crf', '24',
                                    '-preset', 'fast', '-sc_threshold', '0']),
    'mjpeg': (160, 25, 2, 'yuv420p', ['mjpeg', '-strict:v', 'unofficial', '-q:v', '9']),
    'msvideo1': (320, 25, 4, 'rgb555le', ['msvideo1']),
}


def convert(source, output, preset, audio=None):
    side, fps, align, pix, codec = PRESETS[preset]
    if audio is None:
        audio = 'ima' if preset == 'lite' else 'aac'
    sound = ['aac', '-b:a', '48k'] if audio == 'aac' else ['adpcm_ima_wav']

    # Use display aspect after autorotation, including non-square source pixels.
    def dimension(ratio):
        return f"'max({align},round(min(1,{ratio})*{side // align})*{align})'"

    scale = f'scale={dimension("dar")}:{dimension("1/dar")}:flags=lanczos'
    filters = f'fps={fps},{scale},setsar=1,format={pix}'
    subprocess.run(['ffmpeg', '-nostdin', '-n', '-hide_banner', '-loglevel', 'error',
                    '-i', str(source.resolve()), '-map', '0:V:0', '-map', '0:a:0?',
                    '-vf', filters, '-threads:v', '1', '-c:v', *codec, '-g', str(fps),
                    '-c:a', *sound, '-ac', '1', '-ar', '32000',
                    '-f', 'matroska', str(output.resolve())], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path, help='new .mkv file')
    parser.add_argument('--preset', choices=PRESETS, default='mpeg4',
                        help='phone uses 128 pixels at 10 fps, lite uses 96 pixels at 8 fps')
    parser.add_argument('--audio', choices=('aac', 'ima'),
                        help='override mono audio (lite uses IMA ADPCM, others use AAC)')
    args = parser.parse_args()
    if args.output.suffix.lower() != '.mkv':
        parser.error('output must end in .mkv')
    if args.output.exists() or args.output.is_symlink():
        parser.error('output already exists')
    try:
        convert(args.source, args.output, args.preset, args.audio)
    except FileNotFoundError:
        parser.exit(1, 'ffmpeg is required on PATH\n')
    except subprocess.CalledProcessError:
        parser.exit(1, 'ffmpeg could not convert the video\n')


if __name__ == '__main__':
    main()
