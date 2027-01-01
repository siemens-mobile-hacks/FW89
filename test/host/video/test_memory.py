#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The video engine's memory estimate (services/video/src/memest.c, doc/video.md "Memory")
through vidtool, on clips the system's ffmpeg makes here (nothing third-party is committed):

- the H.264 SPS reader agrees with ffmpeg's trace_headers on x264's streams (Baseline, Main
  with B-frames, High with scaling lists, interlaced, cropped, with HRD parameters), in avcC
  and Annex B; hand-made SPSs with emulation prevention, a cut VUI and values FFmpeg refuses
  read as FFmpeg reads them, and a malformed or missing one falls back to the worst case;
- for each clip of the matrix (H.264 Baseline and Main with 1, 2 and 4 references and
  B-frames, MPEG-4 ASP with B-frames, H.263, MJPEG, VP8, HEVC with x265's defaults and with 5
  references and B-frames, MPEG-2 with B-frames and Theora, at 320 x 240 to 1280 x 720, on
  both boards' screens), the decoder's real peak heap, counted by vidtool mem, never exceeds
  the estimate; nor does everything the engine holds while playing. The table goes to
  FW89_VIDEO_WORK/video/memory.txt.

Environment: VIDTOOL, FW89_VIDEO_WORK.
"""
import os
import re
import shutil
import struct
import subprocess
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

VIDTOOL = os.environ.get('VIDTOOL', '')
WORK = Path(os.environ.get('FW89_VIDEO_WORK', '/tmp')) / 'video'
FFMPEG = shutil.which('ffmpeg')
WORST = 10  # pictures without a usable SPS (memest.c, H264_WORST)
ASAN_EXIT, UBSAN_EXIT = 99, 98


def ffmpeg(*args):
    subprocess.run([FFMPEG, '-hide_banner', '-loglevel', 'error', '-y', *map(str, args)],
                   check=True)


def vidtool(*args, timeout=600):
    r = subprocess.run([VIDTOOL, *map(str, args)], capture_output=True, text=True,
                       timeout=timeout)
    kv = dict(line.split('=', 1) for line in r.stdout.splitlines() if '=' in line)
    return r, kv


# --- SPSs ------------------------------------------------------------------------------------

class Bits:
    def __init__(self):
        self.b = []

    def u(self, n, v):
        self.b += [(v >> (n - 1 - i)) & 1 for i in range(n)]
        return self

    def ue(self, v):
        v += 1
        self.b += [0] * (v.bit_length() - 1)
        return self.u(v.bit_length(), v)

    def se(self, v):
        return self.ue(2 * v - 1 if v > 0 else -2 * v)

    def rbsp(self, trailing=True):
        bits = self.b + ([1] if trailing else [])
        bits += [0] * (-len(bits) % 8)
        return bytes(int(''.join(map(str, bits[i:i + 8])), 2) for i in range(0, len(bits), 8))


def escape(rbsp):
    """Emulation prevention (7.4.1): 03 after two zero bytes before a byte of 0-3."""
    out, zeros = bytearray(), 0
    for x in rbsp:
        if zeros >= 2 and x <= 3:
            out.append(3)
            zeros = 0
        out.append(x)
        zeros = zeros + 1 if x == 0 else 0
    return bytes(out)


def make_sps(refs=1, mb_w=40, mb_h=30, poc=2, level=30, reorder=0, dec_buf=1, vui=True,
             timing=True, restriction=True, cut_vui=False, nal_type=7, scaling=False):
    """A Baseline SPS (7.3.2.1.1) as a NAL unit, with a VUI (E.1.1); High with 4:2:0 scaling
    lists (7.3.2.1.1.1): some sent, one ending early, one the default."""
    b = Bits().u(8, 0x60 | nal_type).u(8, 100 if scaling else 66).u(8, 0xC0).u(8, level).ue(0)
    if scaling:
        b.ue(1).ue(0).ue(0).u(1, 0).u(1, 1)
        for i in range(8):
            b.u(1, int(i != 3))
            if i == 2:
                b.se(-8)  # next 0 at once: the default list
            elif i == 5:
                for d in (3, -1, 4, -6):
                    b.se(d)
                b.se(-8)  # back to 0: the rest repeat
            elif i != 3:
                for j in range(16 if i < 6 else 64):
                    b.se((j * 7) % 11 - 5)
    b.ue(0).ue(poc)  # log2_max_frame_num_minus4, pic_order_cnt_type
    if poc == 0:
        b.ue(2)
    b.ue(refs).u(1, 0).ue(mb_w - 1).ue(mb_h - 1).u(1, 1).u(1, 1).u(1, 0).u(1, int(vui))
    if vui:
        b.u(1, 0).u(1, 0).u(1, 0).u(1, 0)  # aspect, overscan, video signal, chroma location
        b.u(1, int(timing))
        if timing:
            b.u(32, 1).u(32, 50).u(1, 1)  # zeros enough for emulation prevention
        b.u(1, 0).u(1, 0).u(1, 0)  # NAL HRD, VCL HRD, pic_struct
        if cut_vui:
            return escape(b.rbsp(trailing=False))
        b.u(1, int(restriction))
        if restriction:
            b.u(1, 1).ue(2).ue(1).ue(16).ue(16).ue(reorder).ue(dec_buf)
    return escape(b.rbsp())


def annexb(*nals):
    return b''.join(b'\0\0\0\1' + n for n in nals)


def avcc(sps, pps=b'\x68\xce\x38\x80'):
    return bytes([1, sps[1], sps[2], sps[3], 0xFF, 0xE1]) + len(sps).to_bytes(2, 'big') + sps + \
        bytes([1]) + len(pps).to_bytes(2, 'big') + pps


TRACE = re.compile(r'\]\s+\d+\s+(\w+)\s+[01]+ = (-?\d+)')

# name: x264 options and size; each made as MP4 (avcC) and read back as Annex B too.
X264 = {
    'baseline': (['-profile:v', 'baseline', '-refs', '1'], '320x240'),
    'main-b': (['-profile:v', 'main', '-refs', '4', '-bf', '3'], '480x360'),
    'high-8x8': (['-profile:v', 'high', '-x264-params', 'cqm=jvt:ref=3'], '640x480'),
    'interlaced': (['-profile:v', 'high', '-x264-params', 'interlaced=1'], '640x480'),
    'cropped': (['-profile:v', 'main'], '330x250'),
    'hrd': (['-b:v', '400k', '-maxrate', '500k', '-bufsize', '800k',
             '-x264-params', 'nal-hrd=vbr'], '320x240'),
}


def sps_of(path):
    """The first SPS and PPS of a clip, and ffmpeg's reading of the SPS."""
    raw = path.with_suffix('.h264')
    ffmpeg('-i', path, '-c:v', 'copy', '-bsf:v', 'h264_mp4toannexb', '-frames:v', '1', '-an',
           '-f', 'h264', raw)
    data = raw.read_bytes()
    nals = [n for n in re.split(b'\0\0\0?\1', data) if n]
    sps = next(n for n in nals if n[0] & 0x1F == 7)
    pps = next(n for n in nals if n[0] & 0x1F == 8)
    r = subprocess.run([FFMPEG, '-hide_banner', '-loglevel', 'trace', '-i', str(raw), '-c', 'copy',
                        '-bsf:v', 'trace_headers', '-frames:v', '1', '-f', 'null', '-'],
                       capture_output=True, text=True)
    fields = {}
    for m in TRACE.finditer(r.stderr):
        fields.setdefault(m.group(1), int(m.group(2)))
    return sps, pps, fields


@unittest.skipUnless(VIDTOOL and FFMPEG, 'needs VIDTOOL and ffmpeg')
class Sps(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        WORK.mkdir(parents=True, exist_ok=True)

    def read(self, data, name='sps.bin'):
        path = WORK / name
        path.write_bytes(data)
        r, kv = vidtool('sps', path)
        self.assertEqual(r.returncode, 0, r.stderr[-2000:])
        return {k: int(v) for k, v in kv.items()}

    def test_x264_as_ffmpeg_reads_it(self):
        for name, (opts, size) in X264.items():
            with self.subTest(name):
                path = WORK / f'sps-{name}.mp4'
                if not path.exists():
                    ffmpeg('-f', 'lavfi', '-i', f'testsrc2=size={size}:rate=25:duration=0.4',
                           '-c:v', 'libx264', *opts, '-pix_fmt', 'yuv420p', path)
                sps, pps, f = sps_of(path)
                want = {'profile': f['profile_idc'], 'level': f['level_idc'],
                        'chroma': f.get('chroma_format_idc', 1),
                        'mb_w': f['pic_width_in_mbs_minus1'] + 1,
                        'mb_h': (f['pic_height_in_map_units_minus1'] + 1) *
                        (2 - f['frame_mbs_only_flag']),
                        'ref_frames': f['max_num_ref_frames'],
                        'poc_type': f['pic_order_cnt_type'],
                        'restriction': f.get('bitstream_restriction_flag', 0)}
                if want['restriction']:
                    want['reorder'] = f['max_num_reorder_frames']
                    want['max_dec_buf'] = f['max_dec_frame_buffering']
                for form, data in (('annexb', annexb(sps, pps)), ('avcc', avcc(sps, pps))):
                    got = self.read(data, f'sps-{name}-{form}.bin')
                    self.assertEqual(got['found'], 1, form)
                    self.assertEqual({k: got[k] for k in want}, want, form)
                if name == 'interlaced':
                    self.assertEqual(f['frame_mbs_only_flag'], 0)
                if name == 'hrd':
                    self.assertEqual(f.get('nal_hrd_parameters_present_flag'), 1)

    def test_hevc_dpb_from_the_sps(self):
        """HEVC counts the SPS's sps_max_dec_pic_buffering (hvcC) plus 2, as for the level."""
        for refs in (1, 5):
            with self.subTest(refs=refs):
                path = WORK / f'hevc-dpb-{refs}.mp4'
                ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=1', '-c:v',
                       'libx265', '-x265-params', f'log-level=error:ref={refs}', '-tag:v', 'hvc1',
                       '-pix_fmt', 'yuv420p', path)
                r = subprocess.run([FFMPEG, '-hide_banner', '-loglevel', 'trace', '-i', str(path),
                                    '-c', 'copy', '-bsf:v', 'trace_headers', '-frames:v', '1',
                                    '-f', 'null', '-'], capture_output=True, text=True)
                m = re.search(r'sps_max_dec_pic_buffering_minus1\[0\]\s+\d+ = (\d+)', r.stderr)
                self.assertIsNotNone(m)
                _, kv = vidtool('info', path)
                self.assertEqual(int(kv['est_pictures']), int(m.group(1)) + 1 + 2)

    def test_pictures(self):
        # The DPB (max_dec_frame_buffering, at least the references) and FFmpeg's three more.
        got = self.read(annexb(make_sps(refs=1, reorder=0, dec_buf=1)))
        self.assertEqual(got['pictures'], 4)
        got = self.read(annexb(make_sps(refs=4, poc=0, reorder=2, dec_buf=4)))
        self.assertEqual(got['pictures'], 7)
        # A DPB larger than the references and the reorder depth together: FFmpeg holds no
        # more than those.
        got = self.read(annexb(make_sps(refs=2, poc=0, reorder=1, dec_buf=16)))
        self.assertEqual(got['pictures'], 6)
        # No bitstream restriction: the level's DPB at this size (level 3.0: 8100 macroblocks,
        # 6 frames of 640 x 480), or one picture of output delay for POC type 2.
        got = self.read(annexb(make_sps(refs=1, poc=0, vui=False)))
        self.assertEqual((got['restriction'], got['pictures']), (0, 9))
        got = self.read(annexb(make_sps(refs=1, poc=2, vui=False)))
        self.assertEqual(got['pictures'], 5)

    def test_scaling_lists(self):
        got = self.read(annexb(make_sps(refs=5, poc=0, reorder=3, dec_buf=6, scaling=True)))
        self.assertEqual((got['found'], got['profile'], got['ref_frames'], got['mb_w'],
                          got['reorder'], got['max_dec_buf']), (1, 100, 5, 40, 3, 6))

    def test_emulation_prevention(self):
        nal = make_sps(refs=3, poc=0, reorder=2, dec_buf=3)
        self.assertIn(b'\0\0\3', nal)
        got = self.read(avcc(nal))
        self.assertEqual((got['found'], got['ref_frames'], got['reorder'], got['max_dec_buf']),
                         (1, 3, 2, 3))

    def test_cut_vui_keeps_the_sps(self):
        # FFmpeg keeps an SPS whose VUI ends early, without the restriction.
        got = self.read(annexb(make_sps(refs=2, poc=0, cut_vui=True)))
        self.assertEqual((got['found'], got['ref_frames'], got['restriction']), (1, 2, 0))

    def test_malformed_falls_back(self):
        good = make_sps()
        for name, data in (
                ('17 references', annexb(make_sps(refs=17))),
                ('reorder past 16', annexb(make_sps(reorder=17, dec_buf=17))),
                ('cut in the header', annexb(good[:6])),
                ('POC type 3', annexb(make_sps(poc=3))),
                ('avcC longer than its data', avcc(good)[:12]),
                ('one bad among good', annexb(good, make_sps(refs=40)))):
            with self.subTest(name):
                got = self.read(data)
                self.assertEqual(got['found'], -1)
                self.assertEqual(got['pictures'], WORST)
        for name, data in (('nothing', b''), ('a PPS only', annexb(b'\x68\xce\x38\x80')),
                           ('noise', bytes(range(256)) * 4)):
            with self.subTest(name):
                got = self.read(data)
                self.assertEqual((got['found'], got['pictures']), (0, WORST))

    def test_engine_without_a_usable_sps(self):
        path = WORK / 'sps-base.mp4'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=0.4', '-c:v',
                   'libx264', '-profile:v', 'baseline', '-refs', '1', '-pix_fmt', 'yuv420p', path)
        r, kv = vidtool('info', path)
        self.assertEqual((r.returncode, kv['est_pictures']), (0, '4'))
        # The avcC's SPS length past the box: the worst case.
        data = bytearray(path.read_bytes())
        at = data.index(b'avcC') + 4
        data[at + 6:at + 8] = b'\xff\xff'
        broken = WORK / 'sps-broken.mp4'
        broken.write_bytes(bytes(data))
        r, kv = vidtool('info', broken)
        self.assertEqual((r.returncode, kv['est_pictures']), (0, str(WORST)), r.stderr[-2000:])

    def test_engine_reads_annexb_packets(self):
        # AVI carries the SPS in the first key frame, not in the extradata.
        path = WORK / 'sps-annexb.avi'
        if not path.exists():
            ffmpeg('-f', 'lavfi', '-i', 'testsrc2=size=320x240:rate=25:duration=1', '-c:v',
                   'libx264', '-profile:v', 'baseline', '-refs', '2', '-pix_fmt', 'yuv420p', path)
        r, kv = vidtool('info', path)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(kv['est_pictures'], '5')
        r, kv = vidtool('frames', path, WORK / 'sps-annexb.raw')
        self.assertEqual((r.returncode, kv['frames']), (0, '25'))


# --- The heap --------------------------------------------------------------------------------

SIZES = ('320x240', '480x360', '640x480', '1280x720')
SCREENS = {'el71': (240, 320), 's75': (132, 176)}
# name: (extension, ffmpeg's options, whether the decoder reduces the size for the screen)
CLIPS = {
    'h264-baseline-1ref': ('mp4', ['-c:v', 'libx264', '-profile:v', 'baseline', '-refs', '1'],
                           False),
    'h264-baseline-2ref': ('mp4', ['-c:v', 'libx264', '-profile:v', 'baseline', '-refs', '2'],
                           False),
    'h264-baseline-4ref': ('mp4', ['-c:v', 'libx264', '-profile:v', 'baseline', '-refs', '4'],
                           False),
    'h264-main-1ref-b': ('mp4', ['-c:v', 'libx264', '-profile:v', 'main', '-refs', '1', '-bf',
                                 '2', '-x264-params', 'b-pyramid=none'], False),
    'h264-main-2ref-b': ('mp4', ['-c:v', 'libx264', '-profile:v', 'main', '-refs', '2', '-bf',
                                 '3', '-x264-params', 'b-pyramid=none'], False),
    'h264-main-4ref-b': ('mp4', ['-c:v', 'libx264', '-profile:v', 'main', '-refs', '4', '-bf',
                                 '3'], False),
    'h264-high-4ref-b-avi': ('avi', ['-c:v', 'libx264', '-profile:v', 'high', '-refs', '4',
                                     '-bf', '3'], False),
    'mpeg4-asp-b': ('avi', ['-c:v', 'libxvid', '-bf', '2'], True),
    'mpeg4-qpel-b': ('mp4', ['-c:v', 'mpeg4', '-bf', '2', '-flags', '+qpel+mv4'], True),
    'h263': ('avi', ['-c:v', 'h263p'], True),
    'msvideo1': ('mkv', ['-c:v', 'msvideo1', '-pix_fmt', 'rgb555le'], False),
    'mjpeg-420': ('avi', ['-c:v', 'mjpeg', '-q:v', '5', '-pix_fmt', 'yuvj420p'], True),
    'mjpeg-422': ('avi', ['-c:v', 'mjpeg', '-q:v', '5', '-pix_fmt', 'yuvj422p'], True),
    'vp8': ('mkv', ['-c:v', 'libvpx', '-b:v', '1M'], False),
    'hevc': ('mp4', ['-c:v', 'libx265', '-x265-params', 'log-level=error'], False),
    'hevc-ref5-b': ('mkv', ['-c:v', 'libx265', '-x265-params', 'log-level=error:ref=5:bframes=4'],
                    False),
    'mpeg2-b': ('ts', ['-c:v', 'mpeg2video', '-bf', '2', '-b:v', '2M'], True),
    'theora': ('ogv', ['-c:v', 'libtheora', '-q:v', '6'], False),
}


def make_clip(name, size):
    ext, opts, _ = CLIPS[name]
    path = WORK / f'mem-{name}-{size}.{ext}'
    if not path.exists():
        pix = [] if '-pix_fmt' in opts else ['-pix_fmt', 'yuv420p']
        ffmpeg('-f', 'lavfi', '-i', f'testsrc2=size={size}:rate=25:duration=2', *opts, *pix,
               '-g', '25', path)
    return path


@unittest.skipUnless(VIDTOOL and FFMPEG, 'needs VIDTOOL and ffmpeg')
class Heap(unittest.TestCase):
    def test_estimate_covers_the_real_peak(self):
        WORK.mkdir(parents=True, exist_ok=True)
        runs = []
        for name, (_e, _o, reduces) in CLIPS.items():
            for size in SIZES:
                make_clip(name, size)
                for board in SCREENS if reduces else ('el71',):
                    runs.append((name, size, board))

        def measure(run):
            name, size, board = run
            return run, vidtool('mem', make_clip(name, size), *SCREENS[board])

        rows = [f'{"clip":22} {"size":9} {"screen":6} {"lowres":>6} {"pictures":>8} '
                f'{"estimate":>9} {"real":>9} {"over":>5} {"total est":>9} {"playing":>9}']
        with ThreadPoolExecutor(os.cpu_count() or 4) as ex:
            results = list(ex.map(measure, runs))
        for (name, size, board), (r, kv) in results:
            with self.subTest(name, size=size, board=board):
                self.assertNotIn(r.returncode, (ASAN_EXIT, UBSAN_EXIT), r.stderr[-3000:])
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr[-2000:])
                # 2 s at 25 frames/s (Xvid's packed B-frames in AVI make 48)
                self.assertGreaterEqual(int(kv['frames']), 48)
                est, real = int(kv['est_decoder']), int(kv['dec_peak_heap'])
                total, playing = est + int(kv['est_buffers']), int(kv['play_peak'])
                rows.append(f'{name:22} {size:9} {board:6} {kv["lowres"]:>6} '
                            f'{kv["est_pictures"]:>8} {est // 1024:>8}K {real // 1024:>8}K '
                            f'{est / real:5.2f} {total // 1024:>8}K {playing // 1024:>8}K')
                self.assertGreaterEqual(est, real, 'the decoder')
                self.assertGreaterEqual(total, playing, 'the engine')
        (WORK / 'memory.txt').write_text('\n'.join(rows) + '\n')
        print('\n'.join(rows))

    def test_container_gives_a_smaller_size(self):
        """The estimate goes by the container: a stream up to four times as large still plays, and
        the decoder takes no memory for a larger one."""
        WORK.mkdir(parents=True, exist_ok=True)
        said = (320, 240)
        for codec, ext in (('mpeg4', 'avi'), ('h263p', 'avi'), ('mjpeg', 'avi'), ('vp8', 'mkv')):
            for size, plays in (((480, 360), True), ((1408, 1152), False)):
                with self.subTest(codec, size=size):
                    path = WORK / f'small-{codec}-{size[0]}.{ext}'
                    ffmpeg('-f', 'lavfi', '-i', f'testsrc2=size={size[0]}x{size[1]}:rate=25:duration=0.4',
                           '-c:v', 'libvpx' if codec == 'vp8' else codec, '-pix_fmt',
                           'yuvj420p' if codec == 'mjpeg' else 'yuv420p', path)
                    data = path.read_bytes()
                    form = (lambda w, h: struct.pack('<II', w, h)) if ext == 'avi' else \
                        (lambda w, h: struct.pack('>HHHH', 0xB082, w, 0xBA82, h))
                    self.assertIn(form(*size), data)
                    path.write_bytes(data.replace(form(*size), form(*said)))
                    r, kv = vidtool('mem', path, 240, 320)
                    self.assertNotIn(r.returncode, (ASAN_EXIT, UBSAN_EXIT), r.stderr[-3000:])
                    if plays:
                        self.assertEqual(kv['frames'], '10')
                        continue
                    self.assertEqual(kv['frames'], '0')
                    self.assertLess(int(kv['dec_peak_heap']), int(kv['est_decoder']))


if __name__ == '__main__':
    unittest.main()
