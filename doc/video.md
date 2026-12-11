# Video

The video player (D77): `apps/video` on the SDK's `fw89/video.h` (0.22), which wraps
`services/video`'s engine on FFmpeg 9.1 (`third_party/ffmpeg`). Files opens videos in it; the
screens are in [ui/README.md](ui/README.md), "Video". The survey that chose FFmpeg is
[spikes/S-video-decoders.md](spikes/S-video-decoders.md).

## What plays

| | |
|---|---|
| Files | 3GP and 3G2, MP4, M4V, MOV, AVI, FLV and F4V, MKV, WebM: by the extension or, without one, by the first bytes (an MP4 with only sound, such as M4A, stays Music's) |
| Picture | H.264 (Baseline, Main and High, 8-bit), MPEG-4 Part 2 (Xvid, DivX 4-6, with B-frames, quarter-pel and GMC), H.263 and H.263+, Sorenson (FLV), DivX 3 and MS-MPEG-4 v1/v2, MJPEG, VP8, VP6 (FLV) |
| Sound | AAC (LC, HE, HE v2), MP3, AMR-NB and AMR-WB through audiod's decoders; PCM (8, 16 and 24-bit, A-law, µ-law) and ADPCM (IMA, MS, QuickTime, Flash) decoded by the player. Other sound (Vorbis, Opus, AC-3) is left out: the picture plays alone, and Info says so |

Not played: 10-bit H.264 (no phone or camera video uses it; refused as damaged), H.265, VP9,
AV1, MPEG-1/2 (not asked for; each would be about 100-250 KB more). A file whose picture is too
large for the memory is refused before anything is allocated: *Video too large*.

## How it works

- **One thread** (the engine, SCHED_FIFO priority 90, 64 KB stack) reads the file through
  libavformat, decodes the picture with libavcodec and scales it into the app's view. The app's
  20 ms timer copies the newest picture into its image element (`fw89_video_frame`).
- **The sound goes through audiod as a feed** ([audiod.md](audiod.md), "Feeds"): the engine
  writes the sound packets into a ring, framed as the files audiod already plays (ADTS, MP3
  frames, AMR storage frames, or WAV for PCM and ADPCM decoded by the engine), and audiod plays
  it as its current track. Volume, EQ, routing, the headset and calls are audiod's as for music;
  the file is read once.
- **The sound is the clock:** the engine asks audiod for the position every 200 ms and smooths
  it between replies. A picture is shown when its time comes; one more than 40 ms late is
  dropped. Without sound (none, or a codec not played) the system clock runs instead.
- **When decoding can't keep up**, frames are dropped and the sound plays on whole. The later
  the picture, the more the decoder skips: the loop filter past 80 ms, the frames nothing refers
  to past 250 ms, everything but key frames past a second. After 500 ms without a picture one
  is shown anyway if it is at most 250 ms late, so a short slow stretch doesn't freeze the
  screen. A video far too heavy becomes a slide show: in the emulator a 480 x 360 H.264 clip at
  30 frames/s showed a picture every second or two, its sound whole and in time.
- **Larger than the screen:** a picture whose long side is at least twice the screen's is
  decoded at half size (a quarter at four times) where the codec allows it (MPEG-4, H.263,
  MJPEG; not H.264 or VP8). Info says *shown at half size or less*.
- **The scaler** fits the picture into the view with its aspect (pixel aspect included),
  nearest-neighbour from the centre of each pixel, BT.601 to RGB565; turned a quarter clockwise
  for landscape. `#` (or Options, Rotate) turns landscape full screen on and off; `0`, which did
  this before, no longer does (the owner's choice, 2026-12-11). The other keys are in
  [ui/README.md](ui/README.md), "Video".
- **Memory:** before opening the decoder, the engine estimates what it will need from the
  stream (below, "Memory"), allocates that and 1.5 MB more, in the pieces they will be
  allocated in, then frees it all; if that fails: *Video too large*. Pictures over
  2048 x 2048 are refused outright.
- **Seeking** goes to the key frame at or before the time; the sound restarts as a new feed
  from there.

## Memory

The estimate (`services/video/src/memest.c`, D77's amendment of 2026-12-11) is what FFmpeg's
decoder will hold for this stream, read from FFmpeg 9.1's code, plus the engine's buffers; the
open test-allocates it with **1.5 MB more for the rest of the phone** (`RESERVE`), a block per
picture plane and per picture table and the rest in 64 KB pieces.

- **A picture** is FFmpeg's frame pool's planes (`get_buffer.c`: 16-pixel width, 32-line
  height, 2 lines more for H.264, VP6 and reduced sizes, 23 bytes per plane) and the codec's
  per-macroblock tables: H.264's motion vectors, macroblock types, QPs and reference indexes
  (`init_table_pools`; at 640 x 480 they are 171 KB beside the 463 KB of pixels), MPEG-4 and
  H.263's (`ff_mpv_init_context_frame`).
- **How many pictures:**
  - H.264: the stream's DPB from its SPS (in the extradata, avcC or Annex B, or else in the
    first packets, AVI's Annex B): `max_dec_frame_buffering` (at least `max_num_ref_frames`)
    when the VUI has a bitstream restriction, else the level's DPB at this size
    (`MaxDpbMbs` / the picture's macroblocks, at most 16), never more than the references and
    the pictures waiting for output together (FFmpeg's `has_b_frames`, from
    `max_num_reorder_frames` or the container's delay); plus 3: the new picture, the previous
    one that `h264_frame_start` releases only after allocating (`h->cur_pic`), and the last
    picture the engine showed. An SPS that can't be read, or none, counts as 10 pictures (the
    earlier estimate).
  - MPEG-4, H.263, Sorenson, DivX 3, MS-MPEG-4: 4 (the two references, the picture decoded,
    the engine's last).
  - MJPEG: 2 (FFmpeg's and the engine's), and two frame-sized buffers (the packet and the
    unescaped scan); VP8: 6 (`vp8.c`'s five frames and the engine's); VP6: 6.
- **The decoder's own tables:** H.264 820 KB (the `H264Context` 284 KB, two PPSs at 174 KB
  each, whose dequantisation tables cover every QP up to 14 bits, two SPSs, the slice context)
  and 192 bytes a macroblock; MPEG-4 and H.263 the edge-emulation and scratch buffers
  (408 lines of the picture's width) and `ac_val` (32 bytes per 8 x 8 block).
- **The read-ahead** follows the stream: video packets for 3 s at its bit rate (384 KB to
  1.5 MB; 1.5 MB when the bit rate is unknown), sound for 4 s (64 KB to 256 KB); a queued
  packet counts 256 bytes more than its data (AVPacket, buffer reference, padding). audiod's
  feed (128 KB), the views (the screen's size, twice, in RGB565) and 256 KB for the rest come
  on top.

**Measured** (`ctest video.memory`, test/host/video/test_memory.py): the decoder's real peak
heap, every block the decoder allocated counted with ASan's allocator hooks and 32 bytes of
heap overhead each, on the 64-bit host (larger than the ARM's), against the estimate, for 72
clips (2 s at 25 frames/s, 320 x 240 to 1280 x 720, decoded on both boards' screens). The
estimate is never below it:

| Clips | Estimate / real |
|---|---|
| H.264 Baseline, 1, 2, 4 references | 1.35-1.82 |
| H.264 Main with B-frames, 1, 2, 4 references; High in AVI | 1.13-1.27 |
| MPEG-4 ASP with B-frames (Xvid; quarter-pel) | 1.02-1.08 |
| H.263 | 1.18-1.26 |
| MJPEG 4:2:0, 4:2:2 | 1.14-1.99 |
| VP8 | 1.67-1.80 |

The H.264 margin is mostly the third extra picture, held only when frames are dropped, and the
second PPS, held only while an in-band PPS replaces the first; MJPEG's is its frame-sized
buffers. In the emulator (ARM, the engine and libavformat included) the heap grew by 3.5 MB
with test/emu/video_test.py's large.mp4 open (640 x 480 Baseline with sound; estimated at
4.6 MB without the margin) and by 5.4 MB with wide.mp4 (1024 x 576; 7.3 MB).

**What opens:** the estimate with the 1.5 MB margin (MB of 1024 x 1024 bytes) for 2 s clips
at typical bit rates (0.5 Mbit/s at 320 x 240 to 2.5 Mbit/s at 1280 x 720) with AAC sound,
before and now, against the free heap at idle in the emulator ("fw89 heap" before the first
open in test/emu/video_test.py: EL71 13,199,512 bytes, 12.6 MB; S75 13,037,416 bytes,
12.4 MB, its largest block as large) and the 7.6 MB (7,600,000 bytes) of the S75 in the
owner's logs. The open's test allocation decides on the phone; a fragmented heap opens less.

| Video | Size | Estimate EL71; S75 (before → now) | EL71, emulator | S75, emulator | S75, 7.6 MB |
|---|---|---|---|---|---|
| H.264 Baseline, 1 reference | 320 x 240 | 5.4 → 4.1; 5.2 → 3.9 | opens | opens | opens |
| | 480 x 360 | 7.0 → 5.0; 6.8 → 4.8 | opens | opens | opens |
| | 640 x 480 | 9.1 → 6.1; 8.9 → 5.9 | opens | opens | **opens** (refused before) |
| | 848 x 480 | 10.6 → 7.1; 10.4 → 6.9 | opens | opens | **opens** (refused before) |
| | 1024 x 576 | 13.4 → 8.8; 13.2 → 8.6 | **opens** (refused before) | **opens** (refused before) | refused |
| | 1280 x 720 | 18.4 → 12.2; 18.2 → 12.0 | **opens** (refused before) | **opens** (refused before) | refused |
| H.264 Baseline, 3 references | 480 x 360 | 7.0 → 5.7; 6.8 → 5.5 | opens | opens | opens |
| | 640 x 480 | 9.1 → 7.3; 8.9 → 7.1 | opens | opens | **opens** (refused before) |
| | 848 x 480 | 10.6 → 8.7; 10.4 → 8.5 | opens | opens | refused |
| | 1024 x 576 | 13.4 → 11.1; 13.2 → 10.9 | **opens** (refused before) | **opens** (refused before) | refused |
| | 1280 x 720 | 18.4 → 15.8; 18.2 → 15.6 | refused | refused | refused |
| H.264 Main, B-frames (x264's defaults: 3 references, B-pyramid) | 480 x 360 | 7.0 → 6.1; 6.8 → 5.8 | opens | opens | opens |
| | 640 x 480 | 9.1 → 7.9; 8.9 → 7.7 | opens | opens | refused |
| | 848 x 480 | 10.6 → 9.5; 10.4 → 9.3 | opens | opens | refused |
| | 1024 x 576 | 13.4 → 12.2; 13.2 → 12.0 | **opens** (refused before) | **opens** (refused before) | refused |
| | 1280 x 720 | 18.4 → 17.7; 18.2 → 17.4 | refused | refused | refused |
| MPEG-4 ASP with B-frames, H.263, MJPEG 4:2:2 | 176 x 144 to 1280 x 720 | 3.8-5.1 → 2.7-5.5 | opens | opens | opens |

Every H.264 clip of 320 x 240 and less opens on both phones (3.4-4.6 MB). MPEG-4, H.263 and
MJPEG decoded at a reduced size can count more than before (1280 x 720 MPEG-4: 4.4 → 5.3 MB):
the earlier estimate left out their tables at the full size, which the decoder holds (1.9 MB
measured against 0.5 MB estimated).

## Speed limits (estimates)

From the survey's instruction counts on the ARM926 at 208 MHz, of which about 130-150 MHz is
left for the picture after the sound, the scaler, the display and the system:

| Video | EL71 (240 x 320) | S75 (132 x 176) |
|---|---|---|
| 176 x 144 (3GP from phones), any codec, 15 frames/s | smooth | smooth |
| 320 x 240, MPEG-4 / Xvid / DivX, H.263, 25 frames/s | smooth (busy scenes with B-frames: about 20) | smooth |
| 320 x 240, H.264 Baseline or VP8, 25 frames/s | smooth when calm; busy scenes drop frames | the same |
| 320 x 240, H.264 Main or High | about 15-20 frames/s | the same |
| 320 x 240, MJPEG | about 15 frames/s | about 25 (decoded at half size) |
| 480 x 360 and 640 x 480, MPEG-4 | 15-25 frames/s at half size (640 x 480) | 15-25 (half or quarter size) |
| 480 x 360 and up, H.264 or VP8 | plays with many frames dropped, the sound whole | the same |

In plain words: phone videos (3GP) and QVGA Xvid/DivX play smoothly on both phones; QVGA H.264
plays, dropping frames on busy scenes; anything larger plays with the sound whole and the
picture jumping. The S75's smaller screen doesn't make H.264 faster (FFmpeg's H.264 decoder has
no reduced-size decoding), only MPEG-4 and MJPEG.

## Size

Linked into the EL71 debug image (`-Os` for FFmpeg, `-O2` for the engine):

| Part | Flash | Static RAM |
|---|---:|---:|
| FFmpeg (libavformat, libavcodec, libavutil; patches 0001-0004) | 1,181 KB | 702 KB |
| services/video (engine, scaler) | 17 KB | 11 KB |
| apps/video and the SDK's video.c | 7 KB | 0 |

The static RAM is FFmpeg's VLC tables, filled the first time each decoder opens (`rl_vlc_table`,
`vlc_buf` for H.263/MPEG-4/DivX 3 and H.264's coefficient tables). While a video plays the heap
holds the decoder (its pictures and tables: for 320 x 240 H.264 Baseline about 1 MB), the
read-ahead (384 KB to 1.5 MB, by the bit rate) and the views; "Memory" below.

## Tests

- **Host** (`ctest video.engine`, test/host/video/test_video.py; ASan, and UBSan for FW89's
  code): 16 pairs of containers and codecs decoded frame by frame against the system's ffmpeg
  (mean difference under 1, the RGB565 rounding), scaled and turned views, Info, *Video too
  large*, files that aren't video, A/V sync within 100 ms for each sound codec through audiod's
  service with a real-time output, frames dropped under a slowed decoder while the sound stays
  whole, seek, pause, another app taking the sound, files cut short, and a fuzz of each
  demuxer (`FW89_VIDEO_FUZZ=300` for 300 mutations each).
- **Host memory** (`ctest video.memory`, test/host/video/test_memory.py): the SPS reader
  against ffmpeg's `trace_headers` on x264's streams (avcC and Annex B), hand-made SPSs
  (scaling lists, emulation prevention, a cut VUI, values FFmpeg refuses, which fall back to
  10 pictures), the engine on a broken avcC and on AVI's in-band SPS; and the estimate against
  the decoder's real peak heap for the clip matrix above (`vidtool mem`), the table written to
  `build/host/video-work/video/memory.txt`.
- **Host UI** (`ctest ui.video.<board>`, test/ui/video.walk): the screens on both boards, on
  clips made by test/ui/videos/make.py.
- **Emulator** (`test/emu/video_test.py`, check.sh's `video` row, EL71 and S75): A/V offset,
  the sound in the WAV capture at its rate, pause, seek, the end, frames dropped on a heavy
  clip while its tone plays without a gap, 640 x 480 and 1024 x 576 H.264 Baseline clips
  opening and playing (the earlier estimate refused the first with the S75's 7.6 MB, the
  second with the emulator's 12.4-12.6 MB), and a 1920 x 1080 one refused (*Video too
  large*).

## Not done

- **CPU governor (D70):** decoding keeps the CPU busy, so the idle thread rarely lowers the
  clock while a video plays; a minimum-level request (`CPU_CLIENT_VIDEO`) needs a client in
  `platform/cpu`, which this work stayed out of. audiod's own request (52 MHz while the DSP
  plays) covers videos with sound.
- An icon of its own: videos use the Play icon in Files.
