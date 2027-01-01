#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The video engine (services/video, doc/video.md) through vidtool, on clips the system's ffmpeg
makes here (nothing third-party is committed):

- every container and codec pair FW89 plays decodes frame for frame as ffmpeg does, within the
  RGB565 copy's rounding; scaled and turned views sample the same pictures;
- the sound plays through audiod (a real-time fake output) in sync: clips flash white and beep
  at the same moments, and each flash is shown within 100 ms of its beep leaving the output;
- a decoder made too slow drops frames while the sound goes on without a gap; seeking and
  pausing keep the sync;
- damaged and cut-short files and a mutation fuzz of each demuxer end in an error or a normal
  end, never a crash (vidtool runs under ASan, and UBSan for FW89's code); a too large picture
  is refused before decoding;
- the info names the picture's profile, level and pixel format and the AAC profile as ffprobe
  does.

Environment: VIDTOOL, FW89_VIDEO_WORK, AMRTOOL (optional: AMR clips).
"""
import json
import os
import random
import shutil
import subprocess
import sys
import unittest
import wave
from pathlib import Path

import numpy as np
from PIL import Image

VIDTOOL = os.environ.get('VIDTOOL', '')
AMRTOOL = os.environ.get('AMRTOOL', '')
WORK = Path(os.environ.get('FW89_VIDEO_WORK', '/tmp')) / 'video'
FFMPEG = shutil.which('ffmpeg')
EFBIG, ENOTSUP, EINVAL, ELIBACC, ELIBBAD = 27, 95, 22, 79, 80
ASAN_EXIT, UBSAN_EXIT = 99, 98

# name: (extension, video codec options, audio codec options, size)
PAIRS = {
    '3gp-h263-aac': ('3gp', ['-c:v', 'h263'], ['-c:a', 'aac', '-ar', '16000', '-ac', '1'],
                     '176x144'),
    '3gp-mpeg4-aac': ('3gp', ['-c:v', 'mpeg4'], ['-c:a', 'aac', '-ar', '22050'], '176x144'),
    'mp4-h264-baseline-aac': ('mp4', ['-c:v', 'libx264', '-profile:v', 'baseline'],
                              ['-c:a', 'aac'], '320x240'),
    'mp4-h264-high-aac': ('mp4', ['-c:v', 'libx264', '-profile:v', 'high', '-bf', '3'],
                          ['-c:a', 'aac'], '320x240'),
    'm4v-xvid-aac': ('m4v', ['-c:v', 'libxvid', '-bf', '2'], ['-c:a', 'aac'], '320x240'),
    'mov-mjpeg-adpcm': ('mov', ['-c:v', 'mjpeg', '-q:v', '5'], ['-c:a', 'adpcm_ima_qt'],
                        '176x144'),
    'avi-mjpeg-pcm': ('avi', ['-c:v', 'mjpeg', '-q:v', '5'], ['-c:a', 'pcm_s16le'], '320x240'),
    'mkv-msvideo1-aac': ('mkv', ['-c:v', 'msvideo1'], ['-c:a', 'aac'], '240x320'),
    'avi-xvid-mp3': ('avi', ['-c:v', 'libxvid', '-bf', '2'], ['-c:a', 'libmp3lame'], '320x240'),
    'avi-divx3-adpcm': ('avi', ['-c:v', 'msmpeg4'], ['-c:a', 'adpcm_ima_wav'], '320x240'),
    'avi-h264-adpcm-ms': ('avi', ['-c:v', 'libx264'], ['-c:a', 'adpcm_ms'], '176x144'),
    'avi-msmpeg4v2-u8': ('avi', ['-c:v', 'msmpeg4v2'], ['-c:a', 'pcm_u8'], '176x144'),
    'flv-sorenson-mp3': ('flv', ['-c:v', 'flv'], ['-c:a', 'libmp3lame', '-ar', '22050'],
                         '320x240'),
    'flv-h264-aac': ('flv', ['-c:v', 'libx264'], ['-c:a', 'aac'], '320x240'),
    'mkv-h264-aac': ('mkv', ['-c:v', 'libx264'], ['-c:a', 'aac'], '320x240'),
    'mkv-vp8-mp3': ('mkv', ['-c:v', 'libvpx', '-b:v', '400k'], ['-c:a', 'libmp3lame'],
                    '320x240'),
    'webm-vp8-vorbis': ('webm', ['-c:v', 'libvpx', '-b:v', '400k'], ['-c:a', 'libvorbis'],
                        '320x240'),
    # The engine's own sound decoders (pcm.c): Opus, FLAC, Vorbis, AC-3; 5.1 AAC plays silent
    'mp4-hevc-aac': ('mp4', ['-c:v', 'libx265', '-tag:v', 'hvc1', '-x265-params',
                             'log-level=error'], ['-c:a', 'aac'], '320x240'),
    'mkv-h264-opus': ('mkv', ['-c:v', 'libx264'], ['-c:a', 'libopus'], '320x240'),
    'mkv-h264-opus51': ('mkv', ['-c:v', 'libx264'], ['-c:a', 'libopus', '-ac', '6'],
                        '320x240'),
    'mkv-h264-flac': ('mkv', ['-c:v', 'libx264'], ['-c:a', 'flac'], '320x240'),
    'mkv-h264-aac51': ('mkv', ['-c:v', 'libx264'], ['-c:a', 'aac', '-ac', '6'], '320x240'),
    'mkv-h264-ac3': ('mkv', ['-c:v', 'libx264'], ['-c:a', 'ac3', '-ac', '6'], '320x240'),
    'ts-h264-aac': ('ts', ['-c:v', 'libx264'], ['-c:a', 'aac'], '320x240'),
    'mpg-mpeg2-ac3': ('mpg', ['-c:v', 'mpeg2video', '-b:v', '1M'], ['-c:a', 'ac3'], '320x240'),
    'ogv-theora-vorbis': ('ogv', ['-c:v', 'libtheora', '-q:v', '6'], ['-c:a', 'libvorbis'],
                          '320x240'),
}
NAMES = {'h263': 'H.263', 'mpeg4': 'MPEG-4', 'xvid': 'MPEG-4', 'h264': 'H.264', 'mjpeg': 'MJPEG',
         'divx3': 'DivX 3', 'msmpeg4v2': 'MS MPEG-4', 'sorenson': 'Sorenson', 'vp8': 'VP8',
         'hevc': 'H.265', 'mpeg2': 'MPEG-2', 'theora': 'Theora', 'msvideo1': 'MS Video 1'}
CONTAINERS = {'3gp': '3GP', 'mp4': 'MP4', 'm4v': 'MP4', 'mov': 'MOV', 'avi': 'AVI', 'flv': 'FLV',
              'mkv': 'MKV', 'webm': 'WebM', 'ts': 'TS', 'mpg': 'MPEG', 'ogv': 'Ogg'}
SOUNDS = {'mkv-h264-opus': ('Opus', 1), 'mkv-h264-opus51': ('Opus', 6),
          'mkv-h264-flac': ('FLAC', 1),
          'mkv-h264-ac3': ('AC-3', 6), 'webm-vp8-vorbis': ('Vorbis', 1),
          'ts-h264-aac': ('AAC', 1), 'mpg-mpeg2-ac3': ('AC-3', 1),
          'ogv-theora-vorbis': ('Vorbis', 1), 'mp4-hevc-aac': ('AAC', 1)}


# name: the picture's profile, level and pixel format, and the sound's profile
PROFILES = {
    'mp4-h264-baseline-aac': ('Constrained Baseline', '1.3', 'yuv420p', 'LC'),
    'mp4-h264-high-aac': ('High', '1.3', 'yuv420p', 'LC'),
    'mkv-h264-aac': ('High', '1.3', 'yuv420p', 'LC'),
    # TS carries ADTS without an AudioSpecificConfig: only a decoder's probe would name the
    # profile, and stereo AAC is audiod's, so none is shown.
    'ts-h264-aac': ('High', '1.3', 'yuv420p', ''),
    '3gp-mpeg4-aac': ('Simple', '1', 'yuv420p', 'LC'),
    'm4v-xvid-aac': ('Advanced Simple', '5', 'yuv420p', 'LC'),
    'avi-xvid-mp3': ('Advanced Simple', '5', 'yuv420p', ''),
    'mp4-hevc-aac': ('Main', '2.0', 'yuv420p', 'LC'),
    'mpg-mpeg2-ac3': ('Main', 'Main', 'yuv420p', ''),
    'avi-mjpeg-pcm': ('Baseline', '', 'yuvj420p', ''),
    'webm-vp8-vorbis': ('', '', 'yuv420p', ''),
}


def ffmpeg(*args):
    subprocess.run([FFMPEG, '-hide_banner', '-loglevel', 'error', '-y', *args], check=True)


def make_clip(name, seconds=2, size=None, flashes=False):
    """A clip for PAIRS[name]: testsrc2, or a black picture that flashes white for one frame
    each second at .5 s while the sound beeps at 1 kHz for 50 ms (flashes)."""
    ext, vopts, aopts, default_size = PAIRS[name]
    size = size or default_size
    path = WORK / f'{name}{"-sync" if flashes else ""}-{size}-{seconds}s.{ext}'
    if path.exists():
        return path
    if flashes:
        v = (f'color=black:s={size}:r=25:d={seconds},format=yuv420p,'
             "drawbox=c=white:t=fill:enable='between(mod(t\\,1)\\,0.5\\,0.535)'")
        a = (f"aevalsrc='if(between(mod(t\\,1)\\,0.5\\,0.55)\\,0.8*sin(2*PI*1000*t)\\,0)'"
             f':s=44100:d={seconds}')
    else:
        v = f'testsrc2=size={size}:rate=25:duration={seconds}'
        a = f'sine=frequency=440:duration={seconds}:sample_rate=44100'
    if name.startswith('flv-sorenson'):
        aopts = aopts  # FLV's MP3 at 22050 Hz
    pix = {'mjpeg': 'yuvj420p', 'msvideo1': 'rgb555le'}.get(vopts[1], 'yuv420p')
    args = ['-f', 'lavfi', '-i', v, '-f', 'lavfi', '-i', a, *vopts, '-g', '25',
            '-pix_fmt', pix, *aopts, '-shortest', str(path)]
    ffmpeg(*args)
    return path


def make_amr_clip(seconds=3, flashes=True):
    """3GP with H.263 and AMR-NB (amrtool encodes; ffmpeg has no AMR encoder)."""
    path = WORK / 'amr-sync.3gp'
    if path.exists():
        return path
    raw, amr = WORK / 'amr.raw', WORK / 'amr.amr'
    ffmpeg('-f', 'lavfi', '-i',
           f"aevalsrc='if(between(mod(t\\,1)\\,0.5\\,0.55)\\,0.8*sin(2*PI*1000*t)\\,0)'"
           f':s=8000:d={seconds}', '-f', 's16le', '-ac', '1', str(raw))
    subprocess.run([AMRTOOL, 'enc-nb', '7', '0', str(raw), str(amr)], check=True)
    v = (f'color=black:s=176x144:r=25:d={seconds},format=yuv420p,'
         "drawbox=c=white:t=fill:enable='between(mod(t\\,1)\\,0.5\\,0.535)'")
    ffmpeg('-f', 'lavfi', '-i', v, '-i', str(amr), '-c:v', 'h263', '-g', '25', '-c:a', 'copy',
           '-shortest', str(path))
    return path


def run(*args, timeout=300, env=None):
    r = subprocess.run([VIDTOOL, *map(str, args)], capture_output=True, text=True,
                       timeout=timeout, env={**os.environ, **(env or {})})
    kv = {}
    for line in r.stdout.splitlines():
        if line.startswith('video summary: '):
            kv.setdefault('summaries', []).append(line)
        elif line.startswith('video stage: '):
            kv.setdefault('stages', {})[line.split()[2]] = dict(
                pair.split('=') for pair in line.split()[3:])
        elif line.startswith('video timing: '):
            kv.setdefault('timings', []).append(line)
        elif '=' in line:
            k, v = line.split('=', 1)
            kv[k] = v
    return r, kv


def rgb565(raw, w, h):
    a = np.frombuffer(raw, np.uint16).reshape(-1, h, w).astype(np.int32)
    return np.stack([(a >> 11) << 3 | (a >> 13), ((a >> 5) & 63) << 2 | ((a >> 9) & 3),
                     (a & 31) << 3 | ((a >> 2) & 7)], -1)


def reference(path, w, h):
    """ffmpeg's frames in RGB (C code paths only, as FW89's build)."""
    out = subprocess.run([FFMPEG, '-hide_banner', '-loglevel', 'error', '-cpuflags', '0', '-i',
                          str(path), '-map', '0:v:0', '-fps_mode', 'passthrough', '-f', 'rawvideo', '-pix_fmt', 'rgb24',
                          '-'], capture_output=True, check=True).stdout
    return np.frombuffer(out, np.uint8).reshape(-1, h, w, 3).astype(np.int32)


def pick(n, length):
    """The scaler's source index for each of n destination pixels (scale.c, pick)."""
    i = np.arange(n)
    return np.minimum(((2 * i + 1) * length) // (2 * n), length - 1)


def beep_onsets(wav_path):
    with wave.open(str(wav_path)) as w:
        rate = w.getframerate()
        a = np.frombuffer(w.readframes(w.getnframes()), np.int16).reshape(-1, 2)
    env = np.abs(a[:, 0].astype(np.int32))
    if env.size == 0 or env.max() == 0:
        return rate, []
    loud = env > env.max() * 0.3
    onsets, last = [], -rate
    for i in np.flatnonzero(loud):
        if i - last > rate // 4:
            onsets.append(int(i))
        last = i
    return rate, onsets


def read_log(path):
    frames = []
    for line in Path(path).read_text().splitlines():
        p = line.split()
        if len(p) == 4:
            frames.append(tuple(int(x) for x in p))
    return frames


@unittest.skipUnless(VIDTOOL and FFMPEG, 'needs VIDTOOL and ffmpeg')
class Engine(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        WORK.mkdir(parents=True, exist_ok=True)

    def assert_clean(self, r):
        self.assertNotIn(r.returncode, (ASAN_EXIT, UBSAN_EXIT), r.stderr[-3000:])
        self.assertGreaterEqual(r.returncode, 0, f'signal {-r.returncode}: {r.stderr[-3000:]}')

    def frames(self, path, *view, env=None):
        out = WORK / (path.stem + '.raw')
        r, kv = run('frames', path, out, *view, env=env)
        self.assert_clean(r)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-2000:])
        w, h = (int(x) for x in kv['view'].split('x'))
        return kv, rgb565(out.read_bytes(), w, h)

    def test_pairs_match_ffmpeg(self):
        for name, (ext, _v, _a, size) in PAIRS.items():
            with self.subTest(name):
                path = make_clip(name)
                kv, got = self.frames(path)
                w, h = (int(x) for x in size.split('x'))
                ref = reference(path, w, h)
                self.assertEqual(kv['container'], CONTAINERS[ext])
                vname = name.split('-')[1]
                self.assertEqual(kv['video'], NAMES[vname])
                self.assertEqual((int(kv['w']), int(kv['h'])), (w, h))
                self.assertAlmostEqual(int(kv['fps_x100']), 2500, delta=125)
                self.assertEqual(len(got), len(ref))
                d = np.abs(got - ref)
                # RGB565 rounds by up to 7 (red, blue) and 3 (green); conversion and IDCT
                # differences add a little.
                self.assertLess(d.mean(), 2.5, name)
                self.assertLess(np.percentile(d, 99.9), 24, name)

    def test_vorbis_package(self):
        source = make_clip('webm-vp8-vorbis')
        multiple = WORK / 'multiple.mkv'
        ffmpeg('-i', str(source), '-map', '0:v', '-map', '0:a', '-map', '0:a', '-c', 'copy',
               '-c:a:1', 'libopus', '-disposition:a:0', 'default', '-disposition:a:1', '0',
               str(multiple))
        for provider in ('current', 'missing', 'old'):
            for path in (source, multiple, make_clip('mkv-h264-opus')):
                with self.subTest(provider=provider, path=path):
                    r, kv = run('info', path, env={'FW89_VORBIS': provider})
                    self.assert_clean(r)
                    self.assertEqual(r.returncode, 0)
                    available = provider == 'current' and path in (source, multiple)
                    self.assertEqual(kv['audio'], 'Vorbis' if available or path == source else 'Opus')
                    self.assertEqual(kv['sound'], '1' if available or path != source else '0')
                    self.assertEqual(r.stdout.count('vorbis_open=1'), int(available))
                    self.assertEqual(r.stdout.count('vorbis_close=1'), int(available))

        # A second comment header where the setup header belongs must fail the audio open.
        damaged = WORK / 'damaged.webm'
        damaged.write_bytes(source.read_bytes().replace(b'\x05vorbis', b'\x03vorbis', 1))
        kv, _, _ = self.play(damaged)
        self.assertEqual((kv['state'], kv['sound']), ('2', '0'))
        self.assertEqual(kv['vorbis_close'], '1')

        # Flush the decoder at a seek and mix the full eight channels in Vorbis order.
        src = make_clip('webm-vp8-vorbis', seconds=4, size='176x144', flashes=True)
        surround = WORK / 'surround.mkv'
        ffmpeg('-i', str(src), '-c:v', 'copy', '-c:a', 'libvorbis', '-ac', '8', str(surround))
        kv, _, _, _ = self.check_sync('surround', surround, '--seek', '2000', flashes=2)
        self.assertEqual(kv['audio_channels'], '8')

    def test_two_packages(self):
        """The codecs of the ffmpeg-extra package: missing, made for another FFmpeg, there."""
        # Both copies of FFmpeg, the tool's own and the library, have the same variables.
        base = {'FW89_FFMPEG_LIB': os.environ['FFMAIN'],
                'ASAN_OPTIONS': os.environ.get('ASAN_OPTIONS', '') + ':detect_odr_violation=0'}
        extra = {'': ELIBACC, os.environ['FFEXTRA_OLD']: ELIBBAD, os.environ['FFEXTRA']: 0}
        vp6 = WORK / 'vp6.flv'
        tag = b'\x14' + b'\x00' * 40
        body = b''.join(
            bytes([9]) + len(tag).to_bytes(3, 'big') + (i * 40).to_bytes(3, 'big') + bytes(4) + tag +
            (len(tag) + 11).to_bytes(4, 'big') for i in range(20))
        vp6.write_bytes(b'FLV\x01\x01' + (9).to_bytes(4, 'big') + bytes(4) + body)
        ts = WORK / 'hevc.ts'
        ffmpeg('-i', str(make_clip('mp4-hevc-aac')), '-c', 'copy', str(ts))
        for lib, err in extra.items():
            env = {**base, 'FW89_FFMPEG_EXTRA_LIB': lib}
            for name in PAIRS:
                path = make_clip(name)
                with self.subTest(name, lib=lib):
                    vcodec, acodec = name.split('-')[1:3]
                    if vcodec in ('hevc', 'theora') and err:
                        r, _ = run('info', path, env=env)
                        self.assert_clean(r)
                        self.assertEqual(r.returncode, err)
                        continue
                    kv, got = self.frames(path, env=env)
                    own, want = self.frames(path)
                    self.assertTrue(np.array_equal(got, want))
                    uses = vcodec in ('hevc', 'theora') or 'ac3' in acodec
                    self.assertEqual(kv['opened'], 'ffmpeg-extra' if uses and not err else 'ffmpeg')
                    lost = err if 'ac3' in acodec else 0
                    self.assertEqual(int(kv['sound_error']), -lost)
                    self.assertEqual(kv['sound'], '0' if lost else own['sound'])
            for path in (ts,):
                with self.subTest(path.name, lib=lib):
                    if err:
                        self.assertEqual(run('info', path, env=env)[0].returncode, err)
                    else:
                        self.assertTrue(np.array_equal(self.frames(path, env=env)[1],
                                                       self.frames(path)[1]))
            with self.subTest('vp6', lib=lib):
                r, kv = run('info', vp6, env=env)
                self.assert_clean(r)
                self.assertEqual(r.returncode == err, bool(err), r.stdout)

    def pictures(self, name, mode, **save):
        """A Motion JPEG AVI of 20 pictures, their levels rising from left to right."""
        ramp = np.tile(np.linspace(0, 255, 160).astype(np.uint8), (120, 1))
        image = Image.fromarray(ramp).convert(mode)
        jpegs = WORK / f'{name}-jpeg'
        jpegs.mkdir(exist_ok=True)
        for i in range(20):
            image.save(jpegs / f'{i:02}.jpg', quality=95, **save)
        path = WORK / f'{name}.avi'
        ffmpeg('-framerate', '25', '-i', str(jpegs / '%02d.jpg'), '-c', 'copy', str(path))
        return path, ramp

    def test_gray(self):
        path, ramp = self.pictures('gray', 'L')
        kv, got = self.frames(path)
        self.assertEqual((kv['pix_fmt'], len(got)), ('gray', 20))
        want = np.repeat(ramp[..., None], 3, axis=2).astype(int)
        self.assertLess(np.abs(got - want).max(), 12)
        # Turned and scaled, and H.265's, which has video levels
        _, turned = self.frames(path, 120, 160, 1)
        np.testing.assert_array_equal(turned, np.rot90(got, axes=(1, 2)))
        _, small = self.frames(path, 101, 77)
        self.assertLess(np.ptp(small, axis=3).max(), 8)
        clip = WORK / 'gray.mp4'
        ffmpeg('-i', str(path), '-vf', 'scale=out_range=tv', '-c:v', 'libx265', '-pix_fmt', 'gray',
               '-color_range', 'tv', '-crf', '4', str(clip))
        kv, got = self.frames(clip)
        self.assertEqual((kv['pix_fmt'], len(got)), ('gray', 20))
        self.assertLess(np.abs(got - want).max(), 16)

    def test_rgb_refused(self):
        """Planar RGB isn't converted: an error at the open or the first picture, never a clip
        that plays black."""
        clips = [self.pictures('rgb', 'RGB', keep_rgb=True)[0]]
        for codec, ext in (('libx264rgb', 'mkv'), ('libx265', 'mp4')):
            clip = WORK / f'rgb-{codec}.{ext}'
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=160x120:rate=25:duration=1', '-c:v', codec,
                   '-pix_fmt', 'gbrp' if codec == 'libx265' else 'rgb24', str(clip))
            clips.append(clip)
        for clip in clips:
            with self.subTest(clip.name):
                r, kv = run('frames', clip, WORK / 'rgb.raw')
                self.assert_clean(r)
                if r.returncode:
                    self.assertEqual(r.returncode, ENOTSUP, r.stdout)
                else:
                    self.assertEqual((kv['failed'], kv['frames'], kv['pix_fmt']),
                                     ('1', '0', 'gbrp'))

    def test_convert_presets(self):
        source = WORK / 'portrait.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=180x320:rate=25:duration=1',
               '-threads:v', '1', '-c:v', 'mpeg4', '-an', str(source))
        convert = Path(__file__).resolve().parents[3] / 'tools/video/convert.py'
        for preset, w, h, fps in [('mpeg4', 90, 160, 25), ('h264', 90, 160, 15),
                                  ('mjpeg', 90, 160, 25), ('msvideo1', 180, 320, 25),
                                  ('phone', 72, 128, 10), ('lite', 56, 96, 8),
                                  ('el71', 320, 240, 8), ('el71-hq', 240, 320, 25),
                                  ('el71-fast', 240, 320, 25), ('el71-h264', 240, 320, 12)]:
            with self.subTest(preset=preset):
                out = WORK / f'portrait-{preset}.mkv'
                out.unlink(missing_ok=True)
                cmd = [sys.executable, convert, source, out, '--preset', preset]
                subprocess.run(cmd, check=True)
                kv, got = self.frames(out)
                self.assertEqual(got.shape, (fps, h, w, 3))
                self.assertEqual(kv['sound'], '0')
                original = out.read_bytes()
                self.assertNotEqual(subprocess.run(cmd, capture_output=True).returncode, 0)
                self.assertEqual(out.read_bytes(), original)

    def test_el71(self):
        source = WORK / 'wide.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'color=white:size=320x180:rate=25:duration=1',
               '-threads:v', '1', '-c:v', 'mpeg4', '-an', str(source))
        convert = Path(__file__).resolve().parents[3] / 'tools/video/convert.py'
        out = WORK / 'wide-el71.mkv'
        out.unlink(missing_ok=True)
        cmd = [sys.executable, convert, source, out, '--preset', 'el71', '--fps']
        self.assertNotEqual(subprocess.run(cmd + ['0'], capture_output=True).returncode, 0)
        subprocess.run(cmd + ['6'], check=True)
        _, got = self.frames(out)
        self.assertEqual(got.shape, (6, 240, 320, 3))
        self.assertLess(got[:, :28].max(), 10)
        self.assertLess(got[:, 212:].max(), 10)
        self.assertGreater(got[:, 32:208].min(), 240)
        _, full = self.frames(out, 240, 320, 1)
        np.testing.assert_array_equal(full, np.rot90(got, axes=(1, 2)))

    def test_el71_fast(self):
        self.check_landscape('el71-fast', 'MS Video 1')

    def test_el71_hq(self):
        self.check_landscape('el71-hq', 'H.263')
        convert = Path(__file__).resolve().parents[3] / 'tools/video/convert.py'
        out = WORK / 'wide-unpadded.mkv'
        out.unlink(missing_ok=True)
        subprocess.run([sys.executable, convert, WORK / 'wide-el71-hq.mkv', out,
                        '--preset', 'el71-hq', '--fps', '12', '--no-pad'], check=True)
        _, got = self.frames(out)
        self.assertEqual(got.shape, (12, 320, 180, 3))
        self.assertLess(got[:, :156].max(), 15)
        self.assertGreater(got[:, 164:].min(), 235)

        out.unlink()
        cmd = [sys.executable, convert, WORK / 'wide-el71-hq.mkv', out]
        for preset, q in [('mpeg4', '9'), ('el71-hq', '1'), ('el71-hq', '32')]:
            run = subprocess.run(cmd + ['--preset', preset, '--h263-q', q], capture_output=True)
            self.assertEqual(run.returncode, 2)
            self.assertIn(b'--h263-q requires', run.stderr)
        subprocess.run(cmd + ['--preset', 'el71-hq', '--no-pad', '--h263-q', '8',
                              '--scale-filter', 'bicubic'], check=True)
        _, got = self.frames(out)
        self.assertEqual(got.shape, (25, 320, 180, 3))

    def check_landscape(self, preset, codec):
        source = WORK / f'wide-{preset}.mkv'
        # A white left half becomes the bottom half when turned counter-clockwise.
        ffmpeg('-f', 'lavfi', '-i', 'color=black:size=320x180:rate=25:duration=1',
               '-vf', 'drawbox=0:0:160:180:white:fill', '-threads:v', '1', '-c:v', 'mpeg4',
               '-an', str(source))
        convert = Path(__file__).resolve().parents[3] / 'tools/video/convert.py'
        for turn in (True, False):
            out = WORK / f'wide-{preset}-{turn}.mkv'
            out.unlink(missing_ok=True)
            cmd = [sys.executable, convert, source, out, '--preset', preset]
            subprocess.run(cmd + ([] if turn else ['--no-rotate']), check=True)
            kv, got = self.frames(out)
            self.assertEqual(kv['video'], codec)
            self.assertEqual(got.shape, (25, 320, 240, 3) if turn else (25, 240, 320, 3))
            if preset == 'el71-hq':
                probe = json.loads(subprocess.check_output([
                    'ffprobe', '-v', 'error', '-select_streams', 'v:0', '-of', 'json',
                    '-show_entries', 'frame=key_frame', out]))
                self.assertEqual([i for i, f in enumerate(probe['frames']) if f['key_frame']],
                                 [0, 8, 16, 24])
            if not turn:
                got = np.rot90(got, axes=(1, 2))
            self.assertLess(got[:, :, :28].max(), 15)
            self.assertLess(got[:, :, 212:].max(), 15)
            self.assertLess(got[:, :156].max(), 15)
            self.assertGreater(got[:, 164:, 34:206].min(), 235)

    def test_el71_hq_overload(self):
        # At twice the frame budget the old one-second groups left most
        # of each second frozen. Verify sync and every reference after skips.
        source = WORK / 'hq-overload-source.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=4',
               '-f', 'lavfi', '-i', 'sine=sample_rate=32000:duration=4',
               '-threads:v', '1', '-c:v', 'mpeg4', '-c:a', 'pcm_s16le', str(source))
        path = WORK / 'hq-overload.mkv'
        path.unlink(missing_ok=True)
        convert = Path(__file__).resolve().parents[3] / 'tools/video/convert.py'
        subprocess.run([sys.executable, convert, source, path, '--preset', 'el71-hq'], check=True)
        _, ref = self.frames(path)
        raw = WORK / 'hq-overload-play.raw'
        kv, _, frames = self.play(path, '--box', 240, 320, '--capture', raw, '--delay', 80)
        self.assertEqual(kv['underruns'], '0')
        self.assertEqual(kv['sound_at_end'], '1')
        self.assertGreater(int(kv['skipped']), 0)
        self.assertGreater(len(frames), 24)
        indices = [round(ms / 40) for _, ms, _, _ in frames]
        self.assertEqual(indices, sorted(set(indices)))
        np.testing.assert_array_equal(rgb565(raw.read_bytes(), 240, 320), ref[indices])

    def test_el71_h264(self):
        source = WORK / 'h264-landscape.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=1',
               '-threads:v', '1', '-c:v', 'mpeg4', '-an', str(source))
        out = WORK / 'h264-gop.mkv'
        out.unlink(missing_ok=True)
        convert = Path(__file__).resolve().parents[3] / 'tools/video/convert.py'
        subprocess.run([sys.executable, convert, source, out, '--preset', 'el71-h264',
                        '--fps', '25', '--no-rotate'], check=True)
        kv, got = self.frames(out)
        self.assertEqual(kv['video'], 'H.264')
        self.assertEqual(got.shape, (25, 240, 320, 3))
        probe = json.loads(subprocess.check_output([
            'ffprobe', '-v', 'error', '-select_streams', 'v:0', '-of', 'json',
            '-show_entries', 'stream=profile,has_b_frames:frame=key_frame', out]))
        self.assertEqual(probe['streams'][0]['profile'], 'Constrained Baseline')
        self.assertEqual(probe['streams'][0]['has_b_frames'], 0)
        self.assertEqual([i for i, f in enumerate(probe['frames']) if f['key_frame']],
                         [0, 5, 10, 15, 20])

    def test_phone_audio(self):
        source = WORK / 'soundtrack.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=1',
               '-f', 'lavfi', '-i', 'sine=frequency=440:duration=1',
               '-threads:v', '1', '-c:v', 'mpeg4', '-c:a', 'pcm_s16le', str(source))
        convert = Path(__file__).resolve().parents[3] / 'tools/video/convert.py'
        for preset, opt, codec in [('phone', None, 'AAC'), ('phone', 'ima', 'ADPCM'),
                                   ('lite', None, 'ADPCM'), ('lite', 'aac', 'AAC'),
                                   ('el71', None, 'ADPCM'), ('el71-hq', None, 'AAC'),
                                   ('el71-fast', None, 'ADPCM'), ('el71-fast', 'aac', 'AAC'),
                                   ('el71-h264', None, 'AAC')]:
            with self.subTest(preset=preset, audio=opt):
                out = WORK / f'{preset}-{opt}.mkv'
                out.unlink(missing_ok=True)
                cmd = [sys.executable, convert, source, out, '--preset', preset]
                subprocess.run(cmd + (['--audio', opt] if opt else []), check=True)
                kv, got = self.frames(out)
                expected = {'lite': (8, 72, 96, 3), 'phone': (10, 96, 128, 3),
                            'el71': (8, 240, 320, 3), 'el71-hq': (25, 320, 240, 3),
                            'el71-fast': (25, 320, 240, 3), 'el71-h264': (12, 320, 240, 3)}[preset]
                self.assertEqual(got.shape, expected)
                self.assertEqual(kv['sound'], '1')
                self.assertEqual(kv['audio'], codec)
                self.assertEqual((kv['audio_rate'], kv['audio_channels']), ('32000', '1'))

    def test_smooth(self):
        for codec, size, shift in (
                ('mpeg4', '320x240', 1), ('mpeg2video', '320x240', 1),
                ('h263p', '320x240', 1), ('mjpeg', '320x180', 1),
                ('mpeg4', '240x320', 1), ('mpeg4', '640x480', 2),
                ('mpeg4', '176x144', 0), ('libx264', '320x240', 0),
                ('libvpx', '320x240', 0), ('msvideo1', '320x240', 0)):
            with self.subTest(codec=codec, size=size):
                path = WORK / f'{codec}-{size}.mkv'
                ffmpeg('-f', 'lavfi', '-i', f'testsrc2=size={size}:rate=10:duration=1',
                       '-threads:v', '1', '-c:v', codec, '-an', str(path))
                w, h = (int(n) >> shift for n in size.split('x'))
                kv, got = self.frames(path, '--smooth')
                self.assertEqual(int(kv['lowres']), shift)
                self.assertEqual(int(kv['can_smooth']), int(shift != 0))
                self.assertEqual(got.shape, (10, h, w, 3))
                if not shift:
                    _, normal = self.frames(path)
                    np.testing.assert_array_equal(got, normal)
                else:
                    _, turned = self.frames(path, h, w, 1, '--smooth')
                    np.testing.assert_array_equal(turned, np.rot90(got, axes=(1, 2)))
                    r, mem = run('mem', path, 132, 176, '--smooth')
                    self.assertEqual(r.returncode, 0, r.stderr)
                    self.assertEqual(int(mem['lowres']), shift)
                    self.assertLessEqual(int(mem['dec_peak_heap']), int(mem['est_decoder']))

    def test_scaled_and_turned(self):
        path = make_clip('mp4-h264-baseline-aac')
        ref = reference(path, 320, 240)
        for box, turns in (((132, 176), 0), ((240, 320), 0), ((176, 132), 1), ((240, 320), 1),
                           ((480, 360), 0)):
            with self.subTest(box=box, turns=turns):
                kv, got = self.frames(path, *box, turns)
                h, w = got.shape[1:3]
                # Counter-clockwise: the picture's top at the screen's left (the stock's).
                src = np.rot90(ref, 1, axes=(1, 2)) if turns else ref
                sh, sw = src.shape[1:3]
                # Aspect kept: one side fills the box.
                self.assertTrue(w == box[0] or h == box[1])
                self.assertAlmostEqual(w / h, sw / sh, delta=0.03)
                ys, xs = pick(h, sh), pick(w, sw)
                want = src[:, ys][:, :, xs]
                self.assertLess(np.abs(got - want).mean(), 3.0)

    def test_info(self):
        r, kv = run('info', make_clip('mkv-h264-aac'))
        self.assertEqual(r.returncode, 0)
        self.assertEqual(kv['audio'], 'AAC')
        self.assertAlmostEqual(int(kv['duration_ms']), 2000, delta=50)
        self.assertEqual(int(kv['audio_rate']), 44100)
        r, kv = run('info', make_clip('webm-vp8-vorbis'))
        self.assertEqual(kv['audio'], 'Vorbis')
        # Bigger than the screen: decoded at half size where the codec can.
        path = WORK / 'big-mpeg4.avi'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=640x480:rate=25:duration=1', '-c:v',
                   'mpeg4', str(path))
        r, kv = run('info', path)
        self.assertEqual(kv['lowres'], '1')

    def test_profiles(self):
        """The picture's profile, level and format and the AAC profile, as the decoder finds
        them (the end of "frames"), as ffprobe names them (without "Profile")."""
        for name, want in PROFILES.items():
            with self.subTest(name):
                path = make_clip(name)
                kv, _ = self.frames(path)
                got = (kv['profile'], kv['level'], kv['pix_fmt'], kv['audio_profile'])
                self.assertEqual(got, want)
                out = subprocess.run(['ffprobe', '-v', 'error', '-show_entries',
                                      'stream=codec_type,profile,pix_fmt', '-of', 'json',
                                      str(path)], capture_output=True, text=True, check=True)
                for s in json.loads(out.stdout)['streams']:
                    prof = s.get('profile', '').removesuffix(' Profile')
                    if s['codec_type'] == 'video':
                        self.assertEqual(kv['pix_fmt'], s['pix_fmt'])
                        if want[0]:
                            self.assertEqual(kv['profile'], prof)
                    elif s['codec_type'] == 'audio' and want[3]:
                        self.assertEqual(kv['audio_profile'], prof)

    def test_aac_config_profiles(self):
        """AudioSpecificConfigs: SBR and PS as their own object types (5, 29) and as the
        backward-compatible extension after LC's config (0x2b7, 0x548)."""
        def asc(*fields):
            bits = ''.join(format(v, f'0{n}b') for n, v in fields)
            bits += '0' * (-len(bits) % 8)
            return bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8)).hex()

        lc = ((5, 2), (4, 7), (4, 2), (3, 0))  # 22050 Hz stereo, GASpecificConfig
        cases = {
            'LC': asc(*lc),
            'HE-AAC': asc((5, 5), (4, 7), (4, 2), (4, 4), (5, 2), (3, 0)),
            'HE-AACv2': asc((5, 29), (4, 7), (4, 1), (4, 4), (5, 2), (3, 0)),
            'HE-AAC ': asc(*lc, (11, 0x2b7), (5, 5), (1, 1), (4, 4)),
            'HE-AACv2 ': asc(*lc, (11, 0x2b7), (5, 5), (1, 1), (4, 4), (11, 0x548), (1, 1)),
            'LC ': asc(*lc, (11, 0x2b7), (5, 5), (1, 0)),
            'LD': asc((5, 23), (4, 3), (4, 1)),
            '': '',
        }
        for want, hexed in cases.items():
            with self.subTest(want=want, asc=hexed):
                r, kv = run('asc', hexed or '00')
                self.assert_clean(r)
                self.assertEqual(kv['audio_profile'], want.strip())

    def test_hevc_10bit_refused(self):
        path = WORK / 'hevc10.mkv'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=1', '-c:v',
                   'libx265', '-pix_fmt', 'yuv420p10le', '-x265-params', 'log-level=error',
                   str(path))
        r, _ = run('info', path)
        self.assertEqual(r.returncode, ENOTSUP, r.stdout)

    def test_ever_fits(self):
        # Needs from the console's line, heaps from "fw89 free" of the S66 and the S75.
        s66, s75, margin = 6809600, 15329280, 1572864 - 237568
        for need, heap, fits in ((358480 + 1075968 + margin, s66, 1),   # 176 x 144 MPEG-4
                                 (1906210 + 1075968 + margin, s66, 0),  # 320 x 240 H.264
                                 (3609320 + 1075968 + margin, s66, 0),  # 640 x 480 H.264
                                 (3609320 + 1075968 + margin, s75, 1),
                                 (32472520 + 1390479 + margin, s75, 0),  # 1920 x 1080 H.264
                                 (1, 1 << 20, 0)):
            with self.subTest(need=need, heap=heap):
                r, kv = run('fits', need, heap)
                self.assert_clean(r)
                self.assertEqual(kv['fits'], str(fits))

    def test_too_large(self):
        path = WORK / 'huge.mkv'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'color=gray:s=2400x2048:r=5:d=0.4', '-c:v', 'libx264',
                   '-preset', 'ultrafast', str(path))
        r, kv = run('info', path)
        self.assertEqual(r.returncode, EFBIG, r.stdout)

    def test_not_video(self):
        path = WORK / 'sound-only.mp4'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'sine=duration=1', '-c:a', 'aac', str(path))
        r, _ = run('info', path)
        self.assertIn(r.returncode, (EINVAL, ENOTSUP))
        (WORK / 'text.avi').write_text('not a video\n' * 100)
        r, _ = run('info', WORK / 'text.avi')
        self.assertEqual(r.returncode, EINVAL)

    # --- Sound and sync (real time) ---------------------------------------------------------

    def play(self, path, *opts, name=None):
        stem = name or path.stem
        wav, log = WORK / f'{stem}.wav', WORK / f'{stem}.log'
        r, kv = run('play', path, wav, log, '--box', 176, 144, *opts, timeout=120)
        self.assert_clean(r)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-3000:])
        return kv, wav, read_log(log)

    def sync_errors(self, wav, frames):
        """ms between each shown flash and its beep at the output: + when the picture is late."""
        rate, onsets = beep_onsets(wav)
        errs = []
        for _t, ms, played, luma in frames:
            if luma < 128 or not onsets:
                continue
            beep = min(onsets, key=lambda o: abs(o - played))
            errs.append((played - beep) * 1000 / rate)
        return errs

    def check_sync(self, name, path, *opts, flashes=3):
        kv, wav, frames = self.play(path, *opts, name=name)
        self.assertEqual(kv['sound'], '1', name)
        errs = self.sync_errors(wav, frames)
        self.assertGreaterEqual(len(errs), flashes - 1, f'{name}: flashes shown {len(errs)}')
        self.assertTrue(all(abs(e) <= 100 for e in errs), f'{name}: {errs}')
        self.assertEqual(kv['underruns'], '0', name)
        return kv, wav, frames, errs

    def test_el71_fast_sync(self):
        # Interleaving puts IMA ahead of the picture on disk. The timestamps
        # must still line up at the output, including after a keyframe seek.
        source = make_clip('mp4-h264-baseline-aac', seconds=4, size='320x240', flashes=True)
        out = WORK / 'fast-sync.mkv'
        out.unlink(missing_ok=True)
        convert = Path(__file__).resolve().parents[3] / 'tools/video/convert.py'
        subprocess.run([sys.executable, convert, '--preset', 'el71-fast', source, out], check=True)
        self.check_sync('fast-start', out, flashes=4)
        self.check_sync('fast-seek', out, '--seek', '2000', flashes=2)

    def test_msvideo1_blocks(self):
        # Cross block rows with long skips. A burst of detail forces a full
        # refresh between sparse updates to the two alternating buffers.
        for w, h in [(320, 240), (240, 320), (132, 100)]:
            with self.subTest(size=(w, h)):
                path = WORK / f'blocks-{w}.mkv'
                ffmpeg('-f', 'lavfi', '-i', f'testsrc2=size={w}x{h}:rate=25:duration=2,'
                       r'noise=alls=45:allf=t:enable=between(n\,14\,17)',
                       '-threads:v', '1', '-c:v', 'msvideo1', '-pix_fmt', 'rgb555le',
                       '-g', '25', '-an', str(path))
                raw = subprocess.check_output([FFMPEG, '-loglevel', 'error', '-i', str(path),
                                               '-pix_fmt', 'rgb555le', '-f', 'rawvideo', '-'])
                src = np.frombuffer(raw, '<u2').reshape(-1, h, w)
                expect = ((src & 0x7fe0) << 1) | ((src >> 4) & 32) | (src & 31)
                for turn in (0, 1):
                    dw, dh = (h, w) if turn else (w, h)
                    out = WORK / f'blocks-{w}-{turn}.raw'
                    r, kv = run('frames', path, out, dw, dh, turn)
                    self.assert_clean(r)
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-2000:])
                    self.assertEqual(kv['view'], f'{dw}x{dh}')
                    got = np.fromfile(out, '<u2').reshape(-1, dh, dw)
                    np.testing.assert_array_equal(got, np.rot90(expect, turn, axes=(1, 2)))

    def test_msvideo1_audio(self):
        # At about 1.2 MB/s the video queue holds only 1.3 s of interleaved
        # sound, less than the AAC reader's 8 KiB buffer at 48 kbit/s.
        path = WORK / 'msvideo1-dense.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=6,noise=alls=45:allf=t',
               '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=32000:duration=6',
               '-threads:v', '1', '-c:v', 'msvideo1', '-pix_fmt', 'rgb555le', '-g', '25',
               '-c:a', 'aac', '-b:a', '48k', str(path))
        for delay in (0, 74):
            with self.subTest(delay=delay):
                kv, _, frames = self.play(path, '--delay', delay, '--limit', 9500,
                                          name=f'msvideo1-dense-{delay}')
                self.assertEqual(kv['sound_at_end'], '1')
                self.assertEqual(kv['underruns'], '0')
                rate = int(kv['out_rate'])
                self.assertAlmostEqual(int(kv['out_frames']) / rate, 6, delta=0.12)
                self.assertTrue(any(played and ms < 400 for _, ms, played, _ in frames))
                self.assertGreater(len(frames), 12 if delay else 140)
                if delay:
                    self.assertGreater(int(kv['skipped']), 20)

    def test_el71_pacing(self):
        # Slow the decoder on either side of the 65% PCM pacing threshold.
        source = WORK / 'pace-el71-source.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=3',
               '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=32000:duration=3',
               '-threads:v', '1', '-c:v', 'mpeg4', '-c:a', 'pcm_s16le', str(source))
        convert = Path(__file__).resolve().parents[3] / 'tools/video/convert.py'
        out = WORK / 'pace-el71.mkv'
        out.unlink(missing_ok=True)
        subprocess.run([sys.executable, convert, source, out, '--preset', 'el71'], check=True)
        for delay in (30, 90):
            with self.subTest(delay=delay):
                kv, _, frames = self.play(out, '--box', 320, 240, '--delay', delay,
                                          name=f'pace-el71-{delay}')
                self.assertEqual(kv['sound_at_end'], '1')
                self.assertEqual(kv['underruns'], '0')
                rate = int(kv['out_rate'])
                self.assertAlmostEqual(int(kv['out_frames']) / rate, 3, delta=0.1)
                self.assertGreaterEqual(len(frames), 23)
                late = [played * 1000 / rate - ms for _, ms, played, _ in frames]
                self.assertLess(float(np.median(np.abs(late))), 80)

    def test_sync_each_sound(self):
        for name in ('mp4-h264-baseline-aac', 'avi-xvid-mp3', 'avi-mjpeg-pcm',
                     'avi-divx3-adpcm', 'avi-h264-adpcm-ms', 'mov-mjpeg-adpcm',
                     'flv-sorenson-mp3', 'mkv-h264-aac', 'avi-msmpeg4v2-u8'):
            with self.subTest(name):
                path = make_clip(name, seconds=3, size='176x144', flashes=True)
                self.check_sync(name, path)

    def test_sync_own_decoders(self):
        # The sounds the engine decodes itself and gives audiod as PCM, 5.1 mixed to stereo.
        for name, (codec, ch) in SOUNDS.items():
            with self.subTest(name):
                path = make_clip(name, seconds=3, size='176x144', flashes=True)
                r, kv = run('info', path)
                self.assertEqual(kv['audio'], codec)
                if ch > 1:
                    self.assertEqual(int(kv['audio_channels']), ch)
                self.check_sync(name, path)

    def test_flac_feed(self):
        # Silence between beeps makes each FLAC packet only a few bytes long.
        src = make_clip('mkv-h264-flac', seconds=4, size='176x144', flashes=True)
        path = WORK / 'feed16.mkv'
        ffmpeg('-i', str(src), '-c:v', 'copy', '-c:a', 'flac', '-sample_fmt', 's16',
               '-ac', '2', str(path))
        kv, wav, _, _ = self.check_sync('flac-feed', path, '--flac-model',
                                         '--force-dsp', flashes=4)
        self.assertGreater(int(kv['flac_frames']), 30)
        self.assertAlmostEqual(int(kv['out_frames']) / int(kv['out_rate']), 4, delta=0.05)
        # The final packet and the stereo samples must match the CPU path exactly.
        default, reference, _ = self.play(path, '--flac-model', name='flac-reference')
        self.assertEqual(default['flac_frames'], '0')
        self.assertEqual(wav.read_bytes(), reference.read_bytes())
        path24 = WORK / 'feed24.mkv'
        ffmpeg('-i', str(src), '-c:v', 'copy', '-c:a', 'flac', '-sample_fmt', 's32',
               '-bits_per_raw_sample:a', '24', str(path24))
        other, _, _ = self.play(path24, '--flac-model', '--force-dsp', name='flac-24')
        self.assertEqual(other['flac_frames'], '0')
        self.assertEqual(other['sound_at_end'], '1')
        kv, _, _, _ = self.check_sync('flac-seek', path, '--flac-model', '--force-dsp',
                                      '--seek', '2000', flashes=2)
        self.assertGreater(int(kv['flac_frames']), 10)

    def test_aac_5_1_silent(self):
        # AAC with more than two channels has no decoder (audiod's PacketVideo AAC is stereo, and
        # FFmpeg's aac_fixed is left out): the picture plays without sound.
        path = make_clip('mkv-h264-aac51', seconds=3, size='176x144', flashes=True)
        r, kv = run('info', path)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual((kv['audio'], kv['audio_channels'], kv['sound']), ('AAC', '6', '0'))
        self.assertEqual((kv['w'], kv['h']), ('176', '144'))

    def test_stereo_track_before_5_1(self):
        # Moscow-style: a 5.1 AAC track first, a stereo one second, and a second video stream
        # and a cover picture to ignore.
        path = WORK / 'two-tracks.mkv'
        if not path.exists():
            src = make_clip('mkv-h264-aac', seconds=3, size='176x144', flashes=True)
            cover = WORK / 'cover.png'
            ffmpeg('-f', 'lavfi', '-i', 'color=red:s=64x64:d=0.04', '-frames:v', '1', str(cover))
            ffmpeg('-i', str(src), '-f', 'lavfi', '-i', 'testsrc2=size=640x480:rate=25:d=3',
                   '-map', '0:v', '-map', '0:a', '-map', '0:a', '-map', '1:v',
                   '-c:v:0', 'copy', '-c:v:1', 'libx264', '-c:a:0', 'aac', '-ac:a:0', '6',
                   '-c:a:1', 'aac', '-ac:a:1', '2', '-disposition:a:0', 'default',
                   '-disposition:a:1', '0', '-attach', str(cover),
                   '-metadata:s:t', 'mimetype=image/png', str(path))
        r, kv = run('info', path)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual(kv['audio_channels'], '2')
        self.assertEqual((kv['w'], kv['h']), ('176', '144'))
        self.check_sync('two-tracks', path)

    def test_sound_it_cannot_decode_plays_silent(self):
        # MP2 has no decoder here: the picture plays to its end on the system clock.
        path = WORK / 'mp2.mkv'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=25:duration=2', '-f',
                   'lavfi', '-i', 'sine=duration=2', '-c:v', 'libx264', '-c:a', 'mp2', str(path))
        r, kv = run('info', path)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual(kv['audio'], 'MP2')
        self.assertEqual(kv['sound'], '0')
        kv, wav, frames = self.play(path, name='mp2')
        self.assertEqual(kv['state'], '2')
        self.assertGreaterEqual(frames[-1][1], 1900)
        self.assertGreater(frames[-1][0], 1500)

    def test_reserved_aac_rate_plays_silent(self):
        whole = make_clip('mp4-h264-baseline-aac', seconds=1, size='176x144').read_bytes()
        # The AudioSpecificConfig: 5 bits of object type, 4 of the rate's index.
        at = whole.index(b'\x05\x80\x80\x80', whole.index(b'esds')) + 5
        for index in (13, 14):
            with self.subTest(index):
                bad = bytearray(whole)
                bad[at] = (bad[at] & 0xF8) | index >> 1
                bad[at + 1] = (bad[at + 1] & 0x7F) | (index & 1) << 7
                path = WORK / 'rate-index.mp4'
                path.write_bytes(bad)
                kv, _, frames = self.play(path, '--limit', '10000', name='rate-index')
                self.assertEqual((kv['sound'], kv['state']), ('0', '2'))
                self.assertGreaterEqual(len(frames), 20)

    def test_pause_during_unsupported_audio_tail(self):
        path = WORK / 'audio-tail.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=25:duration=0.12',
               '-f', 'lavfi', '-i', 'anullsrc=r=48000:cl=mono:d=30',
               '-c:v', 'mpeg4', '-c:a', 'mp2', '-b:a', '64k', str(path))
        r, kv = run('tail', path, timeout=30)
        self.assert_clean(r)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual((kv['audio'], kv['sound'], kv['paused']), ('MP2', '0', '1'))
        self.assertGreaterEqual(int(kv['pause_reads']), 16)
        self.assertLessEqual(int(kv['pause_reads']), 16 + 64)
        self.assertEqual((kv['first_shown'], kv['replay_shown']), ('3', '3'))

    def test_long_gop_keeps_showing(self):
        # With one key frame in 10 s, skipping non-references alone should keep up.
        path = WORK / 'long-gop.mp4'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=25:duration=6', '-f',
                   'lavfi', '-i', 'sine=duration=6', '-c:v', 'libx264', '-g', '250',
                   '-bf', '3', '-c:a', 'aac', str(path))
        kv, wav, frames = self.play(path, '--delay', '70', name='long-gop')
        self.assertEqual(kv['underruns'], '0')
        shown = [t for t, _ms, _p, _l in frames]
        self.assertGreater(len(shown), 30)
        self.assertLess(max(b - a for a, b in zip(shown, shown[1:])), 1100)
        self.assertAlmostEqual(int(kv['out_frames']) / int(kv['out_rate']), 6.0, delta=0.2)

    def test_silent_pacing(self):
        # With no audio feed to drive read-ahead, a two-packet queue misses keys
        # that are already due. Most frames we spend time decoding should be shown.
        for codec, ext, opts in (
                ('libx264', 'mp4', ('-sc_threshold', '0')),
                ('mpeg4', 'mp4', ('-b:v', '380k')),
                ('msmpeg4', 'avi', ('-b:v', '380k')),
                ('msmpeg4v2', 'avi', ('-b:v', '380k')),
                ('h263p', 'avi', ('-b:v', '380k')),
                ('flv', 'flv', ('-b:v', '380k')),
                ('libtheora', 'ogv', ('-q:v', '6')),
                ('libx265', 'mp4', ('-x265-params', 'pools=none:log-level=error:open-gop=0')),
                ('libvpx', 'webm', ('-b:v', '380k', '-speed', '3')),
                ('mjpeg', 'avi', ('-q:v', '6', '-pix_fmt', 'yuvj420p'))):
            with self.subTest(codec=codec):
                path = WORK / f'pace-silent-{codec}.{ext}'
                if not path.exists():
                    ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=6',
                           '-c:v', codec, '-g', '12', '-bf', '0', *opts, str(path))
                kv, _, frames = self.play(path, '--delay', '70', '--limit', '9000')
                self.assertEqual(kv['sound'], '0')
                self.assertGreater(int(kv['position_ms']), 5500)
                self.assertGreater(int(kv['skipped']), 40)
                self.assertGreater(len(frames), int(kv['decoded']) * 2 // 3)
                shown = [ms for _, ms, _, _ in frames]
                self.assertTrue(all(a < b for a, b in zip(shown, shown[1:])), shown)

    def test_mask_over_direct_pictures(self):
        path = WORK / 'over.mkv'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=25:duration=1',
                   '-c:v', 'h263p', '-g', '12', '-bf', '0', str(path))
        r, kv = run('over', path)
        self.assert_clean(r)
        self.assertEqual(kv['sent'], '1 1 1', r.stdout)
        self.assertEqual(kv['beside_refused'], '1')
        self.assertEqual(kv['wrong'], '0')
        self.assertEqual(kv['restored'], '1')

    def test_late_h263_stays_in_motion(self):
        # A fifth over budget: every picture decoded is shown, and the prediction chain goes on
        # while it is less than 2 s late, with the next key 10 s away or one second.
        for gop in (25, 250):
            with self.subTest(gop=gop):
                path = WORK / f'late-h263-{gop}.mkv'
                if not path.exists():
                    ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=25:duration=6',
                           '-c:v', 'h263p', '-g', str(gop), '-bf', '0', '-b:v', '380k', str(path))
                kv, _, frames = self.play(path, '--delay', '48', '--limit', '15000')
                self.assertEqual(kv['dropped'], '0')
                self.assertGreater(len(frames), 30)
                start = frames[0][0]
                for (_, a, _, _), (t, b, _, _) in zip(frames, frames[1:]):
                    if b - a > 1000:
                        self.assertGreater(t - start - a, 1500, (a, b))
                        break

    def test_late_h263_with_a_slow_conversion(self):
        # Showing takes over half the time of decoding, so some decoded pictures are dropped, but
        # not all of those over 250 ms late.
        path = WORK / 'late-h263-show.mkv'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=25:duration=6',
                   '-c:v', 'h263p', '-g', '25', '-bf', '0', '-b:v', '380k', str(path))
        kv, _, frames = self.play(path, '--delay', '90', '--show', '50', '--limit', '15000')
        self.assertGreater(len(frames), int(kv['decoded']) * 2 // 5)

    def test_small_h263_shows_all_it_decodes(self):
        # The size of a phone log that lost half its decoded pictures. A stall makes it late, but
        # decoding and showing fit into the time of a picture.
        path = WORK / 'small-h263.mkv'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=132x176:rate=15:duration=5',
                   '-c:v', 'h263p', '-g', '15', '-bf', '0', '-b:v', '300k', str(path))
        kv, _, frames = self.play(path, '--delay', '12', '--show', '12', '--stall', '1100', '240',
                                  '--limit', '15000')
        self.assertLessEqual(int(kv['dropped']), 1)
        self.assertGreater(len(frames), 40)

    def test_recover_after_stall(self):
        # Force keys-only playback after the decoder has measured an 800 ms
        # key interval. Twelve keys would outlast the rest of this clip.
        for codec in ('mpeg4', 'h263', 'msvideo1'):
            with self.subTest(codec=codec):
                path = WORK / f'stall-{codec}.avi'
                if not path.exists():
                    ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=15:duration=6',
                           '-c:v', codec, '-g', '12', '-bf', '0', str(path))
                kv, _, frames = self.play(path, '--stall', '1600', '1350', '--limit', '9000')
                shown = [ms for _, ms, _, _ in frames]
                self.assertLess(int(kv['decoded']), 80)
                self.assertTrue(all(a < b for a, b in zip(shown, shown[1:])), shown)
                # It did skip a whole key interval.
                self.assertGreaterEqual(max(b - a for a, b in zip(shown, shown[1:])), 800)
                self.assertGreater(sum(ms >= 3500 for ms in shown), 24)

    def test_h263_coefficients(self):
        # Exercise both VLC tables, escapes, sign changes and changing
        # quantizers. Compare every decoded frame with the system decoder.
        for case, args in [('detail', ['-q:v', '2']),
                           ('minimum', ['-q:v', '1']),
                           ('maximum', ['-q:v', '31']),
                           ('aic', ['-flags', '+aic+mv4', '-aiv', '1', '-mbd', 'rd', '-q:v', '5']),
                           ('slices', ['-structured_slices', '1', '-slices', '3', '-b:v', '220k'])]:
            with self.subTest(case=case):
                path = WORK / f'h263-coeff-{case}.mkv'
                ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=240x320:rate=25:duration=1',
                       '-threads:v', '1', '-c:v', 'h263p', '-g', '8', *args, str(path))
                _, got = self.frames(path)
                ref = reference(path, 240, 320)
                self.assertEqual(len(got), 25)
                d = np.abs(got - ref)
                self.assertLess(d.mean(), 2.5)
                self.assertLess(np.percentile(d, 99.9), 24)

    def test_h263_recovery_pixels(self):
        # A stale reference after skipping packets can leave corrupted blocks
        # even when the presentation times and recovery rate look correct.
        for size, ext, delay in [('132x176', 'avi', ('--stall', '1100', '1350')),
                                 ('320x240', 'mkv', ('--delay', '70'))]:
            with self.subTest(size=size):
                path = WORK / f'h263-recovery-{size}.{ext}'
                if not path.exists():
                    ffmpeg('-f', 'lavfi', '-i', f'testsrc2=size={size}:rate=25:duration=4',
                           '-c:v', 'h263p', '-g', '12', '-bf', '0', '-q:v', '6', str(path))
                _, ref = self.frames(path, 132, 176)
                raw = WORK / f'h263-play-{size}.raw'
                kv, _, frames = self.play(path, '--box', '132', '176', '--capture', raw, *delay)
                self.assertGreater(int(kv['skipped']), 0)
                self.assertGreater(len(frames), 5)
                indices = [round(ms / 40) for _, ms, _, _ in frames]
                got = rgb565(raw.read_bytes(), ref.shape[2], ref.shape[1])
                np.testing.assert_array_equal(got, ref[indices])

    def test_h263_pcm_due_key(self):
        # Stall across the 960 ms key with decode times on either side
        # of the old 26 ms PCM reserve threshold at 25 fps.
        path = WORK / 'h263-due-ima.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=25:duration=3',
               '-f', 'lavfi', '-i', 'sine=sample_rate=32000:duration=3',
               '-c:v', 'h263p', '-g', '12', '-bf', '0', '-q:v', '6',
               '-c:a', 'adpcm_ima_wav', str(path))
        _, ref = self.frames(path, 132, 176)
        for delay in (10, 30):
            with self.subTest(delay=delay):
                raw = WORK / f'h263-pcm-play-{delay}.raw'
                kv, _, frames = self.play(path, '--box', '132', '176', '--capture', raw,
                                          '--delay', str(delay), '--stall', '800', '225')
                self.assertGreater(int(kv['skipped']), 0)
                self.assertEqual(kv['underruns'], '0')
                self.assertGreater(len(frames), 60)
                indices = [round(ms / 40) for _, ms, _, _ in frames]
                got = rgb565(raw.read_bytes(), ref.shape[2], ref.shape[1])
                np.testing.assert_array_equal(got, ref[indices])

    def test_h263_due_key(self):
        # Stall before the 960 ms key. Decoding is fast and the normal 300 ms
        # recovery threshold is never reached, but sound keeps advancing.
        path = WORK / 'h263-due-aac.mkv'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=4',
                   '-f', 'lavfi', '-i', 'sine=sample_rate=22050:duration=4',
                   '-c:v', 'h263p', '-g', '12', '-bf', '0', '-q:v', '6',
                   '-c:a', 'aac', str(path))
        _, ref = self.frames(path, 132, 176)
        raw = WORK / 'h263-due-play.raw'
        kv, _, frames = self.play(path, '--box', '132', '176', '--capture', raw,
                                  '--stall', '800', '260')
        for stage in ('key', 'inter', 'receive', 'demux', 'audio', 'rgb', 'refill'):
            data = kv['stages'][stage]
            self.assertGreater(int(data['n']), 0)
            self.assertLessEqual(int(data['p95_le_us']), int(data['max_us']))
            self.assertLessEqual(int(data['max_us']), int(data['total_us']))
        self.assertGreater(int(kv['skipped']), 0)
        self.assertEqual(kv['underruns'], '0')
        self.assertGreater(len(frames), 85)
        indices = [round(ms / 40) for _, ms, _, _ in frames]
        got = rgb565(raw.read_bytes(), ref.shape[2], ref.shape[1])
        np.testing.assert_array_equal(got, ref[indices])

    def test_mpeg4_recovery(self):
        # Just over budget at 25 fps. Waiting for twelve timely references
        # after a stall can suppress another 24 B-frames with this pattern.
        for codec in ('mpeg4', 'mpeg2video', 'mpeg1video'):
            with self.subTest(codec=codec):
                path = WORK / f'pace-{codec}-b.mp4'
                if not path.exists():
                    ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=6',
                           '-f', 'lavfi', '-i', 'sine=sample_rate=44100:duration=6', '-c:v', codec,
                           '-g', '12', '-bf', '2', '-b:v', '380k', '-c:a', 'aac', '-b:a', '80k',
                           str(path))
                kv, _, frames = self.play(path, '--delay', '43', '--limit', '9000')
                self.assertEqual(kv['underruns'], '0')
                self.assertGreater(len(frames), 85)
                rate = int(kv['out_rate'])
                self.assertAlmostEqual(int(kv['out_frames']) / rate, 6.0, delta=0.2)
                late = [played * 1000 / rate - ms for _, ms, played, _ in frames]
                self.assertLess(max(late), 200)
                self.assertLess(float(np.median(np.abs(late))), 80)

    def test_hevc_reorder_delay(self):
        # At 180 ms per picture, waiting for two more pictures after a jump
        # costs more than the full 480 ms between keys.
        path = WORK / 'pace-hevc-b.mp4'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=6',
                   '-f', 'lavfi', '-i', 'sine=duration=6', '-c:v', 'libx265',
                   '-x265-params', 'pools=none:frame-threads=1:log-level=error:scenecut=0',
                   '-g', '12', '-bf', '3', '-c:a', 'aac', str(path))
        kv, _, frames = self.play(path, '--delay', '180', '--limit', '9000')
        self.assertEqual(kv['underruns'], '0')
        self.assertGreater(int(kv['position_ms']), 5500)
        shown = [ms for _, ms, _, _ in frames]
        self.assertGreaterEqual(len(set(shown).intersection(range(0, 6000, 480))), 9, shown)
        self.assertTrue(all(a < b for a, b in zip(shown, shown[1:])), shown)
        rate = int(kv['out_rate'])
        late = [played * 1000 / rate - ms for _, ms, played, _ in frames[1:]]
        self.assertLess(max(late), 330)

    def test_h264_pacing(self):
        # Six seconds of QVGA at 25 fps. The first case is near 3 decoded frames/s.
        # Reordered pictures cover a short stall, a reorder delay beyond the
        # allowed lead, and a three-second gap with no safe restart point.
        # The slowest long-GOP case can drain delayed pictures on overload.
        for gop, bframes, delay in ((10, 0, 280), (25, 0, 90), (25, 3, 130), (25, 3, 210),
                                    (75, 3, 130), (75, 3, 210)):
            with self.subTest(gop=gop, delay=delay):
                path = WORK / f'pace-{gop}-{bframes}.mp4'
                if not path.exists():
                    ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=6',
                           '-f', 'lavfi', '-i', 'sine=duration=6', '-c:v', 'libx264',
                           '-g', str(gop), '-bf', str(bframes), '-sc_threshold', '0',
                           '-c:a', 'aac', str(path))
                kv, _, frames = self.play(path, '--delay', str(delay), '--limit', '9000')
                self.assertEqual(kv['underruns'], '0')
                rate = int(kv['out_rate'])
                self.assertAlmostEqual(int(kv['out_frames']) / rate, 6.0, delta=0.2)
                self.assertGreater(int(kv['skipped']), 40)
                self.assertGreater(int(kv['position_ms']), 5500)
                # Check against sound actually played, independent of the player's clock.
                late = [played * 1000 / rate - ms for _, ms, played, _ in frames[1:]]
                self.assertTrue(late and max(late) <= 330, late)
                shown = [ms for _, ms, _, _ in frames]
                self.assertTrue(all(a < b for a, b in zip(shown, shown[1:])), shown)
                keys = range(0, 6000, gop * 40)
                self.assertGreaterEqual(len(set(shown).intersection(keys)), max(2, len(keys) - 2),
                                        shown)
                if gop == 25 and not bframes:
                    # Restarting early must leave time for predicted pictures.
                    self.assertGreaterEqual(len(shown), 3 * len(keys), shown)
                elif gop == 25 and delay == 210:
                    # Two decodes fit the 500 ms lead, three do not. Keep useful
                    # references between keys without filling the reorder buffer.
                    self.assertGreaterEqual(len(shown), len(keys) + 2, shown)
                    self.assertLessEqual(int(kv['decoded']), 2 * len(keys) + 2)
                elif bframes:
                    # Decoding resumes within the new GOP, not just at the next key.
                    self.assertTrue(any(ms > gop * 40 and ms not in keys for ms in shown), shown)

    @unittest.skipUnless(AMRTOOL, 'needs AMRTOOL')
    def test_sync_amr(self):
        self.check_sync('amr', make_amr_clip())

    @unittest.skipUnless(AMRTOOL, 'needs AMRTOOL')
    def test_s75_camera(self):
        # The camera stores 50 AMR-NB packets before the first H.263 picture at time zero.
        path = WORK / 's75-camera.3gp'
        ffmpeg('-i', str(make_amr_clip()), '-c', 'copy', '-audio_preload', '1000000', str(path))
        self.check_sync('s75-camera', path)

    def lateness(self, wav, frames):
        """ms each shown frame came after the sound of its time: the sound's media time at the
        output from the first beep (at 500 ms)."""
        rate, onsets = beep_onsets(wav)
        self.assertTrue(onsets)
        return [500 + (played - onsets[0]) * 1000 / rate - ms
                for _t, ms, played, _l in frames if ms >= 500]

    def test_drops_keep_the_sound(self):
        # 70 ms a frame against 40 ms: the decoder can't keep up and falls back to key frames.
        path = make_clip('mp4-h264-baseline-aac', seconds=4, size='176x144', flashes=True)
        kv, wav, frames = self.play(path, '--delay', '70', name='slow')
        self.assertEqual(kv['sound'], '1')
        self.assertEqual(kv['underruns'], '0')
        self.assertGreater(int(kv['dropped']) + int(kv['skipped']), 20)
        late = self.lateness(wav, frames)
        self.assertGreaterEqual(len(late), 2)
        self.assertTrue(all(abs(x) <= 250 for x in late), late)
        self.assertLessEqual(float(np.median(np.abs(late))), 100, late)
        # The sound plays whole: 4 s at the output rate, give or take a block.
        self.assertAlmostEqual(int(kv['out_frames']) / int(kv['out_rate']), 4.0, delta=0.15)
        # In real time: the last frame shown near the end.
        self.assertGreater(frames[-1][0], 3500)

    def test_pcm_block_as_large_as_feed(self):
        # 32768 samples x two channels x two bytes fill the 128 KiB ring,
        # even before its WAV header and the decoder's look-back.
        path = WORK / 'large-block.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'color=black:size=176x144:rate=15:duration=3',
               '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=44100:duration=3',
               '-c:v', 'mpeg4', '-c:a', 'flac', '-ac', '2', '-sample_fmt', 's16',
               '-frame_size', '32768', str(path))
        kv, _, _ = self.play(path, '--limit', '10000')
        self.assertEqual(kv['sound_at_end'], '1')
        self.assertEqual(kv['underruns'], '0')
        self.assertEqual(kv['out_rate'], '44100')
        self.assertAlmostEqual(int(kv['out_frames']) / 44100, 3, delta=0.05)

    def test_sound_gains_channels(self):
        # Mono FLAC blocks, then 7.1 ones of the same length. The feed was opened for mono: a
        # new one takes the rest, mixed down.
        parts = []
        for ch, layout in ((1, 'mono'), (8, '7.1')):
            parts.append(WORK / f'gain{ch}.mka')
            ffmpeg('-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=32000:duration=1',
                   '-af', f'aformat=channel_layouts={layout}', '-c:a', 'flac', '-sample_fmt',
                   's32', '-frame_size', '4096', str(parts[-1]))
        (WORK / 'gain.txt').write_text(''.join(f'file {p.name}\n' for p in parts))
        path = WORK / 'gain.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=10:duration=2',
               '-f', 'concat', '-i', str(WORK / 'gain.txt'), '-map', '0:v', '-map', '1:a',
               '-c:v', 'mpeg4', '-c:a', 'copy', str(path))
        kv, _, frames = self.play(path, '--limit', '10000')
        self.assertEqual((kv['sound'], kv['sound_at_end'], kv['state']), ('1', '1', '2'))
        self.assertGreaterEqual(len(frames), 18)
        self.assertAlmostEqual(int(kv['out_frames']) / int(kv['out_rate']), 2, delta=0.4)

    def test_sound_changes_channels(self):
        # A broadcast's AC-3 goes from stereo to mono and back: each part has its sound.
        for a, b in ((2, 1), (1, 2)):
            with self.subTest(f'{a} to {b}'):
                parts = [self.part(f'ch-{ch}-{at}', 4, 48000, at, 'ac3', channels=ch)
                         for ch, at in ((a, 0), (b, 4))]
                self.check_joined(f'channels-{a}{b}', self.joined(f'channels-{a}{b}', *parts), 8,
                                  shown=0.8)

    def test_one_damaged_sound_block(self):
        # One AC-3 frame whose header says mono in a stereo track: only its sound is missing.
        # The picture starts after the sound here, on the sound's clock.
        whole = WORK / 'ac3-whole.vob'
        ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=176x144:rate=25:duration=4',
               '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=48000:duration=4',
               '-c:v', 'mpeg2video', '-bf', '2', '-c:a', 'ac3', '-ac', '2', '-f', 'vob', str(whole))
        data = whole.read_bytes()
        at = [i for i in range(len(data) - 8) if data[i:i + 2] == b'\x0b\x77']
        at = [i for i in at if data[i + 4:i + 6] == data[at[0] + 4:at[0] + 6]]
        self.assertGreater(len(at), 100)
        good = self.play(whole, '--limit', '15000')[2]
        for part in (0.02, 0.2, 0.6):
            with self.subTest(part):
                bad, i = bytearray(data), at[int(len(at) * part)] + 6
                self.assertEqual(bad[i] >> 5, 2)
                bad[i] = (bad[i] & 0x1F) | 1 << 5
                path = WORK / 'ac3-bad.vob'
                path.write_bytes(bad)
                kv, _, frames = self.play(path, '--limit', '15000', name='ac3-bad')
                self.assertEqual((kv['sound_at_end'], kv['state']), ('1', '2'))
                self.assertGreater(len(frames), len(good) * 0.8)
                self.assertAlmostEqual(frames[-1][1], good[-1][1], delta=100)
                self.assertAlmostEqual(int(kv['out_frames']) / 48000, 4, delta=0.15)

    def late_picture(self, name, start, codec):
        """A clip whose picture starts `start` s after its sound and lasts 1 s."""
        path = WORK / f'{name}.mkv'
        ffmpeg('-f', 'lavfi', '-i', f'anoisesrc=r=32000:a=0.2:d={start + 1}',
               '-itsoffset', str(start), '-f', 'lavfi', '-i',
               'testsrc2=size=176x144:rate=10:duration=1', '-map', '1:v', '-map', '0:a',
               '-c:v', 'mpeg4', *codec, str(path))
        return path

    def test_picture_long_after_sound(self):
        # M15: the sound before the picture is more than the read-ahead holds (256 KiB, 2 s).
        path = self.late_picture('late', 9, ['-c:a', 'pcm_s16le', '-ac', '2'])
        kv, _, frames = self.play(path, '--limit', '20000')
        self.assertEqual(kv['underruns'], '0')
        self.assertAlmostEqual(int(kv['out_frames']) / int(kv['out_rate']), 10, delta=0.2)
        self.assertGreaterEqual(len(frames), 9)
        rate = int(kv['out_rate'])
        late = [played * 1000 / rate - ms for _, ms, played, _ in frames]
        self.assertLess(float(np.median(np.abs(late))), 100, late)

    def test_sound_stolen_before_late_picture(self):
        # The queued sound must not keep the picture from being read once audiod is taken.
        path = self.late_picture('late-steal', 9, ['-c:a', 'pcm_s16le', '-ac', '2'])
        thief = WORK / 'late-thief.wav'
        ffmpeg('-f', 'lavfi', '-i', 'sine=frequency=880:duration=1', str(thief))
        kv, _, frames = self.play(path, '--steal', '1000', thief, '--limit', '20000')
        self.assertEqual(kv['sound_at_end'], '0')
        self.assertGreaterEqual(len(frames), 9)

    def test_sound_tail_with_full_feed(self):
        # With just one picture, the demuxer reaches EOF before audiod starts.
        # The 160 kB MP3 stream exceeds the 128 KiB feed. Play its queued tail too.
        path = WORK / 'sound-tail.mkv'
        ffmpeg('-f', 'lavfi', '-i', 'color=black:size=176x144:rate=1:duration=1',
               '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=44100:duration=4',
               '-c:v', 'mpeg4', '-c:a', 'libmp3lame', '-ac', '2', '-b:a', '320k', str(path))
        kv, _, _ = self.play(path)
        self.assertEqual(kv['sound_at_end'], '1')
        self.assertEqual(kv['underruns'], '0')
        self.assertAlmostEqual(int(kv['out_frames']) / int(kv['out_rate']), 4, delta=0.12)

    def test_seek(self):
        path = make_clip('mp4-h264-baseline-aac', seconds=4, size='176x144', flashes=True)
        kv, wav, frames, errs = self.check_sync('seek', path, '--seek', '2000', flashes=2)
        # Opening may show a picture before the seek is queued. Check the first key frame
        # at or before 2 s: one each second, or x264's scene cut at a flash.
        after = [f for f in frames if f[1] >= 1000]
        self.assertTrue(1000 <= after[0][1] <= 2000, after[0])
        self.assertAlmostEqual(int(kv['out_frames']) / int(kv['out_rate']),
                               4.0 - after[0][1] / 1000, delta=0.25)

    def test_pause(self):
        path = make_clip('mp4-h264-baseline-aac', seconds=4, size='176x144', flashes=True)
        kv, wav, frames, errs = self.check_sync('pause', path, '--pause', '1000', '800',
                                                flashes=3)
        self.assertGreater(frames[-1][0], 4500)
        line, = kv['summaries']
        self.assertTrue(line.startswith('video summary: end '), line)
        self.assertNotIn(path.name, line)
        fields = dict(x.split('=') for x in line.split() if '=' in x)
        timing, = kv['timings']
        self.assertNotIn(path.name, timing)
        timing = dict(x.split('=') for x in timing.split() if '=' in x)
        self.assertEqual(timing['audio'], 'AAC')
        self.assertGreater(int(timing['hz']), 0)
        self.assertGreater(int(timing['channels']), 0)
        self.assertLessEqual(int(timing['very_late']), int(timing['late']))
        self.assertLessEqual(int(timing['late']), int(fields['decoded']))
        self.assertEqual(fields['segments'], '2')
        self.assertEqual(fields['ui'], '0')  # this client takes no UI frames
        ms = int(fields['ms'])
        # The playing time on the host's clock without the pause: from vidtool's own timeline
        # (its play, pause and resume, the last frame shown), not 4 s, which a loaded host
        # stretches.
        marks = dict(line.split() for line in (WORK / 'pause.log').read_text().splitlines()
                     if line[:2] in ('P ', 'R '))
        played = frames[-1][0] - (int(marks['R']) - int(marks['P']))
        self.assertAlmostEqual(ms, played, delta=150)
        self.assertGreater(int(fields['shown']), 0)
        self.assertAlmostEqual(float(fields['shown_fps']), 1000 * int(fields['shown']) / ms,
                               delta=0.0051)
        # No sound is lost or repeated over the pause.
        self.assertAlmostEqual(int(kv['out_frames']) / int(kv['out_rate']), 4.0, delta=0.15)

    def test_another_app_takes_the_sound(self):
        path = make_clip('mp4-h264-baseline-aac', seconds=4, size='176x144', flashes=True)
        music = WORK / 'music.wav'
        if not music.exists():
            ffmpeg('-f', 'lavfi', '-i', 'sine=frequency=300:duration=2', str(music))
        kv, wav, frames = self.play(path, '--steal', '1500', music, name='steal')
        # The picture plays to its end on the system clock, without sound.
        self.assertEqual(kv['sound_at_end'], '0')
        self.assertEqual(kv['state'], '2')
        self.assertGreaterEqual(frames[-1][1], 3900)
        self.assertGreater(frames[-1][0], 3500)

    def test_sound_back_after_a_call(self):
        # A call takes audiod's track while the video is paused: Play brings the sound back.
        path = make_clip('mp4-h264-baseline-aac', seconds=6, size='176x144', flashes=True)
        kv, _, frames = self.play(path, '--away', '2500', '-', name='away-call')
        self.assertEqual(kv['back_sound'], '1')
        self.assertGreater(int(kv['back_frames']), int(kv['out_rate']) // 2)
        self.assertEqual((kv['sound_at_end'], kv['state']), ('1', '2'))
        self.assertGreaterEqual(frames[-1][1], 5900)

    def test_goes_on_after_a_ringtone(self):
        # An alarm pauses the sound: the picture waits with it and both go on, unless the video
        # was paused meanwhile.
        path = make_clip('mp4-h264-baseline-aac', seconds=6, size='176x144', flashes=True)
        kv, _, frames = self.play(path, '--ring', '1500', '800', name='ring')
        self.assertEqual((kv['ring_paused'], kv['ring_on'], kv['ring_kept']), ('1', '1', '1'))
        self.assertEqual((kv['sound_at_end'], kv['state']), ('1', '2'))
        self.assertGreaterEqual(frames[-1][1], 5900)

    def test_play_leaves_music_alone(self):
        # Music started while the video was paused plays on; once it has stopped, Play brings the
        # video's sound back.
        path = make_clip('mp4-h264-baseline-aac', seconds=6, size='176x144', flashes=True)
        music = WORK / 'away-music.wav'
        ffmpeg('-f', 'lavfi', '-i', 'sine=frequency=300:duration=20', str(music))
        kv, _, frames = self.play(path, '--away', '1500', music, name='away-music')
        self.assertEqual((kv['away_sound'], kv['away_kept']), ('0', '1'))
        self.assertEqual(kv['back_sound'], '1')
        self.assertEqual((kv['sound_at_end'], kv['state']), ('1', '2'))
        self.assertGreaterEqual(frames[-1][1], 5900)

    def part(self, name, seconds, rate, offset, codec='aac', gop=25, ext='ts', channels=1):
        """A part of a joined MPEG stream, flashing and beeping, its times from offset s."""
        path = WORK / f'{name}.{ext}'
        ffmpeg('-f', 'lavfi', '-i',
               f'color=black:s=176x144:r=25:d={seconds},format=yuv420p,'
               "drawbox=c=white:t=fill:enable='between(mod(t\\,1)\\,0.5\\,0.535)'",
               '-f', 'lavfi', '-i',
               "aevalsrc='if(between(mod(t\\,1)\\,0.5\\,0.55)\\,0.8*sin(2*PI*1000*t)\\,0)'"
               f':s={rate}:d={seconds}', '-c:v', 'libx264' if ext == 'ts' else 'mpeg2video',
               '-g', str(gop), '-sc_threshold', '0', '-c:a', codec, '-ar', str(rate), '-ac', str(channels),
               '-output_ts_offset', str(offset), str(path))
        return path

    def joined(self, name, *parts):
        path = WORK / f'{name}{parts[0].suffix}'
        path.write_bytes(b''.join(p.read_bytes() for p in parts))
        return path

    def check_joined(self, name, path, seconds, shown=0.9):
        """Every flash of the clip is shown with its beep, and the picture plays to the end."""
        kv, wav, frames = self.play(path, '--limit', str(seconds * 2000 + 10000), name=name)
        self.assertEqual((kv['sound_at_end'], kv['state']), ('1', '2'))
        self.assertGreaterEqual(len(frames), seconds * 25 * shown)
        self.assertAlmostEqual(frames[-1][1], seconds * 1000, delta=400)
        rate, beeps = beep_onsets(wav)
        self.assertEqual(len(beeps), seconds)
        bright = [f for f in frames if f[3] > 128]
        flashes = [f for i, f in enumerate(bright) if not i or f[0] - bright[i - 1][0] > 300]
        self.assertEqual(len(flashes), seconds, flashes)
        errs = [f[2] * 1000 / rate - b * 1000 / rate for f, b in zip(flashes, beeps)]
        self.assertLess(max(map(abs, errs)), 150, errs)
        return kv

    def test_sound_format_changes(self):
        # audiod plays one format a track: at a new rate the engine opens a new one.
        for codec in ('aac', 'libmp3lame'):
            with self.subTest(codec):
                a = self.part(f'rate-a-{codec}', 4, 44100, 0, codec)
                b = self.part(f'rate-b-{codec}', 6, 48000, 4, codec)
                path = self.joined(f'rates-{codec}', a, b)
                kv, _, frames = self.play(path, '--limit', '25000', name=f'rates-{codec}')
                self.assertEqual((kv['sound_at_end'], kv['state']), ('1', '2'))
                self.assertAlmostEqual(frames[-1][1], 10000, delta=400)
                self.assertGreaterEqual(len(frames), 225)
                self.assertAlmostEqual(int(kv['out_frames']) / int(kv['out_rate']), 10, delta=1)

    def test_times_start_again(self):
        # Two recordings joined: the second one's times start at 0 again.
        for ext, codec in (('ts', 'aac'), ('mpg', 'ac3')):
            with self.subTest(ext):
                a = self.part('again-a', 4, 44100, 0, codec, ext=ext)
                b = self.part('again-b', 6, 44100, 0, codec, ext=ext)
                self.check_joined(f'again-{ext}', self.joined('again', a, b), 10)

    def test_times_jump(self):
        a, b = self.part('jump-a', 4, 44100, 0), self.part('jump-b', 6, 44100, 5000)
        self.check_joined('jump', self.joined('jump', a, b), 10)

    def test_paused_seek_long_gop(self):
        # A transport stream's seek can land just after a key frame: the next one is 250 on.
        path = self.part('longgop', 30, 44100, 0, gop=250)
        kv, _, _ = self.play(path, '--pseek', '12500', name='longgop')
        self.assertGreaterEqual(int(kv['pseek_shown']), 1)

    # --- Damaged files ----------------------------------------------------------------------

    def test_failed_video_stops_the_sound(self):
        # Zeroed packets in the middle: the picture fails while audiod still holds sound.
        whole = WORK / 'hole-whole.mp4'
        ffmpeg('-f', 'lavfi', '-i', 'testsrc2=s=320x240:r=25:d=30', '-f', 'lavfi', '-i',
               'sine=880:r=44100:d=30', '-c:v', 'libx264', '-g', '50', '-bf', '0', '-b:v', '300k',
               '-c:a', 'aac', '-b:a', '96k', str(whole))
        data = bytearray(whole.read_bytes())
        a, b = len(data) * 4 // 10, len(data) * 6 // 10
        data[a:b] = bytes(b - a)
        path = WORK / 'hole.mp4'
        path.write_bytes(data)
        kv, _, _ = self.play(path, '--limit', '40000', name='hole')
        self.assertEqual(kv['state'], '3')
        self.assertNotEqual(kv['audiod_state'], '1')

    def survive(self, path):
        r, _ = run('frames', path, WORK / 'damaged.raw', timeout=120)
        self.assert_clean(r)
        return r

    def test_cut_short(self):
        for name in ('mp4-h264-high-aac', 'avi-xvid-mp3', 'flv-h264-aac', 'mkv-vp8-mp3',
                     '3gp-h263-aac', 'mov-mjpeg-adpcm'):
            data = make_clip(name).read_bytes()
            for frac in (0.02, 0.1, 0.5, 0.9, 0.999):
                with self.subTest(name, frac=frac):
                    cut = WORK / f'cut{Path(name).suffix or ""}.{PAIRS[name][0]}'
                    cut.write_bytes(data[:int(len(data) * frac)])
                    self.survive(cut)

    def test_fuzz_each_demuxer(self):
        rng = random.Random(77)
        n = int(os.environ.get('FW89_VIDEO_FUZZ', '25'))
        for name in ('mp4-h264-high-aac', 'avi-xvid-mp3', 'flv-sorenson-mp3', 'mkv-vp8-mp3',
                     '3gp-mpeg4-aac', 'avi-mjpeg-pcm', 'ts-h264-aac', 'mpg-mpeg2-ac3',
                     'ogv-theora-vorbis', 'mkv-h264-opus', 'mp4-hevc-aac'):
            data = make_clip(name, seconds=1).read_bytes()
            for i in range(n):
                b = bytearray(data)
                # Headers and indexes are where demuxers trust lengths: hit the start and end
                # harder than the middle.
                for _ in range(rng.randint(1, 12)):
                    region = rng.choice((min(len(b), 4096), len(b)))
                    at = rng.randrange(region) if rng.random() < 0.7 else \
                        len(b) - 1 - rng.randrange(min(len(b), 4096))
                    b[at] = rng.randrange(256)
                path = WORK / f'fuzz.{PAIRS[name][0]}'
                path.write_bytes(bytes(b))
                with self.subTest(name, i=i):
                    self.survive(path)


if __name__ == '__main__':
    unittest.main()
