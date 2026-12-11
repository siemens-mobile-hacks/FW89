# Video decoders for the video player: survey (step 1)

**Outcome:** the owner chose A, FFmpeg whole (D77, 2026-12-11). The player is in
[video.md](../video.md); this survey's sizes were the estimate (FFmpeg links at 1,181 KB with
the patches).

*2026-12-11, for the owner's request "implement a video player... Must support 3gp, h264 and as
many other formats as is reasonable", with the answers of the same day (licences secondary to
performance, compatibility and quality; LGPL FFmpeg acceptable; drop frames, keep the sound).*

The brief's rule: if the flash cost goes over about 600 KiB, stop and report the options before
integrating. Every option that covers the requested list goes over it, so this is that report.

## What was measured

- **Sizes:** each candidate built for the phone's CPU (`-mcpu=arm926ej-s -marm`, `-Os`,
  `-ffunction-sections -fdata-sections`) and linked with `--gc-sections` into a small harness;
  the numbers are the linked `.text`, `.rodata` and `.data` of the library's own objects, from the
  link map (newlib's libc and libm left out: the firmware has NuttX's).
- **Speed:** the same ARM binaries run under qemu-arm 10.2.1 (user mode, built with plugins) with
  an instruction-counting plugin; per decoded frame, the whole decode minus an open-only run.
  The MHz column is instructions x frame rate x CPI 1.5, as audiod's decoders were estimated
  ([audiod-decoders.md](../audiod-decoders.md)); cache misses aren't modelled, so take it as a
  guide, not a measurement. A memory-access count is kept beside it.
- **Correctness:** every ARM decode was compared frame by frame with the host's FFmpeg 8.0.1
  (`-f framecrc`): identical for H.264 (both decoders), H.263, MJPEG and VP8; MPEG-4 Part 2 is
  identical to the host's with `-cpuflags 0` (the host's SIMD IDCT rounds differently).
- **Samples:** 10 s clips made on the host with FFmpeg (libx264, mpeg4, mjpeg, libvpx), at
  176x144 15 fps 120 kbit/s and 320x240 25 fps 400 kbit/s. Two contents: "easy" (testsrc2 with
  camera-like noise: mostly still) and "hard" (a zooming Mandelbrot: detail and motion over the
  whole frame, a worst case for motion compensation). Nothing downloaded.

## Candidates

| Candidate | Licence | Covers | Linked size (ARM, -Os) |
|---|---|---|---|
| FFmpeg 9.1 libavformat + libavcodec + libavutil, configured with `--disable-everything` and only the decoders, demuxers and parsers needed, `--enable-small`, no threads, ARMv5TE assembly | LGPL-2.1-or-later | all of the list: MP4/3GP/M4V/MOV, AVI, FLV, MKV/WebM; H.264 (Baseline, Main, High; CAVLC, CABAC, B-frames, interlace), H.263, MPEG-4 ASP (B-frames, qpel, GMC), MJPEG, VP8 | 1,342 KB as configured; **1,088 KB** with the two size patches below |
| the same at `-O2` | | | 2,450 KB (5-8 % fewer instructions than -Os) |
| libavcodec + libavutil alone (FW89's own demuxers) | LGPL-2.1-or-later | the decoders above | **770 KB** with the size patches |
| h264bsd (Hantro's H.264 decoder from AOSP `on2/h264dec`, android-7.1.2_r1) | Apache-2.0 | H.264 **Baseline only** (CAVLC, no B-frames, no CABAC, no interlace) | **66 KB** |
| PacketVideo `m4v_h263` decoder (AOSP, android-9.0.0_r1) | Apache-2.0 | H.263 and MPEG-4 **Simple Profile only** | not built: it refuses B-VOPs, quarter-pel and GMC (vop.cpp), which most Xvid and DivX files use |
| libvpx VP8 decoder | BSD-3-Clause | VP8 | not built: FFmpeg's VP8 adds 94 KB to an FFmpeg core that is there anyway, which libvpx's decoder can't beat |
| TJpgDec (already in the image) | ChaN's | MJPEG frames (baseline JPEG; an AVI's frames often lack Huffman tables, which the player can supply) | 0 KB |

**FFmpeg's size patches** (local, small, labelled; measured on `tmp/` copies):
1. *H.264 8-bit only:* the 9, 10, 12 and 14-bit DSP templates (qpel, intra prediction, loop
   filter, IDCT) and their init cases out; the PPS check refuses a luma or chroma depth over 8.
   Saves about 150 KB. A phone never plays High 10.
2. *Log text out:* `av_log`, `avpriv_request_sample` and `avpriv_report_missing_feature` compile
   to nothing; the messages are about 100 KB of strings.

What else is in FFmpeg's 1,088 KB that a player doesn't need but that would take larger patches:
codec descriptors of every codec (15 KB), the AVOption tables (30 KB), every pixel format's
descriptor (29 KB), EXIF parsing for MJPEG (14 KB), H.274 film grain (10 KB), IAMF audio in MP4
(10 KB), the expression evaluator and sscanf (20 KB). Perhaps 100 KB more, with patches across
files.

### FFmpeg per decoder (decoder-only links, size patches applied)

| Part | Linked size |
|---|---|
| libavcodec/libavutil core (with a trivial decoder) | 171 KB |
| + H.264 | +309 KB |
| + MPEG-4 Part 2, H.263, Sorenson H.263 (FLV1), MS-MPEG-4 v3 (DivX 3) | +228 KB |
| + VP8 | +94 KB |
| + MJPEG | +45 KB |
| all together | 770 KB |
| libavformat with the MOV, AVI, FLV and Matroska demuxers and the parsers | +318 KB |

## Speed

Million instructions per decoded frame (FFmpeg -Os with the size patches; h264bsd -Os), and the
estimated MHz to decode in real time at the clip's rate.

**176x144, 15 fps**

| Codec | Easy | MHz | Hard | MHz | Hard, loop filter off | MHz |
|---|---:|---:|---:|---:|---:|---:|
| H.264 Baseline, FFmpeg | 1.37 | 31 | 2.24 | 50 | 1.41 | 32 |
| H.264 Baseline, h264bsd | 1.35 | 30 | 2.24 | 50 | (no option) | |
| H.264 Main (CABAC, B) | 1.85 | 42 | 3.06 | 69 | 2.39 | 54 |
| MPEG-4 ASP | 0.52 | 12 | 1.19 | 27 | | |
| MPEG-4 ASP with B-frames | 0.58 | 13 | 1.37 | 31 | | |
| H.263 | 0.51 | 11 | | | | |
| MJPEG (q 5) | 1.40 | 32 | 2.24 | 50 | lowres 1/2: 1.68 | 38 |
| VP8 | 1.62 | 36 | 2.94 | 66 | 1.73 | 39 |

**320x240, 25 fps**

| Codec | Easy | MHz | Hard | MHz | Hard, loop filter off | MHz |
|---|---:|---:|---:|---:|---:|---:|
| H.264 Baseline, FFmpeg | 3.76 | 141 | 5.78 | 217 | 2.46 | 92 |
| H.264 Baseline, h264bsd | 3.84 | 144 | 6.03 | 226 | (no option) | |
| H.264 Main | 5.09 | 191 | 5.67 | 213 | 4.09 | 153 |
| MPEG-4 ASP | 1.00 | 37 | 2.34 | 88 | lowres 1/2: 1.60 | 60 |
| MPEG-4 ASP with B-frames | 1.25 | 47 | 3.67 | 138 | | |
| MJPEG (q 5) | 3.25 | 122 | 4.74 | 178 | lowres 1/2: 3.25 | 122 |
| VP8 | 3.98 | 149 | 6.09 | 228 | 3.02 | 113 |

Skipping the loop filter is the big lever for H.264 Baseline and VP8 (more than half their time
on hard content); the picture gets blockier, so the player turns it on only while late.

Memory (heap peak while decoding, FFmpeg): H.264 1.0 MB at 176x144 and 1.5-1.7 MB at
320x240; MPEG-4 0.3 and 0.7 MB; VP8 0.2 and 0.5 MB; MJPEG 0.1 and 0.2 MB. h264bsd: 0.33 and
1.0 MB.

The rest of the player's work per frame: converting and scaling YUV 4:2:0 to the screen's RGB565
costs about 27 instructions a pixel in plain C (measured), about 12 expected in ARM assembly:
240x180 on the EL71 is 0.5-1.2 M instructions a frame, 176x132 on the S75 0.3-0.6 M. Audio:
AAC-LC 128 kbit/s about 21 MHz, AMR-NB on the DSP plus resampling 8 to 32 kHz about 17 MHz
(audiod-decoders.md, audiod.md).

## Options for the owner

Flash per board: the EL71, S75 and S68 link the same code, so each option costs the same on all
three. The fw region is 15 MiB and today's images are 4.0 MB (S75, S68) to 5.8 MB (EL71 debug):
every option fits on every board. A RAM-boot payload grows by the same amount, which comes off
the heap (about 9.9 MB, D66) while the RAM boot runs.

| | Option | Flash (decoders + about 40 KB of player, scaler and glue) | What it plays | What it doesn't |
|---|---|---|---|---|
| A | FFmpeg: libavformat + libavcodec, size-patched | **about 1.13 MB** | everything requested, with FFmpeg's container coverage (fragmented MP4, edit lists, odd AVIs, MKV lacing and the like) | 10-bit and 4:4:4 H.264 (no phone video uses them) |
| B | libavcodec, size-patched, with FW89's own MP4/3GP, AVI, FLV and MKV/WebM demuxers (about 20 KB, like audiod's 3.5 KB MP4 reader) | **about 830 KB** (790 KB with TJpgDec for MJPEG) | everything requested | container corner cases FW89's demuxers don't handle (fragmented MP4, OpenDML AVIs over 1 GB, MKV with compressed tracks) until written |
| C | B's demuxers, h264bsd for H.264, libavcodec for MPEG-4/H.263/FLV1/DivX 3 and VP8, TJpgDec for MJPEG | **about 630 KB** | H.264 Baseline (3GP and the phones' own MP4s), MPEG-4 ASP, H.263, VP8, MJPEG | **H.264 Main and High**: most MP4 and MKV files made in the last fifteen years (YouTube, cameras, x264's default) |
| D | under 600 KiB: C without VP8 | about 540 KB | as C | as C, and WebM |

The speed is the same in every option for what they share (h264bsd and FFmpeg decode Baseline at
the same instruction count); h264bsd uses a third of FFmpeg's memory for H.264.

## Recommendation

**Option B.** It plays the whole list, Main and High profile H.264 included, at about 830 KB:
200 KB more than the owner's mark, 300 KB less than taking FFmpeg whole. The containers are small
formats that FW89 already parses in part (audiod's MP4 reader, `lib/tags`), and owning them keeps
seeking, memory (no index tables loaded whole) and the audio side (audiod reads the same tables)
in FW89's hands. Option A is the fallback if the owner prefers FFmpeg's container coverage to
the 300 KB.

Licence: FFmpeg's decoders are LGPL-2.1-or-later. The image is already GPL-2.0 as a whole
(phoneME, D61) and AGPL-3.0 with the telephony stack (D30), both compatible with the LGPL; the
owner accepted it (2026-12-11). A decision entry and THIRD_PARTY.md rows come with the
integration.

## What plays smoothly on the phone (estimate)

208 MHz, less audio (20-40 MHz), the scaler and display (10-30 MHz) and the system: about
130-150 MHz for the video decoder.

- **176x144 (3GP, QCIF)**: every codec at 15 fps, even on hard content; H.264 Main at 25 fps
  with the loop filter off when late.
- **320x240 (QVGA)**: MPEG-4/Xvid/DivX and H.263 at 25 fps (B-frames on busy scenes: about
  20); H.264 Baseline and VP8 at 25 fps on calm content, and on busy content at 25 fps only
  with the loop filter skipped (else about 15); H.264 Main at 15-20 fps; MJPEG at about 15 fps
  (half-size decode on the S75).
- **Larger** (480x360, 640x480): MPEG-4 ASP with half-size decoding (lowres) at 15-25 fps;
  H.264 and VP8 play with many dropped frames (the sound stays continuous).

## Evidence

- Sources, each downloaded over https into an empty directory:
  - FFmpeg 9.1, `https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz`, SHA-256
    `1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433`, GPG signature good
    (FFmpeg release signing key FCF9 86EA 15E6 E293 A564 4F10 B432 2F04 D676 58D8).
  - h264bsd: gitiles archive of `platform/frameworks/av` `android-7.1.2_r1`
    `media/libstagefright/codecs/on2/h264dec` (SHA-256 of the archive as served
    `64509fa7771395d921d9cffb475c671d573d9bdd4358b0492ba0cfe8bcea3c4d`).
  - PV m4v_h263: the same, `android-9.0.0_r1` `media/libstagefright/codecs/m4v_h263`
    (`3f2b5cda85655c48305556dbf5d3738b323c862e32d763009cebf956e589216a`).
  - QEMU 10.2.1 (for a plugin-enabled qemu-arm; Ubuntu's has no plugins), SHA-256
    `a3717477d8e2c84d630bfffbc20f6cd3293eb45aa1e6dac6d0cc27689991c9e1`, GPG signature good
    (Michael Roth, CEAC C9E1 5534 EBAB B82D 3FA0 3353 C9CE F108 B584).
- FFmpeg configure (cross, newlib for the bench): `--arch=arm --cpu=arm926ej-s --target-os=none
  --disable-everything --enable-decoder=h264,h263,mpeg4,mjpeg,vp8 --enable-demuxer=mov,avi,flv,
  matroska --enable-parser=h264,mpeg4video,h263,vp8 --disable-pthreads --disable-neon
  --disable-vfp --disable-armv6 --disable-armv6t2 --disable-thumb --enable-armv5te
  --disable-runtime-cpudetect --enable-small` (plus the usual `--disable-programs/doc/network/
  avdevice/swscale/swresample/avfilter`). Two newlib quirks for the bench only: newlib's
  `<stdint.h>` must come before GCC's (`-isystem /usr/include/newlib`, else no `PRId64`), and
  FFmpeg passes `int *` where newlib's `uint32_t *` is `unsigned long *`
  (`-Wno-error=incompatible-pointer-types`). The firmware build uses NuttX's libc instead.
- Bench code (spike, on this branch's history only in this description): a harness that demuxes
  with a custom AVIOContext over stdio and decodes the first video stream with the speed options
  (`lowres`, `skip_loop_filter`, `skip_frame`), printing FFmpeg-style Adler-32 per frame; the same
  for h264bsd over Annex B; a TCG plugin counting instructions and memory accesses.
