# Recording codecs compared (D140)

*2026-12-20, branch fw89-rec-codecs. The owner (2026-12-19): find out whether a better camera
recording codec than MPEG-4 Part 2 exists for FW89, and switch only if one clearly wins on the
handset estimate. Result: none does; MPEG-4 Part 2 (PacketVideo's encoder) stays.*

## Question and candidates

The reference is the recorder as it is: PacketVideo's MPEG-4 Part 2 Simple Profile encoder behind
`enc_m4v`, constant quantiser (qp 8 at 176 × 144, qp 6 at 320 × 240), half-pel search. Motion
JPEG in AVI is the other recording format and serves as a second reference. Candidates:

1. **PacketVideo's H.264 encoder** (AOSP `media/libstagefright/codecs/avc/enc`, Apache-2.0, plus
   Google's patent disclaimer), the sibling of the MPEG-4 encoder. It was removed from AOSP on
   2017-03-16 (58e7a269); the last revision is efb7b9b2. Baseline, CAVLC, one reference frame.
   It runs with Android's settings (16 × 16 partitions, full-pel search with PacketVideo's fast
   candidates, deblocking on) and with quarter-pel search on.
2. **Intra-only H.264**: every frame an IDR, both with PacketVideo's encoder and with minih264e.
3. **No motion search** (zero vector only) in the MPEG-4 encoder and in PacketVideo's H.264.
4. **VP8** (libvpx v1.15.2, BSD-3-Clause), realtime mode, `cpu-used` 16 (fastest) and 8, plain C
   (libvpx has no ARMv5 code).
5. **minih264e** (CC0, already in `services/encode`), speed 10, as measured for D140.

GPL encoders (x264, Xvid) and FFmpeg's LGPL encoders are not re-measured. D140's first amendment
found them no faster in plain C on this CPU, so no copyleft option is proposed.

## Method

- **Sequences** (45 frames, 15 frames/s, 176 × 144 and 320 × 240; generated into `tmp/`, never
  committed): the recorder's test pattern (sdk/src/camera.c), camera-bench's still scene with a
  moving box (*object*) and its 3-pel pan (*pan*), three Xiph "derf" clips taking every second
  frame (*akiyo*: still, a talking head; *foreman*: a handheld shake and a pan; *mobile*: a pan
  over fine texture; 320 × 240 is the CIF's centre), and *heldstill*: foreman's first frame with
  σ 2 sensor noise, a phone held still.
- **Quality and size**: each encoder over a quantiser sweep, key frame every 30 frames (2 s, as
  `FW89_RECORD_KEY_MS`), decoded by FFmpeg; luma PSNR and FFmpeg's SSIM. For each sequence the
  bit rate is interpolated (log-linear) at the PSNR, and separately at the SSIM, of MPEG-4 at the
  recorder's quantiser. Tables give the ratio to MPEG-4's bit rate, the geometric mean over the
  seven sequences.
- **Cost**: `tools/video/reccodecs/codecbench` built for the ARM926 (`-mcpu=arm926ej-s -marm
  -O2`, as the image's codecs; PacketVideo's ARMv5 inline assembly on) under qemu-arm, with a
  TCG plugin counting guest instructions per frame. Soft-float is included, because it is ARM
  code there. These are instruction counts, not time. The emulator is the time reference:
  `fw89 camera-bench video176 video320` (debug EL71 image, the emulator's memory timing) with
  PacketVideo's H.264 added (`tools/video/reccodecs/emu-bench-pvavc.patch`, not committed into
  the image). In the emulator the ARM926 runs 45–75 guest instructions per µs over all the
  encoders, so the instruction ratios carry over to time within about ±25 %.
- **Recorder loop**: `test/emu/camera_record_test.py` (test pattern), and new since this
  morning the real camera path: `tools/video/reccodecs/record_camera.py` with the emulator's
  OV9650 on the EL71 (`siemens-el71+ov9650`) looking at a looped clip (`--camera video:FILE`,
  foreman and mobile at 15 frames/s). Both use the preview every 4th picture, AAC or IMA sound,
  and the merged main 11093154.
- Everything is reproducible with `tools/video/reccodecs/run.sh` (fetch, build, 1078 encoder
  runs in about 2 minutes on 32 cores, `analysis.txt`).

## Results

### Bit rate and cost at MPEG-4's quality

Geometric means over the seven sequences, relative to MPEG-4 Part 2. Rate at equal PSNR (at equal
SSIM in brackets); instructions per frame averaged over a 30-frame GOP.

| Encoder | 176 × 144 rate | 176 × 144 instructions | 320 × 240 rate | 320 × 240 instructions |
|---|---|---|---|---|
| MPEG-4 Part 2 (reference) | 1.00 | 1.0 | 1.00 | 1.0 |
| MPEG-4, zero vector only | 2.51 (2.51) | 1.23 | 2.18 (1.48) | 1.12 |
| PacketVideo H.264, full-pel | 0.86 (0.83) | 2.86 | 0.81 (0.80) | 2.64 |
| PacketVideo H.264, no deblocking | 0.90 (0.91) | 2.70 | 0.87 (0.90) | 2.49 |
| PacketVideo H.264, quarter-pel | 0.69 (0.67) | 5.35 | 0.67 (0.65) | 5.12 |
| PacketVideo H.264, zero vector only | 2.01 (1.99) | 3.68 | 2.13 (2.18) | 3.71 |
| PacketVideo H.264, intra only | 5.07 (5.01) | 7.63 | 5.06 (5.06) | 7.85 |
| minih264e speed 10 | 0.95 (1.00) | 2.84 | 0.96 (0.99) | 2.88 |
| minih264e, intra only | 5.62 (6.18) | 3.89 | 5.72 | 3.95 |
| VP8 realtime, cpu-used 16 | 1.11 (1.11) | 3.69 | 0.93 (1.00) | 3.29 |
| VP8 realtime, cpu-used 8 | 0.94 (0.98) (5 of 7) | 8.63 | 0.69 (0.70) | 7.24 |

Per sequence (full table in `analysis.txt`): the H.264 saving is largest on still and slow
content. PacketVideo full-pel needs 0.60–0.70 of the bits on *heldstill*, but 0.93–0.94 on
foreman and mobile at 176 × 144: without sub-pel motion its prediction is worse than MPEG-4's
half-pel. Quarter-pel brings foreman and mobile to 0.42–0.60, at twice the full-pel cost.
minih264e at speed 10 (integer-pel, no deblocking) is barely better than MPEG-4 on natural clips.
D140's 2.5–3× smaller H.264 files came from the synthetic pan, which favours it. The
references: MPEG-4 at qp 8 is 18–124 kbit/s at 176 × 144 (33–35 dB; mobile 453 kbit/s) and at
qp 6 52–348 kbit/s at 320 × 240.

No motion search saves nothing worth having. On still content MPEG-4's search already stops
early (0.9× the instructions), and on any pan the files grow 11–17 times. A phone is never held
still enough for this.

### Time in the emulator and the handset

`camera-bench` (15-frame GOP, I then P frames over the still-with-box scene / the pan; frames/s
for the encoder alone with AAC, the handset 3–4 times slower; 2026-12-20, debug EL71):

| Encoder | 176 × 144 ms I / P object / P pan | frames/s emulator (handset) | 320 × 240 ms I / P / P | frames/s emulator (handset) |
|---|---|---|---|---|
| MPEG-4 Part 2 | 50 / 26 / 33 | 29–36 (7.3–12.1) | 150–170 / 48 / 87 | 10.8–18.2 (2.7–6.1) |
| PacketVideo H.264 full-pel | 170 / 77 / 81 | 11.5–12.0 (2.9–4.0) | 530–590 / 216 / 219 | 4.1–4.2 (1.0–1.4) |
| PacketVideo H.264 quarter-pel | 170–180 / 137 / 146 | 6.7–7.2 (1.7–2.4) | 520 / 384 / 404 | 2.4–2.5 (0.6–0.8) |
| PacketVideo H.264 intra only (from its I frames) | 170 every frame | about 5.7 (1.4–1.9) | 530–590 every frame | about 1.7 (0.4–0.6) |
| minih264e speed 10 | 100 / 75 / 90 | 11.0–13.0 (2.8–4.3) | 290–300 / 242 / 265 | 3.6–4.0 (0.9–1.3) |
| minih264e intra only (from its I frames) | 100 every frame | about 9.7 (2.4–3.2) | 290–300 every frame | about 3.3 (0.8–1.1) |
| VP8 cpu-used 16 (instructions × MPEG-4's time, not run in the emulator) | about 3.5× MPEG-4 | about 8–10 (2–3) | about 3.3× | about 3–5.5 (0.8–1.4) |

In the recorder's own loop (`camera_record_test.py`, test pattern), MPEG-4 records 11.4
frames/s at 176 × 144 (busy 66 %; handset 4.3–5.8) and 6.4 at 320 × 240 (busy 99 %; 1.6–2.2).
Motion JPEG records 10.9 / 4.1 (handset 2.7–3.7 / 1.0–1.4). PacketVideo's H.264 was not built
into the recorder. With its emulator encode time in place of MPEG-4's, the same loop gives about
9 frames/s at 176 × 144 (handset 2.2–2.9) and 3.0 at 320 × 240 (0.7–1.0). That is half
MPEG-4's handset rate, for 14–19 % smaller files.

### Through the camera

`record_camera.py`, 8 s each, frames/s in the emulator (recorder time per picture; kbit/s with
sound):

| Clip | MP4 176 × 144 | MP4 320 × 240 | AVI 176 × 144 | AVI 320 × 240 |
|---|---|---|---|---|
| foreman | 4.6 (218 ms; 81 kbit/s) | 3.0 (328 ms; 213) | 5.1 (194 ms; 271) | 2.9 (338 ms; 426) |
| mobile | 4.2 (238 ms; 210) | 2.5 (404 ms; 547) | 4.3 (230 ms; 450) | 2.7 (370 ms; 764) |

Through the camera, a picture costs 150–160 ms more than
from the test pattern at 176 × 144, and Motion JPEG keeps pace with MPEG-4. So the CIF capture
and the format-2 read, not the encoder, set the rate there. The encoder is about a fifth of a
176 × 144 picture's time (about 40 ms of 218 for foreman). PacketVideo's H.264 would add about
80 ms (to about 3.4 frames/s) and a free encoder would save at most about 40 ms (to about
5.5 frames/s). Whether the emulator's capture time matches the handset's is not known: the
3–4× CPU factor need not apply to a wait for the sensor's frame. This is the lever for recording
frame rate, not the codec.

### Size, memory, licence, playback

| Encoder | Licence | ARM code (-O2, text + tables) | Work RAM 176 × 144 / 320 × 240 | Container | FW89's player | Elsewhere |
|---|---|---|---|---|---|---|
| MPEG-4 Part 2, PacketVideo | Apache-2.0 | 110 + 11 KB | 221 / 508 KB | MP4 (`mp4v`) | yes; 320 × 240 at 25 frames/s with half-size decoding (doc/spikes/2026-12-19-video-speed.md) | PCs, Android, iOS, browsers' software paths mostly |
| H.264, PacketVideo | Apache-2.0 + Google's patent disclaimer | 96 + 6 KB | 214 / 540–640 KB (two DPB frames bound; it asks for 17) | MP4 (`avc1`, `enc_mp4` already writes it) | decodes, but H.264 Baseline 320 × 240 plays at about 3.3 frames/s in FW89's player | everywhere |
| H.264, minih264e | CC0 | 41 + 3 KB | 157 / 442 KB | MP4 (`avc1`) | as above | everywhere |
| VP8, libvpx | BSD-3-Clause | 352 + 46 KB | 1.27 / 2.87 MB | WebM: no muxer in FW89 yet | yes (matroska, vp8: 320 × 240 at about 21.6 frames/s) | Android, Chrome, Firefox; not older iOS or Windows players |
| Motion JPEG (reference) | MIT (FW89's own `enc_jpeg`) | a few KB | 35 KB writer + a few KB (D140) | AVI | yes | most |

Integration notes if PacketVideo's H.264 is ever wanted:
- it and the MPEG-4 encoder both define the non-static inline `simd_sad_mb`. Linked together,
  the linker keeps one copy, compiled under the other's macros. On the phone this made the H.264
  full search fault at 0xa90000b4; it has to be renamed (`-Dsimd_sad_mb=avc_simd_sad_mb`).
- `PVAVCEncIDRRequest` is a stub that fails, so time-based key frames need a local change or
  `idr_period` in frames (internally `idr_period + 1`; 0 means every frame an IDR).
- it allocates DPB frames by the level's maximum through its callback, but binds only two.

## Decision

Nothing clearly wins:
- **PacketVideo's H.264** at its fast setting gives files 14–19 % smaller at equal quality, for
  2.6–2.9 times the encoder time. On the handset that halves the recorder's frame rate.
  Quarter-pel would make files about a third smaller, but at five times the encoder time.
- **Intra-only H.264** is 4–8 times MPEG-4's work and 5 times its bits.
- **No motion search** saves at most 10 % of the instructions and costs 2–17 times the bits.
- **VP8** costs 3.3–3.7 times MPEG-4's work for equal files (fast setting), and needs 7–9
  times for a third smaller files. It needs 1.3–2.9 MB of RAM and a WebM muxer.
- **minih264e** is no better than MPEG-4 on natural content and three times the work.

MPEG-4 Part 2 with PacketVideo's encoder stays the default, and Motion JPEG in AVI stays the
compatibility option. Nothing is added to the image. For higher recording frame rates, look at
the camera capture path, which takes most of a picture's time in the emulator's camera model.
