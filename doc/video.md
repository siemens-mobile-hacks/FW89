# Video playback

How FW89 plays video files: the formats, the engine, how pictures stay with the sound, the memory
check, measured speed and how to convert files for the phones. The player's screens and keys are in
[ui/README.md](ui/README.md), "Video"; recording is in [video-recording.md](video-recording.md).

The player is `apps/video`. It uses the SDK's `fw89/video.h` (`sdk/src/video.c`), which wraps the
engine in `services/video`, which runs FFmpeg 9.1's demuxers and video decoders
(`third_party/ffmpeg`, LGPL-2.1-or-later; its local patches are listed in
[PROVENANCE](../third_party/ffmpeg/PROVENANCE)). Files opens videos in it. FFmpeg can be in the
image or a library package ([apps-store.md](apps-store.md)); without either an open returns
`-ENOPKG`, and Video says whether FFmpeg is missing, not for this FW89, short of memory or held by an
installation. A few formats need a second package ([below](#two-packages)).

**Reading the numbers here.** Unless a line says *handset*, a measurement is from the emulator with
`PMB887X_MEMORY_TIMING=1`. The emulator's ARM is faster than the phone's: the working estimate is
two to four times. A clip that plays in full with the CPU 60 % busy in the emulator is probably
overloaded on a phone.

## What plays

| | |
|---|---|
| Files | 3GP and 3G2, MP4, M4V, MOV, AVI, FLV and F4V, MKV, WebM, TS (M2TS, MTS), MPG and VOB (MPEG program streams), OGV (Ogg with Theora). Recognised by the extension or, without one, by the first bytes. An MP4 or Ogg with only sound belongs to Music |
| Picture | H.264 (Baseline, Main, High; 8-bit), H.265/HEVC (Main, 8-bit), MPEG-4 Part 2 (Xvid, DivX 4–6, with B-frames, quarter-pel and GMC), H.263 and H.263+, Sorenson (FLV), DivX 3 and MS-MPEG-4 v1/v2, Microsoft Video 1 (16-bit), MJPEG, VP8, VP6 (FLV), MPEG-1 and MPEG-2, Theora |
| Sound, decoded by audiod | AAC (LC, HE, HE v2; mono and stereo), MP3, AMR-NB, AMR-WB |
| Sound, decoded by the player | Opus, Vorbis, FLAC, AC-3, PCM (8 to 32-bit, float, A-law, µ-law, DVD, Blu-ray), ADPCM (IMA, MS, QuickTime, Flash) |

- **Refused:** 10-bit H.264 and HEVC, 8-bit Microsoft Video 1, VP9, AV1 and WMV (*This video's
  format isn't supported*), and RGB pictures in MJPEG, H.264 or HEVC, which may show only at the first
  picture: playback ends there with the same message (`VIDEO_FAILED`); a picture over 2048 × 2048 pixels or one the
  phone's memory can never hold (*Video too large*, see [Memory](#memory)).
- **Played silently**, on the system clock, with the toast *No sound: <codec>*: MP2, E-AC-3, DTS,
  TrueHD, WMA, ALAC, and AAC with more than two channels. AC-3 too when its package is missing.
- **Tracks:** the first video stream with a decoder (never a cover or attached picture), and the
  sound track the player can decode, preferring mono or stereo to more channels, then the file's
  default track.

## Two packages

| Package | Holds | On the phone |
|---|---|---|
| `ffmpeg` | the demuxers, H.264, MPEG-4 Part 2, H.263 and Sorenson, MS-MPEG-4, MPEG-1/2, VP8, MJPEG, Video 1; FLAC, PCM and ADPCM; every parser but HEVC's | preinstalled |
| `ffmpeg-extra`, *Extra video codecs* | HEVC, Theora, VP6 and AC-3 with its transforms | preinstalled on EL71, E71, S75 and S68. The SGOLD phones get it as a file beside the install files, `…_SGOLD_Extra_video_codecs.pkg89` |

- **When it is opened:** the engine opens `ffmpeg-extra` when the picture or the sound to play is in
  one of its codecs, and closes it after the last video (`ff_hold_extra()` in `services/video/src/ff.c`). A
  file that had to be probed (FLV, TS) is then opened again, because the probe uses the decoders.
- **Without it** such a picture isn't opened: Video says *This video needs the Extra video codecs
  package*. A picture that does play with AC-3 sound plays silently, with a toast that names the package.
  Everything else plays as always.
- **It belongs to one build of `ffmpeg`.** It uses about 135 of FFmpeg's internal functions and
  tables, listed in `third_party/ffmpeg/package/exports_extra.h`, and their structures. So `ffmpeg` exports a name
  made from a hash of FFmpeg's sources and build rules (`tools/video/ffmpeg_build.py`), which
  `ffmpeg-extra` imports. The store refuses to install one for another build, and an update of `ffmpeg`
  alone leaves the old one *needing a rebuild*; Video then asks for the file of this version. An FW89
  update that doesn't touch FFmpeg keeps the pair.
- **Order:** installed first, `ffmpeg-extra` waits for `ffmpeg`. Uninstalling `ffmpeg-extra` changes nothing
  else. Uninstalling `ffmpeg` lists it among the users.
- **Moving a codec** between the two: `EXTRA` and `EXTRA_SOURCES` in `tools/video/vendor_ffmpeg.py` with a new
  run of it, `package/extra.c`, and `extra_codec()` in `services/video/src/engine.c`. The link of
  `ffmpeg-extra` names what `exports_extra.h` still lacks.

## How it works

- **One engine thread** (SCHED_FIFO 90, 64 KB stack) opens and probes the file, demuxes, decodes and
  scales. `fw89_video_open` only waits for its answer. FFmpeg's probe opens decoders that build
  tables on the stack, so it must not run on a caller's thread: it overflowed the UI's 16 KB stack
  into another thread's. FFmpeg is configured without threads, so only one video is open at a time.
- **The app's timer** copies or sends the newest picture. It runs every 20 ms, every 40 ms for
  compact or full-screen playback at up to 12 fps without the overlay, and every 10 ms while playing
  at 24 fps or more if the picture has over 16K pixels on the screen: a full one takes the panel
  31 ms of the 40 at 25 fps.
- **Reading:** four windows of 32 KB, starting at 4 KB file boundaries and aligned in memory to a
  cache line so that the card's DMA writes into them directly. Four, because an MP4 whose sound
  follows its picture is read in two places at once.
- **Probing** stops at 0.5 s of the file or 512 KB. When an H.263 track has no dimensions the time
  limit is 2 s: the S75's camera writes one second of AMR before the first picture of its 3GPs.
- **The CPU** is held at 208 MHz while playing (`CPU_CLIENT_VIDEO`), within the user's cap in
  Settings. `platform_log_quiet()` keeps the log from being written to flash during playback; it
  still writes before its 16 KB ring would lose lines.
- **Seeking** goes to the key frame at or before the time and restarts the sound as a new feed. A
  Matroska or AVI file may mark every H.263 packet as a key frame, so the engine reads the picture
  type itself (PTYPE or PLUSPTYPE): starting on a predicted picture shows garbage until the next
  key frame. The search for the first picture ends after 5 s or at the next command.
- **Joined MPEG streams** (TS and PS): when a stream's decoding times go back by more than 1 s, or
  ahead by more than 3 s without the other stream being there, the file is taken as two recordings
  joined. The later times are shifted to go on where the earlier ones ended, by the same amount for
  picture and sound. The sound sets the shift, because a feed plays without gaps. A seek keeps the
  shift for times after the join; before it the file's own times count again. The length shown
  is still FFmpeg's, from the file's first and last times: it can be too short or far too long.
- **AVI timestamps:** the AVI demuxer gives B-frames their decoding time and leaves the others
  without one. If the first packet after a start or seek has no time, every packet's decoding time
  joins the calibration, and once a packet with a time appears the first offset holds.
- **Leaving the player** for another app closes the file; coming back opens it again, paused at the
  same position. A call and unplugging the headset pause the video, and it stays paused.
  An alarm or a message's tone pauses it too, but it goes on after that, as music does.
- **The FFmpeg packages** are opened with the first video that needs them and closed after the last.
  Meanwhile the store can't write to them.
- **Profiles and levels** in Info come from `services/video/src/profile.c`, because FFmpeg's
  `CONFIG_SMALL` leaves its own names out. HE-AAC signalled implicitly shows as LC, and AAC in a
  transport stream shows no profile.

## Sound

The engine writes the sound into an audiod feed ([audiod.md](audiod.md), "Feeds"), a 128 KB ring,
and audiod plays it as its current track. Volume, equaliser, routing and calls work as for music,
and the file is read once.

- **What goes in:** ADTS frames, MP3 frames, AMR storage frames, or WAV for sound the engine
  decodes. An AAC header and its payload enter the ring together. A packet that doesn't fit stays
  queued; decoded PCM that doesn't fit is staged and written in order, up to 32 KB at a time. The
  end is marked only after the queue and the staged PCM have drained.
- **Integer decoders only** (`services/video/src/pcm.c`): Opus through libopus's fixed-point
  decoder, Vorbis through audiod's Tremor, FLAC and AC-3 through FFmpeg. The ARM926 has no FPU:
  FFmpeg's float Opus, Vorbis and AAC decoders cost 218, 105 and 113 million instructions per second
  of stereo sound, 7 to 15 times the integer ones.
- **Vorbis** shares Tremor with Music. In flash images Video opens `vorbisdec` from the
  [codecs package](audiod-decoders.md) when a Vorbis track wins sound selection. If the library
  or its `dec_vorbis_packets_v1` export is missing, Video selects another playable track or
  reports silent playback. FFmpeg supplies the three headers and timestamped packets. Tremor
  keeps each stream separate and flushes after a seek. Video handles timestamps and mixes
  up to eight channels down to stereo.
- **More than two channels** are mixed to stereo: front at full level, centre and surround at
  −3 dB, LFE left out, scaled so that nothing clips.
- **Start:** if the sound's read-ahead is full before the first video packet arrives, the sound
  starts alone and the first picture waits for its time. A shorter sound-only beginning is skipped:
  playback starts at the first picture.
- **Another client that takes audiod**, or a call, leaves the video playing silently on the system
  clock. The next Play or seek starts the sound again with a new feed, Play from the key frame at or
  before the position, unless another app's track is playing or audiod refuses it (a call).
- **A new sample rate, profile or number of channels** in the middle of a file, as in joined
  transport and program streams: audiod plays one format a track, so the feed plays out and a new one
  starts. Three packets in a row must agree, or three decoded blocks where the player decodes the
  sound; a single different one is damage and is left out. If audiod stops for another reason, the
  picture plays on without sound, on the system clock from where it is.
- **A video that fails** pauses its track, so the sound doesn't play on.
- **Reserves:** a feed keeps 600 ms of PCM ahead before audiod lowers its decoder's priority (a
  music file 300 ms). Sound the engine decodes itself runs 150 ms ahead of the picture, or 300 ms at
  rates up to 22.05 kHz, for 32 kHz H.263 at 25 fps and more, and for H.263 whose decode takes 65 %
  of the frame time or more; Microsoft Video 1 at 25 fps with 32 kHz sound reads 100 ms ahead after
  its start. Why 24 kHz stays at 150 ms, and the DSP's share of the resampling:
  [video-audio-dsp.md](video-audio-dsp.md).
- **Native FLAC:** with `audio.dsp_decoders = 2` in an image's test configuration, FLAC of one
  or two channels, 4 to 16 bits, blocks up to 4,608 samples and frames up to 20,464 bytes goes to
  audiod undecoded.

## Pacing

The sound is the clock and is never held back. The engine asks audiod for the position every 200 ms
and smooths it in between; without playable sound the system clock runs. When decoding can't keep
up, pictures are dropped.

**The ordinary policy**, by lateness:

| Late by | The engine |
|---|---|
| 40 ms | skips pictures no other picture needs |
| 150 ms | also skips the loop filter |
| 300 ms | jumps to the newest key frame in the read-ahead that is due within the next 150 ms |
| 1 s | decodes key frames only, if they come at least every 2 s |

From 120 ms late, the codecs that can change to the clock-based policy (below) may jump too if key
frames are at most 2 s apart: with the short sound reserve (see [Sound](#sound)) to a key due within
one decode time, and H.263 already skipping the loop filter to a key that is due now. After 12
pictures less than 10 ms late the policy relaxes one step; after a single one for reordered MPEG-4
and MPEG-1/2, and when leaving keys-only decoding without reordering. A picture is shown when it is
up to 120 ms late; after 500 ms without a picture up to 250 ms; and with sparse key frames after 100
ms at any lag.

**The clock-based policy** is used for H.264, HEVC, VP8 and MJPEG from the start. MPEG-4 Part 2,
DivX 3, MS-MPEG-4 v2, H.263, Sorenson, Microsoft Video 1 and Theora switch to it when their pictures
aren't reordered, two in a row are over 120 ms late and the average decode takes longer than a frame
interval (Microsoft Video 1 also needs key frames at most 2 s apart). Without a known frame rate
they never switch. A brief stall therefore doesn't change how a clip is decoded.

1. Past 20 ms late, skip pictures no other picture needs. Past 120 ms, skip the loop filter too.
   Show a picture 120 to 250 ms late only if the last one was at least 100 ms ago; discard older
   ones before scaling. The codecs that change over to this policy, but for Microsoft Video 1, show
   every picture they decode when converting it takes at most a third of the time of decoding it or
   both fit into the time of a picture, and otherwise one each 100 ms, however late.
2. While skipping, look for the newest key frame due within the estimated decode time (packet times
   smoothed by a quarter, plus the reorder depth), at most 500 ms ahead. After a chain was given up,
   H.263 and H.264 without reordering may start the next key up to three decode times early, and
   H.264 with a reorder depth of two or more, an estimate of 500 ms or more and keys at least 1 s
   apart up to 850 ms early, looking through 28 packets. A picture that is ready early waits for its
   time. MJPEG can start at any picture: it budgets one decode and jumps without a flush.
3. While skipping the loop filter, keep 16 video packets queued so that a due key frame is visible.
4. When a picture more than 300 ms late is followed by a later one, give the prediction chain up.
   The codecs that change over, but for Microsoft Video 1, stay in it to 1 s, or to 2 s if key frames
   are more than 2 s apart: a late picture that moves is better than one that stands still. Then
   discard packets at playback speed, keep the sound fed and resume at a key frame. No second jump
   before the first picture of the new chain.
5. H.264 and HEVC can hold a key frame in the reorder buffer. When decoding it and its reorder depth
   would take as long as the last key interval (at most 2 s) or 500 ms, drain it at once.
6. An H.264 stream's opening IDR is released at once (FFmpeg patch 0013), and recovery at the start
   begins at 300 ms.

**Never drop arbitrary references.** A B-frame can itself be a reference; dropping every B-frame or
every nth packet corrupts what follows.

**Limit.** If the references alone take longer than playback, the last picture stays until the next
key frame. With keys 5 to 10 s apart that is a long hold; a key every 1 to 2 s avoids it.

## Views and smaller decoding

- **Fit:** the scaler (`services/video/src/scale.c`, `scale_armv5te.S`) fits the picture into the
  view with its pixel aspect, by nearest neighbour from pixel centres, BT.601 to RGB565. It has fast
  paths for the native size, 3:2, 2×, a 4:3 reduction, a quarter turn at native size and RGB555.
  Gray pictures go through it as 4:2:0 with one neutral chroma line.
- **To VUY words**, for the EL71's direct output: one loop for the native size and one for every
  other scale and turn, which takes each column's place from a table. Both store eight words at a
  time, because the output isn't in the cache and a single store costs the SDRAM almost as much as
  eight. Turned pictures go in strips of 16 columns, so that the source rows stay in the cache.
- **Full screen** (`#`) turns a landscape picture a quarter counter-clockwise, as the stock player
  does ([hw/stock-video-rotation.md](hw/stock-video-rotation.md)), and a square one too, which the
  stock doesn't; portrait pictures stay upright. The time and progress bar appear only while
  scrubbing and for 2 s after a seek, play or pause.
- **Larger than the screen:** when the long side is at least twice the screen's, MPEG-4 Part 2,
  H.263, Sorenson, DivX 3, MS-MPEG-4, MJPEG and MPEG-1/2 are decoded at half size (a quarter at four
  times). Info says *shown at half size or less*. H.264, HEVC, VP8 and Microsoft Video 1 have no
  such reduction.
- **Smoother video** (an option, saved) allows the reduction down to a long side of 160 pixels;
  **Full detail** restores the normal rule. Changing it can jump back to the previous key frame.
- **Compact view** (`0`, until the player closes) limits each side to 160 pixels or the source's
  long side.
- **Start full screen / Start with bars** (saved) choose how a video opens.
- **The technical overlay** (`*`) shows the file's name, the last second's fps and drops, the coded and
  drawn sizes, the picture's codec, profile, level and bit rate, and the sound's.
  `fw89 video overlay` prints it.
  While playing a VUY picture the engine draws it into the picture (`fw89_video_over`). Paused, or
  over an RGB565 picture, it makes the picture go through the UI, which is slower.

## Display path

A picture nothing covers goes straight from the engine's buffer to the panel, with the technical
overlay if it is a VUY picture that plays. When a toast, a dialog or the time covers it, or the
overlay another picture, it goes as RGB565 through LVGL. The time doesn't cover it
while playing if it fits in the black bar beside the picture. How the direct path works, its checks
and its measurements: [display-path.md](display-path.md).

| Phone | Default |
|---|---|
| EL71, E71 | Video-level pictures as VUY words, converted to RGB565 by the display interface's colour matrix, in firmware images. MJPEG, Microsoft Video 1 and other full-range pictures go directly as RGB565 |
| S75, S68, C81 | RGB565 through LVGL. Compact view sends an uncovered RGB565 picture directly |

- **Direct LCD (test)** on the S75 turns the colour matrix on until the player closes; **Normal
  display** turns it off. It hasn't been checked on an S75's panel.
- VUY takes four bytes a pixel. If the memory estimate or a buffer doesn't fit, that open stays at
  RGB565.
- The decoder waits up to 30 ms for the UI to take a VUY picture of 25 fps H.263, up to 20 ms from
  there to 30 fps, and not at all when it is overloaded.
- **Microsoft Video 1** reports the blocks that changed, so only those are converted; no history, or
  more than 20 % changed in an upright picture, converts the whole picture. The engine lets go of
  the shown picture before the next packet, otherwise FFmpeg copies the whole picture each time.

## Memory

Before the decoder opens, `services/video/src/memest.c` estimates what FFmpeg will hold for this
stream and adds the engine's buffers. The open test-allocates that in the pieces it will need, less
the 237,568 bytes it already holds, and then wants **1.5 MB (1,572,864 bytes) more free** for the
rest of the phone, in blocks of any size. Otherwise the clip is refused, and the console says why:

    video: no room now: <pictures>, decoder <bytes>, buffers <bytes> and 1572864 more; heap free <bytes>, largest <bytes>

- **Not enough memory** (`-ENOMEM`, on the console `no room now`): it would play with the other apps
  closed. The centre key tries again.
- **A stream larger than its container says** is held to a limit, because the estimate is made from the
  container's size (for H.264 the SPS's as well). The decoder's `max_pixels` (`pixel_limit()` in
  `engine.c`) is that size, or two or four times as much if there is room for it. Larger pictures
  aren't decoded. FFmpeg patch 0028 checks it for MPEG-1, MPEG-2, MPEG-4 and H.263 before their
  tables are allocated.
- **Video too large** (`-EFBIG`, `too large`): it needs more than the phone ever has, which is the whole
  heap less what is in use when a clip opens and no other app runs (`vmem_ever_fits()`):

| | Heap | In use | Reckoned as |
|---|---|---|---|
| S66 | 6.81 MB | 2.83 MB | 2.7 MB, on every heap up to 8 MB |
| S75 | 15.33 MB | 3.52 MB | 3.4 MB |
| EL71 | 15.37 MB | 3.84 MB | 3.4 MB |

**Pictures held:**

| Codec | Pictures |
|---|---|
| H.264 | The DPB from the SPS (`max_dec_frame_buffering`, else the level's at this size, at most 16), never more than references plus reordered pictures; plus 3 (the new one, the one released late, the one shown). 10 if the SPS can't be read |
| HEVC | `sps_max_dec_pic_buffering`, at most what the level allows, plus 2; 18 without a readable SPS or level |
| MPEG-4 Part 2, H.263, Sorenson, DivX 3, MS-MPEG-4, MPEG-1/2 | 4 |
| Theora | 4, and 1,280 KB of tables |
| Microsoft Video 1 | 2, and 32 KB |
| MJPEG | 2, and two buffers of a frame's size |
| VP8, VP6 | 6 (VP6 with alpha 10) |

A picture is FFmpeg's padded planes and the codec's tables per macroblock. H.264 adds 820 KB of
tables and 192 bytes a macroblock.

**Buffers:** video packets for 3 s at the stream's bit rate (384 KB to 1.5 MB), sound for 4 s (64 to
256 KB), the larger figures when the bit rate isn't known, 256 bytes more per queued packet, the
feed (128 KB), two pictures of the screen's size and 384 KB for the rest.

`ctest video.memory` compares the estimate with the decoder's real peak for 72 clips; it is never
below it (1.02 to 1.99 times). Estimates with the margin, in MB, EL71; S75:

| Video | 320 × 240 | 640 × 480 | 848 × 480 | 1024 × 576 | 1280 × 720 |
|---|---|---|---|---|---|
| H.264 Baseline, 1 reference | 4.1; 3.9 | 6.1; 5.9 | 7.1; 6.9 | 8.8; 8.6 | 12.2; 12.0 |
| H.264 Baseline, 3 references | | 7.3; 7.1 | 8.7; 8.5 | 11.1; 10.9 | 15.8; 15.6 |
| H.264 Main, B-frames (x264's defaults) | | 7.9; 7.7 | 9.5; 9.3 | 12.2; 12.0 | 17.7; 17.4 |

MPEG-4 Part 2, H.263 and MJPEG need 2.7 to 5.5 MB at any size up to 1280 × 720. Free heap at idle:
about 12.5 MB in the emulator (flash boot), 7.6 MB in the logs of the owner's S75, about 6 MB on an
EL71 booted from RAM. On a RAM boot a 320 × 240 HEVC file can be refused after another video.
The RAM-boot image leaves FFmpeg out: run `ffmpeg.pkg89` from the card for the formats that need it.
1080p H.264 needs about 86 MB and is always refused.

A long file's index also takes heap before the check: an 18-minute 3GP held about 2.3 MB on the
host.

## Speed

**What to expect.** Estimates from emulator measurements, for both phones:

| Video | Plays |
|---|---|
| 176 × 144 phone video (MPEG-4 or H.263 3GP) | every frame |
| 320 × 240 MPEG-4 Part 2 or H.263, 25 fps | smooth in the emulator; the EL71 handset log below was far slower |
| 320 × 240 H.264 Baseline or Main, calm | 12 to 20 fps |
| 320 × 240 H.264 High, busy, or with 10 s between key frames | a few fps, with long holds |
| 320 × 240 HEVC | about 3 fps |
| 480 × 360 and larger, H.264 or VP8 | a slide show with whole sound |

**On the handset** (EL71, the owner's log of 2026-12-20, before the later decoder and pacing work):

| File | Pictures shown per second |
|---|---|
| Microsoft Video 1, 320 × 240, 25 fps | 13.84 and 12.31 |
| H.263+, `el71-hq` preset at 25 fps | 3.33 to 9.61 |
| H.264 with 48 kHz stereo AAC | none reached the UI |

The H.263+ runs also had time-outs of the DSP's AAC and MP3 synthesis and a DSP restart, whose cause
is open ([emu-gaps](emu-gaps/2026-12-20-dsp-jobs-time-out-on-handset.md)). **The rate of the current
H.263 path on an EL71 is not verified**
([emu-gaps](emu-gaps/2026-12-21-el71-h263-display-timing.md)). Playback speed on an S75 handset has
not been measured.

**In the emulator:** pictures shown of 200, and CPU busy, for the same source encoded each way at
25 fps:

| Codec | EL71 320 × 240 | EL71 160 × 120 | S75 320 × 240 | S75 160 × 120 |
|---|---|---|---|---|
| Microsoft Video 1 | 197, 61 % | 197, 57 % | 196, 56 % | 198, 53 % |
| MPEG-4 Part 2 | 194, 86 % | 190, 57 % | 180, 97 % | 196, 67 % |
| H.263+ | 199, 82 % | 191, 62 % | 176, 93 % | 197, 72 % |
| MJPEG | 193, 89 % | 191, 56 % | 178, 97 % | 197, 67 % |
| MPEG-2 | 116, 92 % | 192, 67 % | 76, 94 % | 197, 74 % |
| VP8 | 116, 99 % | 189, 87 % | 82, 98 % | 181, 91 % |
| H.264 Baseline | 30, 78 % | 169, 94 % | 31, 82 % | 162, 92 % |
| HEVC | 1, 89 % | 27, 80 % | 0, 86 % | 29, 81 % |

**Build flags and placement.** FFmpeg is ARM code at `-Os`; files where it pays are at `-O2` or
`-O3` (`third_party/ffmpeg/CMakeLists.txt`): HEVC at `-O2` takes 20 % fewer instructions per frame
for about 60 KB, MPEG-4 Part 2 block decoding 12 % fewer. `-O2` for all of FFmpeg would cost 455 KB
for about 3 %. On SGOLD2 the FFmpeg package maps about 60 KB of hot code into SDRAM while it is open
([placement list](../third_party/ffmpeg/package/sgold2.hot)); an image with FFmpeg in it copies its
hot code to SDRAM at start. FW89's ARMv5TE assembly and the other decoder patches give FFmpeg's
exact output, or for the simple IDCT stay within its reference test, and are described in
[PROVENANCE](../third_party/ffmpeg/PROVENANCE).

**Why the DSP doesn't decode video.** Each 16-bit word shared with the DSP costs the ARM about 0.34
µs. The 128 words of one 8 × 8 transform take about 44 µs to move, and the ARM does the transform in
about 10 µs.

### Spurious wakeups

In NuttX 13.1.1 a timed wait on a condition that times out stays counted as a waiter. Every later
broadcast then posts once for each such wait, and the next waits return at once: about 2,000
wake-ups a second in the engine. NuttX patch 0012 takes a timed-out waiter off the count. It saved
10 to 25 % of the ARM's time on most clips, and audiod and telephony use the same kind of wait.

### Measuring on a phone

Play in full screen without the overlay. At the end, on an error or when leaving, an image
prints two lines without the file's name: `video timing` and

    video summary: end H.264 160x90@25.00 ms=6960 segments=1 decoded=174 shown=174 dropped=0 skipped=0 ui=174 copied=0 direct=174 vuy=174 rgb=0 shown_fps=25.00 ui_fps=25.00 direct_fps=25.00

| Field | Meaning |
|---|---|
| `ms` | playing time without opening, pauses, seeks and a sound-only tail; `segments` counts its pieces |
| `decoded`, `dropped`, `skipped` | pictures decoded, discarded after decoding, and packets passed over |
| `shown`, `ui` | pictures the engine released, and distinct pictures the UI took |
| `copied`, `direct` | taken by the compositor, or sent straight to the panel, as `vuy` or `rgb` |
| `key_ms`, `decode_ms` | the last interval between keys, the smoothed decode time (0: none yet) |
| `late`, `very_late`, `max_late_ms` | pictures over 120 ms and 250 ms behind before any wait, and the worst |
| `audio_underruns` | output blocks audiod couldn't fill, polled every 200 ms |

`ui_fps` is the rate of distinct pictures. See also [hardware-profiling.md](hardware-profiling.md).

### Benchmark set

`python3 test/emu/video_bench.py --board el71` plays ten-second clips made with the host's FFmpeg
from synthetic sources (cached in `build/video-bench/clips`) on the image, with memory timing,
headset and radio on. It prints the summary, the ARM's busy time and the `gfx-stats` averages.

- `--list` prints the recipes, `--clips A,B` picks clips, `--full` plays in full screen, `--json`
  keeps the results. `--smooth`, `--compact`, `--direct` and `--yuv on|off` set the player's
  options.
- `--speed-set` is the matched set of the table above. `--phone-set`, `--el71-set`, `--el71-fast`,
  `--el71-hq`, `--el71-h264` and `--el71-sustain` play the converter's presets.
- `--h263-set` plays H.263 for under a minute: 240 × 320, 320 × 240 with 4:3 pixels and 132 × 176 at
  25 fps, 180 × 320 at 15 fps, with AAC and IMA sound. `--files A,B` plays your own files. For H.263
  it adds a `stage:` line with the milliseconds of each stage per decoded picture, to compare with a
  phone's log.
- `--profile` samples the PC by stopping the VM every 3 ms. The PC of a running VM is stale: a leaf
  function is charged to its caller.
- Build the image with the board's fullflash variable set. Without the DSP stream there is no sound,
  and audiod is missing from the profile.
- **Judge a change by the ARM's busy time** (`fw89 cpu-info`), not by the emulator's frame rate.

## Sizes

In the EL71 image: `ffmpeg` 1.4 MB of flash and 740 KB of static RAM (its VLC tables), held while
a video is open; `ffmpeg-extra` 0.4 MB and 22 KB more, held only while a video needs it;
libopus 106 KB, `services/video` 31 KB, the app and SDK part 7 KB. The larger parts of
FFmpeg:

| Part | Flash |
|---|---:|
| HEVC (8-bit, `-O2`) | 212 KB |
| Transforms for AC-3 (int32, up to 8192 points) | 58 KB |
| TS, MPEG-PS and Ogg demuxers and parsers | 46 KB |
| Theora | 35 KB |
| AC-3 | 25 KB |
| MPEG-1/2 | 24 KB |
| FLAC | 18 KB |

MP2 sound is left out because its tables take 230 KB. FFmpeg's AAC decoder is left out because it
would add 188 KB only for more than two channels.

## Converting files

`python3 tools/video/convert.py [--preset NAME] input output.mkv` converts with the computer's
FFmpeg. It keeps the display aspect, takes the first picture and sound track, writes 32 kHz mono
sound and never replaces a file; the output must be a new `.mkv`.

| Preset | Picture | Sound | For |
|---|---|---|---|
| `mpeg4` (default) | MPEG-4 Part 2, long side 160, 25 fps | AAC | general use |
| `h264` | H.264 Baseline, long side 160, 15 fps | AAC | |
| `mjpeg` | MJPEG, long side 160, 25 fps | AAC | |
| `msvideo1` | Microsoft Video 1, long side 320, 25 fps | AAC | little decoding, large files |
| `phone` | Microsoft Video 1, long side 128, 10 fps | AAC | a slow phone, with Compact view |
| `lite` | Microsoft Video 1, long side 96, 8 fps | IMA | the least work |
| `el71` | Microsoft Video 1, 320 × 240, 8 fps | IMA | full size on the EL71 |
| `el71-fast` | Microsoft Video 1, 240 × 320 turned, 25 fps | IMA | the highest rate at full size |
| `el71-hq` | H.263+, 240 × 320 turned, 25 fps, quantiser 4 | AAC | detail |
| `el71-h264` | H.264 Baseline, 240 × 320 turned, 12 fps, one reference, no deblocking | AAC | |

- **Turned files** are stored counter-clockwise for the EL71's panel, so the phone reads whole rows
  and neither scales nor turns. They look sideways on a computer; `--no-rotate` (`el71-hq`,
  `el71-h264` and `el71-fast`) keeps them landscape.
- `--fps N` (1 to 30) and `--audio aac|ima` override the preset. IMA ADPCM takes about 16 KB/s
  against AAC's 6 but costs the phone less.
- For `el71-hq`: `--no-pad` leaves the black bars out of a wide picture, `--h263-q 2..31` trades
  detail for work, and `--scale-filter bicubic` makes files about 5 % smaller.
- Key frames come every second; above 12 fps `el71-hq` has one every 8 pictures and `el71-h264`
  every 5, so that a late phone can resume sooner.
- Microsoft Video 1 has at most eight colours in each 4 × 4 block: expect visible blocks and files
  of 75 to 300 KB/s.

On the EL71 in the emulator: `el71-fast` ran two minutes at 25.00 fps with the CPU 39 % busy,
`el71-hq --no-pad --audio ima --h263-q 10` ran wide 25 fps without a drop, and `el71-h264` ran at
11.7 of 12 fps, 87 % busy. On a handset start lower, and raise the rate while `ui_fps` keeps up; the
sustained rate of this command on a phone is not verified:

```sh
python3 tools/video/convert.py --preset el71-hq --fps 10 --audio ima input.mp4 el71-hq.mkv
```

For files made otherwise: MPEG-4 Part 2 without B-frames at 320 × 240 or less, or H.264 Baseline at
15 fps, a key frame every 1 to 2 s, and AAC or MP3 sound.

## Tests

- **Host:** `ctest -R 'video\.'`: `video.engine` (containers and codecs against the system's ffmpeg,
  A/V sync within 100 ms, drops, pacing, seek, damaged files; `FW89_VIDEO_FUZZ=300` for a longer
  fuzz; `test_two_packages`: FFmpeg split as on the phone, the second part there, missing or from
  another build), `video.memory`, `video.vuy`, `video.opus_silk`, and the assembly against C under qemu-arm
  (`video.arm_blocks`, `arm_simple_idct`, `arm_xvid_idct`, `arm_h264`, `arm_hpel_avg`,
  `arm_vscale`). `ctest ui.video.<board>` checks the screens.
- **Emulator:** `test/emu/video_test.py --board el71|s75`; `--only` takes `codecs`, `large`,
  `modes`, `summary`, `opus`, `aac`, `fir`, `drops`, `overlay` or `cardloss`. The run without it
  also checks the turn's direction and the stacks on deeply nested files. `--yuv` runs it with the
  colour matrix on. `--files DIR [--seconds N]` plays a folder of your own files; never
  commit them.

## Not done

- VP9, AV1, WMV and 10-bit pictures; MP2, E-AC-3, DTS, TrueHD, WMA and ALAC sound.
- Videos have no icon of their own in Files.
- Handset measurements of the current H.263 and H.264 paths on the EL71, and of any playback on the
  S75.
