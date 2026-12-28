#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Video playback benchmark in the emulator (doc/video.md, "Benchmark set").

  test/emu/video_bench.py --board el71|s75 [--name N] [--no-build] [--clips A,B,...]
                          [--speed-set | --phone-set | --el71-set | --el71-fast | --el71-sustain | --el71-hq | --el71-h264]
                          [--h263-set | --files F,...] [--full] [--compact] [--smooth] [--direct] [--profile] [--interval S] [--top N] [--json OUT]
                          [--no-memory-timing] [--dsp-decoders N] [--list]

Makes the benchmark clips with the host's ffmpeg (synthetic sources only, cached in
build/video-bench/clips), puts them on a FAT32 card, boots the debug image with
PMB887X_MEMORY_TIMING=1 and plays each clip to its end. For each clip it prints one line:

  bench: CLIP ui=<pictures> decoded=<n> dropped=<n> skipped=<n> ms=<active> ui_fps=<f>
         busy_ms=<ARM busy> busy_pct=<n> aac_dsp_frames=<n, since boot> conv_us=<avg>
         direct_us=<avg>

ui, decoded, dropped, skipped and ms are the engine's own "video summary" (doc/video.md,
"Playback measurement"); busy_ms is "fw89 cpu-info" over the same play. Every time is the phone's
clock. For a phone ARM running 3-4 times slower, aim for 25-33% busy as a first estimate.
Panel transfer time, DSP work and scheduling make this an approximation.

After it, for H.263, the engine's own stage times as "stage: CLIP" lines: milliseconds a decoded
picture (and each time), so that the account of a phone's log and the emulator's compare.

--profile samples the guest PC through the QEMU monitor every --interval seconds of host time
while each clip plays and prints the hottest functions of the debug ELF (`prof: CLIP pct name`).
The PC is the one QEMU last stored, so it is resolved to functions only (doc/video.md).
--full starts in full screen (landscape pictures turned a quarter on the EL71).
--smooth requests lower-resolution decoding where possible.
--speed-set uses the matched 320 and 160 wide clips from doc/video.md.
--phone-set compares small Microsoft Video 1 encodes with mono AAC and IMA ADPCM.
--el71-set converts the same HEVC input to 320x240 at several rates. Use with --full.
--el71-fast compares native and phone-rotated MS Video 1 at 25 fps with IMA and AAC.
--el71-sustain runs two minutes per clip, with three bursts of noise. Use --full --timeout 320.
--el71-hq compares H.263+ at 25 fps with and without pre-rotation, then at lower rates.
--clips hq-30.mkv --full tests 900 H.263+ pictures at 30 fps with 32 kHz IMA audio.
--el71-h264 compares panel-oriented H.264 at 12, 25, 15, 10 and 8 fps. Use with --full.
--clips ms-audio.mkv raises the MS Video 1 data rate after 61 seconds. Use --timeout 320.
--direct enables the S75 player's experimental direct display for this session.
--h263-set plays 6 seconds each of the H.263 sizes and rates a phone's logs showed, under a minute.
--files plays your own files instead.
--dsp-decoders N boots with `audio.dsp_decoders = N` (/data/fw89var/fw89-test.cfg): 0 keeps the
soundtrack on the ARM, for the DSP's share of the busy time (D108, D122).
"""
import argparse
import bisect
import collections
import hashlib
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import uidemo  # noqa: E402
import video_test  # noqa: E402

CLIP_DIR = ROOT / 'build/video-bench/clips'
OUTSIDE = '<outside linked code>'

# A moving crop of the test pattern with light temporal noise: whole-frame motion and coded
# residuals, like a hand-held camera, from synthetic sources only.
CAM = ("testsrc2=size=480x360:rate={rate}:duration={dur},"
       "crop={w}:{h}:'abs(mod(n*5,480-{w})-(480-{w})/2)':'abs(mod(n*3,360-{h})-(360-{h})/2)',"
       "noise=alls=5:allf=t")
TONE = "sine=frequency=440:sample_rate={sr}:duration={dur}"
STEREO = "aevalsrc=0.25*sin(2*PI*440*t)|0.25*sin(2*PI*660*t):s={sr}:d={dur}"

# name: (video source size, rate, video options, sound source, sample rate, sound options)
CLIPS = {
    # The formats doc/video.md recommends for these phones, then the heavier common ones.
    'm4v-qvga-aac.mp4': ((320, 240), 25, ['-c:v', 'mpeg4', '-b:v', '450k', '-g', '25', '-bf', '0'],
                         STEREO, 44100, ['-c:a', 'aac', '-b:a', '96k']),
    'm4v-qvga-mp3.avi': ((320, 240), 25, ['-c:v', 'mpeg4', '-vtag', 'XVID', '-b:v', '450k', '-g', '25',
                                          '-bf', '0'],
                         STEREO, 44100, ['-c:a', 'libmp3lame', '-b:a', '128k']),
    'm4v-qvga-bf.avi': ((320, 240), 25, ['-c:v', 'mpeg4', '-vtag', 'XVID', '-b:v', '450k', '-g', '50',
                                         '-bf', '2'],
                        STEREO, 44100, ['-c:a', 'libmp3lame', '-b:a', '128k']),
    'm4v-qvga-bf.mp4': ((320, 240), 25, ['-c:v', 'mpeg4', '-b:v', '450k', '-g', '50', '-bf', '2'],
                        STEREO, 44100, ['-c:a', 'aac', '-b:a', '96k']),
    'h263-qcif-aac.3gp': ((176, 144), 15, ['-c:v', 'h263', '-b:v', '128k', '-g', '15'],
                          TONE, 22050, ['-c:a', 'aac', '-b:a', '32k', '-ac', '1']),
    'h264-bl-qvga-aac.mp4': ((320, 240), 25, ['-c:v', 'libx264', '-profile:v', 'baseline',
                                              '-preset', 'fast', '-b:v', '400k', '-g', '25',
                                              '-sc_threshold', '0'],
                             STEREO, 44100, ['-c:a', 'aac', '-b:a', '96k']),
    'h264-main-qvga-aac.mp4': ((320, 240), 25, ['-c:v', 'libx264', '-profile:v', 'main',
                                                '-preset', 'medium', '-b:v', '400k', '-g', '50',
                                                '-bf', '2'],
                               STEREO, 44100, ['-c:a', 'aac', '-b:a', '96k']),
    'mjpeg-qqvga-pcm.avi': ((160, 120), 25, ['-c:v', 'mjpeg', '-strict:v', 'unofficial', '-q:v', '7'],
                            TONE, 22050, ['-c:a', 'pcm_s16le', '-ac', '1']),
    'msv1-320x180-aac.mkv': ((320, 180), 25, ['-c:v', 'msvideo1', '-pix_fmt', 'rgb555le'],
                             TONE, 32000, ['-c:a', 'aac', '-ac', '1', '-b:a', '48k']),
}
DURATION = 10
MS_AUDIO = 'ms-audio.mkv'

# Encode both sizes from the same moving crop, with the same sound and GOP.
SPEED_CAM = (CAM.replace('{w}', '320').replace('{h}', '240')
             + ',scale={w}:{h}:flags=lanczos,setsar=1')
SPEED_CLIPS = {}
for encoder, options in [
    ('mp4v', 'mpeg4 -q:v 5 -bf 0'),
    ('h263p', 'h263p -q:v 5'),
    ('avc', 'libx264 -profile:v baseline -crf 24 -preset fast -sc_threshold 0'),
    ('fast', 'libx264 -profile:v baseline -crf 24 -preset fast -sc_threshold 0 -tune fastdecode'),
    ('mjpeg', 'mjpeg -strict:v unofficial -q:v 9'),
    ('msv1', 'msvideo1 -pix_fmt rgb555le'),
    ('mp2v', 'mpeg2video -q:v 5 -bf 0'),
    ('vp8', 'libvpx -b:v 0 -crf 28 -auto-alt-ref 0'),
    ('hevc', 'libx265 -preset fast -crf 26 -x265-params pools=none:log-level=error:bframes=0:scenecut=0'),
]:
    for width, height in [(320, 240), (160, 120)]:
        SPEED_CLIPS[f'{encoder}{width}.mkv'] = (
            (width, height), 25, ['-c:v', *options.split(), '-g', '25'],
            TONE, 32000, ['-c:a', 'aac', '-ac', '1', '-b:a', '48k'])


PHONE_CLIPS = {
    f'p{w}-{fps}.mkv': ((w, w * 3 // 4), fps, ['-c:v', 'msvideo1', '-pix_fmt', 'rgb555le',
                                             '-g', str(fps)],
                       TONE, 32000, ['-c:a', 'aac', '-ac', '1', '-b:a', '48k'])
    for w, fps in [(128, 12), (128, 10), (128, 8), (96, 10), (96, 8), (160, 12)]
}
for width, rate in [(128, 10), (96, 8)]:
    size, fps, enc, tone, sr, _ = PHONE_CLIPS[f'p{width}-{rate}.mkv']
    PHONE_CLIPS[f'p{width}-{rate}-ima.mkv'] = (
        size, fps, enc, tone, sr, ['-c:a', 'adpcm_ima_wav', '-ac', '1'])


# H.263 at the sizes and rates of the phone's logs, at a camera's data rates.
def h263_clip(w, h, fps, kbps, sar='1/1', sound=('-c:a', 'adpcm_ima_wav')):
    return ((w, h), fps, ['-vf', f'setsar={sar}', '-c:v', 'h263p', '-b:v', f'{kbps}k', '-g', str(fps)],
            TONE, 32000 if sound[1] != 'aac' else 22050, [*sound, '-ac', '1'])


H263_AAC = ('-c:a', 'aac', '-b:a', '32k')
H263_CLIPS = {
    'h263-240x320-25-ima.mkv': h263_clip(240, 320, 25, 1300),
    'h263-240x320-25-aac.mkv': h263_clip(240, 320, 25, 700, sound=H263_AAC),
    'h263-180x320-15-ima.mkv': h263_clip(180, 320, 15, 1100),
    'h263-320x240-25-aac.mkv': h263_clip(320, 240, 25, 900, sar='4/3', sound=H263_AAC),
    'h263-132x176-25-aac.mkv': h263_clip(132, 176, 25, 400, sound=H263_AAC),
}

EL71_CLIPS = {f'el71-{rate}.mkv': rate for rate in (12, 10, 8, 6)}
FAST_CLIPS = {'fast-ima.mkv': [], 'fast-ima-landscape.mkv': ['--no-rotate'],
              'fast-aac.mkv': ['--audio', 'aac'],
              'fast-aac-landscape.mkv': ['--audio', 'aac', '--no-rotate']}
HQ30_SRC = 'hq-30-source.mkv'
SUSTAIN_SRC = 'sustain-source.mkv'
SUSTAIN_CLIPS = {'sustain-25.mkv': [], 'sustain-landscape.mkv': ['--no-rotate'],
                 'sustain-15.mkv': ['--fps', '15'], 'sustain-12.mkv': ['--fps', '12']}
HQ_CLIPS = {'hq-landscape.mkv': ['--no-rotate'], 'hq-25.mkv': [],
            'hq-20.mkv': ['--fps', '20'], 'hq-15.mkv': ['--fps', '15']}
AVC_CLIPS = {f'EL71-AVC-{rate}.mkv': [] if rate == 12 else ['--fps', str(rate)]
             for rate in (12, 25, 15, 10, 8)}
CONVERTED = {**{name: ['el71', '--fps', str(rate)] for name, rate in EL71_CLIPS.items()},
             **{name: ['el71-fast', *options] for name, options in {**FAST_CLIPS, **SUSTAIN_CLIPS}.items()},
             'hq-30.mkv': ['el71-hq', '--fps', '30', '--no-pad', '--h263-q', '10', '--audio', 'ima'],
             **{name: ['el71-hq', *options] for name, options in HQ_CLIPS.items()},
             **{name: ['el71-h264', *options] for name, options in AVC_CLIPS.items()}}


def conversion_source(name):
    if name == 'hq-30.mkv':
        return HQ30_SRC
    return SUSTAIN_SRC if name in SUSTAIN_CLIPS else 'hevc320.mkv'


def recipe(name):
    if name == HQ30_SRC:
        return ['-f', 'lavfi', '-i', 'testsrc2=size=320x180:rate=30:duration=30',
                '-f', 'lavfi', '-i', 'sine=sample_rate=32000:duration=30',
                '-threads:v', '1', '-c:v', 'ffv1', '-c:a', 'flac']
    if name == SUSTAIN_SRC:
        # Keep the same pictures for all rates. Stress card reads for five
        # seconds at the end of each 40-second interval.
        return ['-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=120,'
                r'noise=alls=28:allf=t:enable=gte(mod(t\,40)\,35)',
                '-f', 'lavfi', '-i', TONE.format(sr=32000, dur=120),
                '-threads:v', '2', '-c:v', 'ffv1', '-c:a', 'pcm_s16le']
    if name == MS_AUDIO:
        # The video queue holds less than an 8 KiB audio refill after the transition.
        return ['-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=76,'
                r'noise=alls=45:allf=t:enable=gte(t\,61)',
                '-f', 'lavfi', '-i', TONE.format(sr=32000, dur=76),
                '-threads:v', '1', '-c:v', 'msvideo1', '-pix_fmt', 'rgb555le', '-g', '25',
                '-c:a', 'aac', '-b:a', '48k']
    if name in CONVERTED:
        return ['tools/video/convert.py', '--preset', *CONVERTED[name],
                conversion_source(name), name]
    if name in PHONE_CLIPS:
        clips, cam, dur = PHONE_CLIPS, SPEED_CAM, 8
    elif name in SPEED_CLIPS:
        clips, cam, dur = SPEED_CLIPS, SPEED_CAM, 8
    elif name in H263_CLIPS:
        clips, cam, dur = H263_CLIPS, SPEED_CAM, 6
    else:
        clips, cam, dur = CLIPS, CAM, DURATION
    (w, h), rate, vopts, snd, sr, aopts = clips[name]
    pix = [] if '-pix_fmt' in vopts else ['-pix_fmt', 'yuv420p']
    return ['-f', 'lavfi', '-i', cam.format(rate=rate, dur=dur + 1, w=w, h=h),
            '-f', 'lavfi', '-i', snd.format(sr=sr, dur=dur),
            '-t', str(dur), '-threads:v', '1', *vopts, *pix, '-flags:v', '+bitexact',
            *aopts, '-shortest']


def make_clips(names):
    CLIP_DIR.mkdir(parents=True, exist_ok=True)
    for name in names:
        if name in CONVERTED:
            make_clips([conversion_source(name)])
            continue
        args = recipe(name)
        stamp = hashlib.sha256(json.dumps(args).encode()).hexdigest()[:16]
        out, tag = CLIP_DIR / name, CLIP_DIR / f'{name}.recipe'
        if out.exists() and tag.exists() and tag.read_text() == stamp:
            continue
        video_test.ff(*args, out)
        tag.write_text(stamp)


def symbols(elf):
    sections = subprocess.run(['arm-none-eabi-objdump', '-h', '-w', str(elf)],
                              capture_output=True, text=True, check=True).stdout
    code = []
    for line in sections.splitlines():
        f = line.split()
        if len(f) > 7 and 'CODE' in f[7:]:
            start = int(f[3], 16)
            code.append((start, start + int(f[2], 16)))
    out = subprocess.run(['arm-none-eabi-nm', '-n', str(elf)], capture_output=True, text=True,
                         check=True).stdout
    addrs, names = [], []
    for line in out.splitlines():
        p = line.split(' ', 2)
        if len(p) == 3 and p[1] in 'tTwW' and not p[2].startswith('$'):
            addr = int(p[0], 16)
            if any(s <= addr < e for s, e in code):
                addrs.append(addr)
                names.append(p[2])
    for _, end in code:
        i = bisect.bisect_left(addrs, end)
        addrs.insert(i, end)
        names.insert(i, OUTSIDE)
    return addrs, names


class Monitor:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX)
        self.s.settimeout(10)
        self.s.connect(str(path))
        self.read()

    def read(self):
        buf = b''
        while not buf.endswith(b'(qemu) '):
            chunk = self.s.recv(65536)
            if not chunk:
                break
            buf += chunk
        return buf.decode(errors='replace')

    def pc(self, pause=True):
        """QEMU stores the PC only at TB exits and indirect branches, so a running read charges
        leaf code to its caller. Stopping the VM exits at a TB boundary with the exact PC; the
        phone's clock stops with it."""
        if pause:
            self.s.sendall(b'stop\n')
            self.read()
        self.s.sendall(b'info registers\n')
        regs = self.read()
        if pause:
            self.s.sendall(b'cont\n')
            self.read()
        m = re.search(r'R15=([0-9a-f]{8})', regs)
        return int(m.group(1), 16) if m else None

    def close(self):
        self.s.close()


def fields(line):
    return dict(x.split('=', 1) for x in line.split() if '=' in x)


def stage_lines(clip, text, decoded):
    """The engine's stage times as milliseconds a decoded picture; {} without any."""
    out = {}
    for m in re.finditer(r'video stage: (\w+) ([^\r\n]*)', text):
        f = fields(m.group(2))
        n, us = int(f['n']), int(f['total_us'])
        if n:
            out[m.group(1)] = {'n': n, 'avg_us': us // n, 'max_us': int(f['max_us']),
                               'per_picture_us': us // max(decoded, 1)}
    if out:
        print(f'stage: {clip} ' + ' '.join(
            f"{k}={v['per_picture_us'] / 1000:.1f}({v['n']}x{v['avg_us'] / 1000:.1f})"
            for k, v in out.items()), flush=True)
    return out


def play(v, a, clip, elf_syms):
    name = v.name
    log = ROOT / 'build/run' / name / 'serial.log'
    st = v.open(f'/card/Videos/{clip}', wait=60)
    if not st:
        print(f'bench: {clip} did not start ({v.state()})', flush=True)
        return None
    if a.full:
        print(f"full: {clip} view={st['view']} turns={st['turns']} osd={st['osd']}", flush=True)
    v.run.cmd('cpu-info reset', r'cpu-info: reset[^\n]*\n', 20)
    v.run.cmd('gfx-stats reset', r'gfx-stats: reset[^\n]*\n', 20)
    mark = log.stat().st_size
    samples = collections.Counter()
    mon = Monitor(ROOT / 'build/run' / name / 'mon.sock') if a.profile else None
    deadline = time.monotonic() + a.timeout
    summary = None
    try:
        while time.monotonic() < deadline:
            text = log.read_bytes()[mark:].decode(errors='replace')
            m = re.search(r'video summary: (end|stop|fail)[^\n]*\n', text)
            if m:
                summary = m.group(0)
                break
            if mon:
                pc = mon.pc()
                if pc is not None:
                    samples[pc] += 1
                time.sleep(a.interval)
            else:
                time.sleep(0.5)
    finally:
        if mon:
            mon.close()
    cpu = v.run.cmd('cpu-info', r'cpu-info: running[^\n]*\n', 20) or ''
    dsp = v.run.cmd('dsp-info', r'dsp-info: aac[^\n]*\n', 20) or ''
    v.run.cmd('gfx-stats', r'gfx-stats: window[^\n]*\n', 20)
    time.sleep(0.5)
    gfx = log.read_bytes()[mark:].decode(errors='replace').replace('\r', '')
    if not summary:
        print(f'bench: {clip} no summary within {a.timeout} s', flush=True)
        return None
    f = fields(summary)
    r = {k: f.get(k) for k in ('ms', 'decoded', 'shown', 'dropped', 'skipped', 'ui', 'direct',
                               'ui_fps')}
    m = re.search(r'cpu-info: running ms=(\d+) pct=(\d+)', cpu)
    r['busy_ms'], r['busy_pct'] = (int(m.group(1)), int(m.group(2))) if m else (None, None)
    m = re.search(r'dsp-info: aac frames=(\d+)', dsp)
    r['aac_dsp_frames'] = int(m.group(1)) if m else None
    for stage in ('video_conv', 'video_copy', 'direct', 'dif', 'render'):
        sm = None
        for sm in re.finditer(rf'gfx-stats: {stage} n (\d+) total (\d+) avg (\d+)', gfx):
            pass
        if sm:
            r[f'{stage}_n'], r[f'{stage}_avg_us'] = int(sm.group(1)), int(sm.group(3))
    line = ' '.join(f'{k}={v}' for k, v in r.items() if v is not None)
    print(f'bench: {clip} {line}', flush=True)
    r['stages'] = stage_lines(clip, gfx, int(r['decoded'] or 0))
    if samples:
        addrs, names = elf_syms
        by = collections.Counter()
        for pc, c in samples.items():
            i = bisect.bisect_right(addrs, pc) - 1
            by[names[i] if i >= 0 else OUTSIDE] += c
        total = sum(samples.values())
        r['profile'] = {'samples': total, 'functions': dict(by.most_common()),
                        'pcs': {f'{pc:08x}': c for pc, c in samples.most_common()}}
        print(f'prof: {clip} {total} samples', flush=True)
        for sym, c in by.most_common(a.top):
            print(f'prof: {clip} {100 * c / total:5.1f}% {sym}', flush=True)
    return r


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument('--board', required=True, choices=['el71', 's75', 'c81'])
    p.add_argument('--base', help='fullflash (default: $FW89_FULLFLASH_<BOARD>)')
    p.add_argument('--name', help='emulator instance (default: video-bench-<board>)')
    p.add_argument('--no-build', action='store_true')
    p.add_argument('--clips', help='comma-separated clip names (default: all)')
    group = p.add_mutually_exclusive_group()
    group.add_argument('--speed-set', action='store_true', help='use matched clips at two resolutions')
    group.add_argument('--h263-set', action='store_true', help="the H.263 formats of a phone's logs")
    group.add_argument('--files', type=lambda t: [Path(p) for p in t.split(',')],
                       help='your own files, comma-separated')
    group.add_argument('--phone-set', action='store_true', help='compare small clips for slow phones')
    group.add_argument('--el71-set', action='store_true', help='compare 320x240 frame rates')
    group.add_argument('--el71-fast', action='store_true', help='compare full-screen MS Video 1 encodes')
    group.add_argument('--el71-sustain', action='store_true', help='compare two-minute EL71 clips')
    group.add_argument('--el71-hq', action='store_true', help='compare full-screen H.263+ encodes')
    group.add_argument('--el71-h264', action='store_true', help='compare full-screen H.264 encodes')
    p.add_argument('--full', action='store_true', help='play in full screen')
    p.add_argument('--smooth', action='store_true', help='prefer smoother playback')
    p.add_argument('--compact', action='store_true', help='cap the view at 160 pixels per side')
    p.add_argument('--direct', action='store_true', help='opt into direct display on S75')
    p.add_argument('--profile', action='store_true', help='sample the guest PC')
    p.add_argument('--interval', type=float, default=0.003, help='host seconds between samples')
    p.add_argument('--top', type=int, default=25)
    p.add_argument('--timeout', type=float, default=180, help='host seconds for each clip')
    p.add_argument('--json', type=Path, help='write the results here')
    p.add_argument('--no-memory-timing', action='store_true')
    p.add_argument('--dsp-decoders', type=int, choices=range(4))
    p.add_argument('--yuv', choices=['on', 'off'], help='override the board default')
    p.add_argument('--list', action='store_true', help='print the clips and their recipes')
    a = p.parse_args()
    if a.direct and (a.board != 's75' or a.yuv):
        p.error('--direct is for S75 without a global --yuv override')
    clips = PHONE_CLIPS if a.phone_set else SPEED_CLIPS if a.speed_set else CLIPS
    if a.el71_set:
        clips = EL71_CLIPS
    if a.el71_fast:
        clips = FAST_CLIPS
    if a.el71_sustain:
        clips = SUSTAIN_CLIPS
    if a.el71_hq:
        clips = HQ_CLIPS
    if a.el71_h264:
        clips = AVC_CLIPS
    if a.h263_set:
        clips = H263_CLIPS
    own = {f.name: f for f in a.files or []}
    names = list(own) if own else a.clips.split(',') if a.clips else list(clips)
    for n in names:
        if n != MS_AUDIO and not any(n in table for table in (CLIPS, SPEED_CLIPS, PHONE_CLIPS, CONVERTED,
                                                        H263_CLIPS, own)):
            p.error(f'unknown clip {n!r}')
    if a.list:
        for n in names:
            print(n, ' '.join(recipe(n)))
        return 0
    name = a.name or f'video-bench-{a.board}'
    base = a.base or os.environ.get(f'FW89_FULLFLASH_{a.board.upper()}')
    if not base:
        print(f'SKIP {a.board}: video-bench: FW89_FULLFLASH_{a.board.upper()} is not set')
        return 77
    if not a.no_memory_timing:
        os.environ['PMB887X_MEMORY_TIMING'] = '1'
    if not a.no_build:
        uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'build', '--board', a.board, '--debug'])
    if not own:
        make_clips(names)
    work = ROOT / 'build' / f'{a.board}-debug' / f'video-bench-{name}'
    (work / 'clips').mkdir(parents=True, exist_ok=True)
    for f in (work / 'clips').iterdir():
        f.unlink()
    for n in names:
        if own:
            shutil.copyfile(own[n], work / 'clips' / n)
        elif n in CONVERTED:
            # Run the current converter in this instance's private clip directory.
            tool, *options, source, out = recipe(n)
            subprocess.run([sys.executable, ROOT / tool, *options, CLIP_DIR / source,
                            work / 'clips' / out], check=True)
        else:
            os.link(CLIP_DIR / n, work / 'clips' / n)
    flash = work / 'flash.bin'
    data = []
    if a.dsp_decoders is not None:
        (work / 'data' / 'fw89var').mkdir(parents=True, exist_ok=True)
        (work / 'data' / 'fw89var' / 'fw89-test.cfg').write_text(
            f'audio.dsp_decoders = {a.dsp_decoders}\n')
        data = ['--data-dir', work / 'data', '--no-samples']
    uidemo.run([sys.executable, ROOT / 'tools/fw89.py', 'flash', '--board', a.board, '--debug',
                '--base', Path(base).resolve(), *data, '--out', flash])
    card = work / 'card.img'
    video_test.make_card(card, work / 'clips')
    elf = ROOT / f'build/{a.board}-debug/fw89-{a.board}.elf'
    syms = symbols(elf) if a.profile else None
    yuv, a.yuv = a.yuv, False
    v = video_test.Video(a, name)
    results = {}
    try:
        if not video_test.start(name, a.board, flash, card):
            print(f'FAIL {a.board}: video-bench: no boot or no card')
            return 1
        boot = (ROOT / 'build/run' / name / 'serial.log').read_text(errors='replace')
        if 'dsp: booted' not in boot:
            print(f'FAIL {a.board}: video-bench: the DSP did not start (built without '
                  f'FW89_FULLFLASH_{a.board.upper()}?), so nothing would play sound')
            return 1
        if yuv:
            v.run.cmd(f'gfx-proto yuv {yuv}', r'gfx-proto: [^\n]*\n', 10)
        if a.smooth or a.direct or a.compact or a.full:
            v.send(f'video cue /card/Videos/{names[0]}')
            for mode in ('smooth', 'direct', 'compact', 'full'):
                if getattr(a, mode) and not v.run.cmd(f'video mode {mode} on',
                                                       rf'video mode: .*{mode}=1[^\n]*\n', 30):
                    print(f'FAIL {a.board}: video-bench: could not enable {mode}')
                    return 1
        for n in names:
            # The system log holds its flash writes while a video plays and makes them when it
            # stops (fw89_logs.c): done here, not during the next clip.
            v.run.cmd('logs flush', r'logs: flush -?\d+', 60)
            results[n] = play(v, a, n, syms)
            v.send('video pause')
    finally:
        uidemo.emu_ok('stop', name)
        (ROOT / 'build/run' / name / 'sdcard.img').unlink(missing_ok=True)
    if a.json:
        a.json.parent.mkdir(parents=True, exist_ok=True)
        a.json.write_text(json.dumps(results, indent=1))
    ok = all(results.values())
    print(f'{"PASS" if ok else "FAIL"} {a.board}: video-bench {len(results)} clips')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
