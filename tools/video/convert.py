#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Convert a video for FW89 with FFmpeg. See doc/video.md for measured tradeoffs."""
import argparse
import subprocess
from pathlib import Path


# Long side, frame rate, alignment, pixel format, encoder options.
PRESETS = {
    'el71-h264': (320, 12, 4, 'yuv420p', ['libx264', '-profile:v', 'baseline', '-crf', '22',
                                         '-preset', 'fast', '-tune', 'fastdecode',
                                         '-x264-params', 'ref=1:partitions=none:subme=0:scenecut=0']),
    'el71-hq': (320, 25, 4, 'yuv420p', ['h263p', '-q:v', '4', '-bf', '0', '-mbd', 'rd',
                                      '-trellis', '1', '-cmp', 'satd', '-subcmp', 'satd',
                                      '-dia_size', '2']),
    'el71-fast': (320, 25, 4, 'rgb555le', ['msvideo1']),
    'el71': (320, 8, 4, 'rgb555le', ['msvideo1']),
    'lite': (96, 8, 4, 'rgb555le', ['msvideo1']),
    'phone': (128, 10, 4, 'rgb555le', ['msvideo1']),
    'mpeg4': (160, 25, 2, 'yuv420p', ['mpeg4', '-q:v', '5', '-bf', '0']),
    'h264': (160, 15, 2, 'yuv420p', ['libx264', '-profile:v', 'baseline', '-crf', '24',
                                    '-preset', 'fast', '-sc_threshold', '0']),
    'mjpeg': (160, 25, 2, 'yuv420p', ['mjpeg', '-strict:v', 'unofficial', '-q:v', '9']),
    'msvideo1': (320, 25, 4, 'rgb555le', ['msvideo1']),
}

PANEL_PRESETS = ('el71-hq', 'el71-h264', 'el71-fast')


def convert(source, output, preset, audio=None, fps=None, no_rotate=False, no_pad=False,
            h263_q=None, scale_filter='lanczos'):
    side, default_fps, align, pix, codec = PRESETS[preset]
    if h263_q is not None:
        codec = codec.copy()
        codec[codec.index('-q:v') + 1] = str(h263_q)
    if fps is None:
        fps = default_fps
    if audio is None:
        audio = 'ima' if preset in ('lite', 'el71', 'el71-fast') else 'aac'
    sound = ['aac', '-b:a', '48k'] if audio == 'aac' else ['adpcm_ima_wav']

    # Interleave IMA one picture earlier. This changes packet order only,
    # giving the phone time to feed audio before reading a large picture.
    if preset == 'el71-fast' and fps == 25 and audio == 'ima':
        sound += ['-audio_preload', '40000']

    # Use display aspect after autorotation, including non-square source pixels.
    def dimension(limit, bound):
        return f"'max({align},round(min({limit},{bound})/{align})*{align})'"

    panel = preset in PANEL_PRESETS
    qvga = preset == 'el71' or panel
    height = 240 if qvga else side
    width_expr = dimension(side, f'{height}*dar')
    height_expr = dimension(height, f'{side}/dar')
    scale = f'scale={width_expr}:{height_expr}:flags={scale_filter}'
    pad = ',pad=320:240:(ow-iw)/2:(oh-ih)/2' if qvga and not no_pad else ''
    # Match the player's counter-clockwise turn so it can read consecutive rows.
    turn = ',transpose=cclock' if panel and not no_rotate else ''
    filters = f'fps={fps},{scale},setsar=1{pad}{turn},format={pix}'
    # At higher frame rates give the phone frequent clean restart points.
    # Keep one-second groups for the slower, less demanding encodes.
    gop = fps
    if fps > 12 and preset in ('el71-hq', 'el71-h264'):
        gop = 8 if preset == 'el71-hq' else 5
    subprocess.run(['ffmpeg', '-nostdin', '-n', '-hide_banner', '-loglevel', 'error',
                    '-i', str(source.resolve()), '-map', '0:V:0', '-map', '0:a:0?',
                    '-vf', filters, '-threads:v', '1', '-c:v', *codec, '-g', str(gop),
                    '-c:a', *sound, '-ac', '1', '-ar', '32000',
                    '-f', 'matroska', str(output.resolve())], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path, help='new .mkv file')
    parser.add_argument('--preset', choices=PRESETS, default='mpeg4',
                        help='el71-h264 uses Baseline at 12 fps, el71-hq uses H.263+ at 25 fps, '
                             'el71-fast uses MS Video 1 at 25 fps, el71 at 8 fps')
    parser.add_argument('--h263-q', type=int,
                        help='el71-hq quantizer (2 to 31, default 4). Higher values reduce detail and decode work')
    parser.add_argument('--scale-filter', choices=('lanczos', 'bicubic'), default='lanczos',
                        help='resize filter (default lanczos, try bicubic for smoother edges)')
    parser.add_argument('--no-pad', action='store_true',
                        help='el71-hq: omit black bars so the player centers the picture')
    parser.add_argument('--no-rotate', action='store_true',
                        help='keep panel presets in landscape (320x240) for desktop viewing')
    parser.add_argument('--fps', type=int, help='override output frame rate (1 to 30)')
    parser.add_argument('--audio', choices=('aac', 'ima'),
                        help='override mono audio (lite, el71 and el71-fast use IMA ADPCM, others use AAC)')
    args = parser.parse_args()
    if args.h263_q is not None and (args.preset != 'el71-hq' or not 2 <= args.h263_q <= 31):
        parser.error('--h263-q requires --preset el71-hq and a value between 2 and 31')
    if args.no_pad and args.preset != 'el71-hq':
        parser.error('--no-pad requires --preset el71-hq')
    if args.no_rotate and args.preset not in PANEL_PRESETS:
        parser.error('--no-rotate requires --preset el71-hq, el71-h264 or el71-fast')
    if args.fps is not None and not 1 <= args.fps <= 30:
        parser.error('fps must be between 1 and 30')
    if args.output.suffix.lower() != '.mkv':
        parser.error('output must end in .mkv')
    if args.output.exists() or args.output.is_symlink():
        parser.error('output already exists')
    try:
        convert(args.source, args.output, args.preset, args.audio, args.fps, args.no_rotate, args.no_pad,
                args.h263_q, args.scale_filter)
    except FileNotFoundError:
        parser.exit(1, 'ffmpeg is required on PATH\n')
    except subprocess.CalledProcessError:
        parser.exit(1, 'ffmpeg could not convert the video\n')


if __name__ == '__main__':
    main()
