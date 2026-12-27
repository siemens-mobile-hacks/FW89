#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Makes third_party/ffmpeg from a verified FFmpeg release tree (D77, doc/video.md).

  vendor_ffmpeg.py SRC [--out third_party/ffmpeg] [--work tmp/ffvendor] [--jobs N]

SRC is the unpacked release (third_party/ffmpeg/PROVENANCE names it and its hash). The script
copies SRC, applies third_party/ffmpeg/patches/*.patch, configures and builds it twice (the
phone's ARM926 with arm-none-eabi-gcc and newlib's headers, and the host for the tests), and
keeps only what those builds compiled: the sources (sources.cmake), the headers the compiler
read (from its .d files), and the generated files of each configuration in gen-arm/ and gen-host/.
config.h is then adjusted for NuttX's libc (NUTTX_HAVE below). What goes into the "ffmpeg-extra"
package (EXTRA_* below) has its own list in sources.cmake, and codec_list.c and parser_list.c leave
it out with FW89_LAVC_SPLIT. Nothing of SRC is run but its
configure and make; configure was read first (it fetches nothing).
"""
import argparse
import fnmatch
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

DECODERS = [
    # video
    'h264', 'hevc', 'mpeg4', 'h263', 'h263p', 'flv', 'msmpeg4v1', 'msmpeg4v2', 'msmpeg4v3',
    'mjpeg', 'vp8', 'vp6', 'vp6f', 'vp6a', 'mpeg1video', 'mpeg2video', 'theora', 'msvideo1',
    # audio the player decodes itself, integer decoders only: AAC, MP3 and AMR go to audiod's
    # decoders, Vorbis to Tremor and Opus to libopus (services/video/src/pcm.c); not aac_fixed,
    # the same as audiod's PacketVideo AAC but for more than two channels (about 190 KB)
    # (not mp2: its Layer I-III tables are 230 KB more, for MPEG-1 and DVB files)
    'flac', 'ac3_fixed',
    'pcm_s16le', 'pcm_s16be', 'pcm_u8', 'pcm_s24le', 'pcm_alaw', 'pcm_mulaw', 'pcm_s24be',
    'pcm_s32le', 'pcm_s32be', 'pcm_f32le', 'pcm_f32be', 'pcm_s16le_planar', 'pcm_s8', 'pcm_dvd',
    'pcm_bluray', 'adpcm_ima_wav', 'adpcm_ms', 'adpcm_ima_qt', 'adpcm_swf',
]
DEMUXERS = ['mov', 'avi', 'flv', 'matroska', 'mpegts', 'mpegps', 'ogg',
            # elementary streams, which the MPEG program stream demuxer probes its streams with
            'mpegvideo', 'h264', 'hevc', 'm4v', 'ac3']
PARSERS = ['h264', 'hevc', 'mpeg4video', 'h263', 'vp8', 'mjpeg', 'mpegvideo', 'mpegaudio', 'aac',
           'ac3', 'flac', 'opus', 'vorbis']

# The "ffmpeg-extra" package (doc/video.md, "Two packages"): its decoders and parsers, listed in
# package/extra.c too, and the sources nothing else needs. When a source is missing here or too
# many are, the link of one of the two packages says which function it lacks.
EXTRA = ['hevc_decoder', 'theora_decoder', 'vp3_decoder', 'vp6_decoder', 'vp6a_decoder',
         'vp6f_decoder', 'ac3_fixed_decoder', 'hevc_parser']
EXTRA_SOURCES = [
    'libavcodec/hevc/*', 'libavcodec/arm/hevcdsp_init_arm.c',
    'libavcodec/vp3.c', 'libavcodec/vp3dsp.c', 'libavcodec/arm/vp3dsp_init_arm.c',
    'libavcodec/huffman.c',
    'libavcodec/vp56.c', 'libavcodec/vp56data.c', 'libavcodec/vp6.c', 'libavcodec/vp6dsp.c',
    'libavcodec/ac3.c', 'libavcodec/ac3dec_*.c', 'libavcodec/ac3dsp.c', 'libavcodec/arm/ac3dsp_*',
    'libavcodec/kbdwin.c', 'libavutil/fixed_dsp.c', 'libavutil/tx*.c',
    'libavcodec/bswapdsp.c', 'libavutil/downmix_info.c',
    'libavutil/tdrdi.c',
]
# In both: ffmpeg reads these parameters from an SEI, and only ffmpeg-extra has the 14 KB that apply
# them. The file has no variables.
SHARED_SOURCES = ['libavcodec/aom_film_grain.c']

COMMON = [
    '--disable-everything', '--disable-programs', '--disable-doc', '--disable-avdevice',
    '--disable-swscale', '--disable-swresample', '--disable-avfilter', '--disable-network',
    '--disable-pthreads', '--disable-w32threads', '--disable-os2threads', '--disable-autodetect',
    '--disable-iconv', '--disable-zlib', '--disable-bzlib', '--disable-lzma', '--disable-debug',
    '--disable-runtime-cpudetect', '--disable-hwaccels', '--enable-small',
    # the audio decoders' tables (MPEG audio, AAC's windows) in flash rather than static RAM
    '--enable-hardcoded-tables',
    '--enable-decoder=' + ','.join(DECODERS), '--enable-demuxer=' + ','.join(DEMUXERS),
    '--enable-parser=' + ','.join(PARSERS),
]
FW89_CFLAGS = '-DFW89_LAVC_8BIT=1 -DFW89_LAVC_NOLOG=1 -DFW89_LAVU_TX_SMALL=1 -DFW89_LAVF_SMALL=1'
ARM = [
    '--enable-cross-compile', '--cross-prefix=arm-none-eabi-', '--arch=arm', '--cpu=arm926ej-s',
    '--target-os=none', '--disable-neon', '--disable-vfp', '--disable-armv6', '--disable-armv6t2',
    '--disable-thumb', '--enable-armv5te',
    '--extra-cflags=-isystem /usr/include/newlib -mcpu=arm926ej-s -marm '
    '-Wno-error=incompatible-pointer-types ' + FW89_CFLAGS,
    '--extra-ldflags=--specs=rdimon.specs',
]
HOST = ['--disable-asm', '--disable-x86asm', '--disable-inline-asm', '--extra-cflags=' + FW89_CFLAGS]

GENERATED = ['config.h', 'config_components.h', 'libavutil/avconfig.h', 'libavutil/ffversion.h',
             'libavcodec/codec_list.c', 'libavcodec/parser_list.c', 'libavcodec/bsf_list.c',
             'libavformat/demuxer_list.c', 'libavformat/muxer_list.c', 'libavformat/protocol_list.c']

# What the firmware's NuttX libc has, where newlib's answer (the ARM configure's) differs.
NUTTX_HAVE = {
    'HAVE_POSIX_MEMALIGN': 1, 'HAVE_MEMALIGN': 1, 'HAVE_UNISTD_H': 1, 'HAVE_ISATTY': 0,
    'HAVE_SYSCONF': 0, 'HAVE_GETTIMEOFDAY': 1, 'HAVE_CLOCK_GETTIME': 1, 'HAVE_USLEEP': 1,
    'HAVE_NANOSLEEP': 1, 'HAVE_SCHED_GETAFFINITY': 0, 'HAVE_SYSCTL': 0, 'HAVE_MMAP': 0,
    'HAVE_MKSTEMP': 0, 'HAVE_GETRUSAGE': 0, 'HAVE_GETPROCESSMEMORYINFO': 0,
    'HAVE_SETCONSOLETEXTATTRIBUTE': 0, 'HAVE_ARC4RANDOM_BUF': 0, 'HAVE_GETENV': 1,
    'HAVE_FCNTL': 1, 'HAVE_GETAUXVAL': 0, 'HAVE_ELF_AUX_INFO': 0,
}


def run(cmd, cwd, log):
    with open(log, 'w') as f:
        r = subprocess.run(cmd, cwd=cwd, stdout=f, stderr=subprocess.STDOUT)
    if r.returncode:
        sys.exit(f'failed: {" ".join(map(str, cmd))} (see {log})')


def build(src, work, name, opts, jobs):
    b = work / f'build-{name}'
    shutil.rmtree(b, ignore_errors=True)
    b.mkdir(parents=True)
    run([str(src / 'configure')] + COMMON + opts, b, b / 'configure.log')
    run(['make', f'-j{jobs}'], b, b / 'make.log')
    return b


def objects(b, src):
    """Sources of the objects make built, the headers under src they read, and the generated
    headers (hardcoded tables) under b they read."""
    sources, headers, generated = set(), set(), set()
    for o in b.rglob('*.o'):
        rel = o.relative_to(b)
        if rel.parts[0] not in ('libavcodec', 'libavformat', 'libavutil'):
            continue
        for ext in ('.c', '.S'):
            s = src / rel.with_suffix(ext)
            if s.exists():
                sources.add(rel.with_suffix(ext).as_posix())
                break
        d = o.with_suffix('.d')
        if d.exists():
            for tok in d.read_text().replace('\\\n', ' ').split():
                if tok.endswith(':'):
                    continue
                p = (b / tok).resolve() if not tok.startswith('/') else Path(tok).resolve()
                try:
                    headers.add(p.relative_to(src.resolve()).as_posix())
                except ValueError:
                    try:
                        generated.add(p.relative_to(b.resolve()).as_posix())
                    except ValueError:
                        pass
    return sources, headers, generated


def nuttx_config(text):
    for k, v in NUTTX_HAVE.items():
        text, n = re.subn(rf'^#define {k} \d+$', f'#define {k} {v}', text, flags=re.M)
        if not n:
            text = text.replace('#endif /* FFMPEG_CONFIG_H */', f'#define {k} {v}\n#endif /* FFMPEG_CONFIG_H */')
    # The configure line records the build machine's paths.
    return re.sub(r'#define FFMPEG_CONFIGURATION ".*"', '#define FFMPEG_CONFIGURATION "fw89"', text)


def split_list(text):
    """A codec_list.c or parser_list.c whose EXTRA entries FW89_LAVC_SPLIT leaves out."""
    for name in EXTRA:
        text = text.replace(f'    &ff_{name},\n', f'#if !FW89_LAVC_SPLIT\n    &ff_{name},\n#endif\n')
    return text.replace('#endif\n#if !FW89_LAVC_SPLIT\n', '')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('src', type=Path)
    ap.add_argument('--out', type=Path, default=ROOT / 'third_party/ffmpeg')
    ap.add_argument('--work', type=Path, default=ROOT / 'tmp/ffvendor')
    ap.add_argument('--jobs', type=int, default=16)
    a = ap.parse_args()
    work = a.work.resolve()
    src = work / 'src'
    shutil.rmtree(src, ignore_errors=True)
    shutil.copytree(a.src, src, symlinks=True)
    for p in sorted((a.out / 'patches').glob('*.patch')):
        run(['patch', '-p1', '-i', str(p.resolve())], src, work / f'{p.stem}.log')
    builds = {'arm': build(src, work, 'arm', ARM, a.jobs), 'host': build(src, work, 'host', HOST, a.jobs)}
    lists, headers, tables = {}, set(), {}
    for name, b in builds.items():
        s, h, g = objects(b, src)
        lists[name] = sorted(s)
        headers |= h
        tables[name] = sorted(r for r in g if r not in GENERATED and r.endswith('_tables.h'))
    out = a.out
    shutil.rmtree(out / 'src', ignore_errors=True)
    for rel in sorted(set(lists['arm']) | set(lists['host']) | headers):
        if rel in GENERATED:
            continue
        (out / 'src' / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src / rel, out / 'src' / rel)
    for name, b in builds.items():
        g = out / f'gen-{name}'
        shutil.rmtree(g, ignore_errors=True)
        for rel in GENERATED:
            (g / rel).parent.mkdir(parents=True, exist_ok=True)
            text = (b / rel).read_text()
            if rel == 'config.h':
                text = nuttx_config(text) if name == 'arm' else re.sub(
                    r'#define FFMPEG_CONFIGURATION ".*"', '#define FFMPEG_CONFIGURATION "fw89-host"', text)
            (g / rel).write_text(split_list(text))
        for rel in tables[name]:
            (g / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(b / rel, g / rel)
    for lic in ('COPYING.LGPLv2.1', 'LICENSE.md', 'CREDITS', 'VERSION', 'RELEASE'):
        if (src / lic).exists():
            shutil.copy2(src / lic, out / lic)
    with open(out / 'sources.cmake', 'w') as f:
        f.write('# SPDX-License-Identifier: MIT\n# Generated by tools/video/vendor_ffmpeg.py: '
                'the FFmpeg sources each configuration compiles.\n')
        for name in ('arm', 'host'):
            extra = {s for s in lists[name] if any(fnmatch.fnmatch(s, p) for p in EXTRA_SOURCES)}
            for var, sources in (('SOURCES', set(lists[name]) - extra),
                                 ('EXTRA_SOURCES', extra | set(SHARED_SOURCES))):
                f.write(f'set(FFMPEG_{var}_{name.upper()}\n')
                for s in sorted(sources):
                    f.write(f'\tsrc/{s}\n')
                f.write(')\n')
    print(f'arm {len(lists["arm"])} sources, host {len(lists["host"])}, headers {len(headers)}')


main()
