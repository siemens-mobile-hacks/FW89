# Video

The video player (D77): `apps/video` on the SDK's `fw89/video.h` (0.21), which wraps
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
  for landscape.
- **Memory:** before opening the decoder, the engine allocates what it will need (a block per
  plane of every picture the codec keeps, the read-ahead queues, the views) and 1.5 MB more,
  in the pieces they will be allocated in, then frees it all; if that fails: *Video too large*.
  Pictures over 2048 x 2048 are refused outright.
- **Seeking** goes to the key frame at or before the time; the sound restarts as a new feed
  from there.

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
holds the decoder's pictures (for 320 x 240 H.264 about 1.3 MB), up to 1.5 MB of read-ahead and
the views.

## Tests

- **Host** (`ctest video.engine`, test/host/video/test_video.py; ASan, and UBSan for FW89's
  code): 16 pairs of containers and codecs decoded frame by frame against the system's ffmpeg
  (mean difference under 1, the RGB565 rounding), scaled and turned views, Info, *Video too
  large*, files that aren't video, A/V sync within 100 ms for each sound codec through audiod's
  service with a real-time output, frames dropped under a slowed decoder while the sound stays
  whole, seek, pause, another app taking the sound, files cut short, and a fuzz of each
  demuxer (`FW89_VIDEO_FUZZ=300` for 300 mutations each).
- **Host UI** (`ctest ui.video.<board>`, test/ui/video.walk): the screens on both boards, on
  clips made by test/ui/videos/make.py.
- **Emulator** (`test/emu/video_test.py`, check.sh's `video` row, EL71 and S75): A/V offset,
  the sound in the WAV capture at its rate, pause, seek, the end, and frames dropped on a heavy
  clip while its tone plays without a gap.

## Not done

- **CPU governor (D70):** decoding keeps the CPU busy, so the idle thread rarely lowers the
  clock while a video plays; a minimum-level request (`CPU_CLIENT_VIDEO`) needs a client in
  `platform/cpu`, which this work stayed out of. audiod's own request (52 MHz while the DSP
  plays) covers videos with sound.
- An icon of its own: videos use the Play icon in Files.
