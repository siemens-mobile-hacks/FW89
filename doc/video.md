# Video

The video player (D77): `apps/video` on the SDK's `fw89/video.h` (0.22; 0.26 for round 2), which wraps
`services/video`'s engine on FFmpeg 9.1 (`third_party/ffmpeg`). Files opens videos in it; the
screens are in [ui/README.md](ui/README.md), "Video". The survey that chose FFmpeg is
[spikes/S-video-decoders.md](spikes/S-video-decoders.md).

## Faster playback

### Targeting 25 fps on EL71

For full-size 320 × 240 playback with less decoding work, try **el71-fast**.
With FFmpeg installed, run

```sh
python3 tools/video/convert.py --preset el71-fast input.mp4 el71-fast.mkv
```

Copy the MKV to the card. Open it in Files, press **#** for full screen
and hold the phone with the keypad on the left. Use Full detail, leave
Compact view off and hide the technical overlay with `*` if visible.
**Options → Start full screen** saves this choice for future opens.

The preset fits the source into 320 × 240 with borders as needed, then
turns it counter-clockwise into the panel's 240 × 320 layout. A desktop
player will show it sideways. Add `--no-rotate` to keep the landscape
orientation and have FW89 do the turn. Both layouts keep the full
resolution. Existing Microsoft Video 1 files benefit from the decoder
and display changes without reconversion.

Microsoft Video 1 encodes 4 × 4 blocks. Fine textures can look blocky
and detailed scenes can require much more card bandwidth. The preset
uses mono IMA ADPCM at 32 kHz when the source has sound. Use
`--audio aac` to save space at a higher playback cost. The
[two-minute test](spikes/2026-12-20-el71-25fps.md) reached 25.00
displayed fps at 39% emulator CPU. The emulator completes the display
cache copy by DMA without charging bus time. The physical EL71 may
need a lower rate, particularly on high-motion material. Try `--fps 15`,
`--fps 12` or the existing `el71` preset at 8 fps if playback falls behind.

### Detailed H.263+ playback on EL71

For a detailed landscape picture, use **el71-hq**. On a real EL71 start
with a reduced frame rate and IMA ADPCM audio. On a computer with FFmpeg
installed, run

```sh
python3 tools/video/convert.py --preset el71-hq --fps 10 --audio ima input.mp4 el71-hq.mkv
```

The converter fits the picture into 320 × 240 with black borders as needed,
then turns it counter-clockwise into the panel's native **240 × 320** layout.
The file looks sideways on a computer. The phone can read rows in order
and send them to the LCD without scaling or rotating. For a conventional
320 × 240 file, add `--no-rotate`. The player then does the turn itself.

For widescreen material try omitting the encoded bars. For example,

```sh
python3 tools/video/convert.py --preset el71-hq --fps 12 --audio ima --no-pad input.mp4 wide.mkv
```

A 16:9 picture keeps its 320 × 180 active area. The phone centers the
180 × 320 file, leaving 30 pixels on either side in portrait coordinates.
This saves 76,800 bytes per converted VUY picture and the corresponding
panel input. A 4:3 source already fills the panel. Use the default padding
when a fixed canvas is needed or when the player would rotate a square
or portrait source. The flag omits bars added by the converter. It cannot
remove borders already in the input.

To try 25 fps on widescreen footage, start with a higher H.263 quantizer.

```sh
python3 tools/video/convert.py --preset el71-hq --no-pad --audio ima --fps 25 --h263-q 10 input.mp4 wide25.mkv
```

`--h263-q` accepts 2 through 31 for `el71-hq`. Higher values sacrifice detail
and usually reduce the work per picture. The default stays at 4. Try 9
for more detail. The [25 fps runs](spikes/2026-12-20-h263.md#25-fps)
used a 16:9 source and the EL71 emulator. Check `ui_fps`, maximum UI gap
and audio underruns on the [handset](hardware-profiling.md) before choosing
a setting. A 4:3 picture costs more pixels per frame.

For another detail and speed tradeoff, try `--scale-filter bicubic`
with `--h263-q 8` in the command above. The default resize filter remains
Lanczos. On the 30-second sample, bicubic reduced the q8 file size by
about 5% while preserving more detail by SSIM than Lanczos q9. The
[refill measurements](spikes/2026-12-20-h263.md#high-rate-pcm-refills)
favor q10 for steady delivery.

For a 30 fps trial use a source with at least 30 distinct pictures
per second. A 25 fps source converted with the fps filter repeats frames.

```sh
python3 tools/video/convert.py --preset el71-hq --fps 30 --audio ima --no-pad --h263-q 8 input.mp4 wide30.mkv
```

Try q6 for finer detail or q10 for lighter decoding. The [30 fps
tests](spikes/2026-12-20-h263.md#30-fps) used 180 × 320 H.263+,
full screen with no overlay. The results depend on motion and detail.
Check handset timing before assuming the same performance on the EL71.

Open the MKV in Files, press **#** for full screen and hold the phone sideways
with the keypad on the left. Choose **Options → Start full screen** to do
this automatically on later opens. Use Full detail, leave Compact view off
and hide the technical overlay (`*`) for direct LCD transfers.

The preset defaults to H.263+ at 25 fps with no B-frames and 48 kbit/s
mono AAC. Above 12 fps the converter now puts a key frame at least every
eight pictures so a slow decoder can resume sooner. At 25 fps that gives
a restart point every 320 ms. Reconvert older files to get the shorter
interval. The [decoder improvements](spikes/2026-12-20-h263.md) also
apply to existing files. The command above avoids AAC synthesis and gives the phone
100 ms per picture. It still uses the phone's PCM output. The encoder
spends extra time choosing motion vectors and quantizing detail on the
computer. A source below 25 fps cannot gain new motion detail this way.
The [emulator measurements](spikes/2026-12-19-video-speed.md#higher-quality-el71-playback)
approach 25 fps but leave little spare CPU. The [EL71 handset log](spikes/2026-12-20-video-audio.md)
showed 3.33 to 9.61 displayed fps at the default settings. The 10 fps
command is a starting point for testing. Its sustained rate on the phone
remains unverified.

### Full-resolution H.264 on EL71

For H.264 output use the panel layout above with the Baseline preset.

```sh
python3 tools/video/convert.py --preset el71-h264 input.mp4 el71-avc.mkv
```

The default is 12 fps. It uses a single reference, integer-pixel motion
search, no B-frames and no in-loop deblocking. The encoder trades some
compression efficiency and smoothness at block edges for less decoding
work. Use `--no-rotate` for a landscape file shared with desktop players.
The existing `h264` preset keeps its smaller 160-pixel long side.

At 12 fps and below, keyframes are one second apart. Above 12 fps the
converter inserts a key every five frames to shorten jumps when playback
falls behind. On the EL71 emulator, `--fps 25` displayed about 13 fps,
with uneven motion. The default displayed almost all frames. Try
`--fps 10` or `--fps 8` on slower hardware. For faster full-screen playback,
try `el71-fast` or `el71-hq` above.
See the [H.264 measurements](spikes/2026-12-19-h264-arm.md).

### Lower CPU use at full resolution

For a 320 × 240 picture with a lower decoding cost, try 8 fps.

```sh
python3 tools/video/convert.py --preset el71 input.mp4 el71.mkv
```

Copy the MKV to the card, open it in Files and press **#** to turn a
landscape video onto the 240 × 320 panel. Leave Compact view off and use
Full detail. Keep the technical overlay (`*`) off for direct LCD transfers.
Choose **Options → Start full screen** once to start future files this way
from the first frame. **Start with bars** restores upright startup.
The **#** key still switches the current view independently.

The preset uses Microsoft Video 1 and 32 kHz mono IMA ADPCM. It fits the
display aspect into 320 × 240, rounds the picture to 4-pixel blocks and
adds black borders where needed. Expect large files and some block artifacts.
If frames drop, try `--fps 6`. If playback is steady, try `--fps 10` with a
new output name. Both keep 320 × 240. The preset frame rate is a starting point for
[testing on hardware](spikes/2026-12-19-video-speed.md#el71-at-320--240).

### Smaller pictures

For a slower phone, start with a **128 × 96, 10 fps** copy of a 4:3 video.
On a computer with FFmpeg installed, run

```sh
python3 tools/video/convert.py --preset phone input.mp4 phone.mkv
```

Open the result in Files. Press **0** or choose **Options → Compact view** to
center a smaller picture and save conversion and display work. Press **0** again
to fit the screen. The choice lasts until the player closes. It caps each side
at 160 pixels or the source's long side, whichever is smaller. It works with
rotation and leaves the decoder, sound and playback position alone.

The phone preset uses Microsoft Video 1 with a 128-pixel long side and mono AAC.
Expect visible 4 × 4 blocks and less fine detail. It targets the phone's slower ARM.
For a lower CPU budget, try **lite** with Compact view. It uses a 96-pixel long
side, 8 fps and 32 kHz mono IMA ADPCM. For 4:3 video this gives 96 × 72.

```sh
python3 tools/video/convert.py --preset lite input.mp4 lite.mkv
```

To keep the 128-pixel picture and try just the audio change, add `--audio ima`
to the phone command. IMA ADPCM costs about 16 KiB/s for sound compared with
about 6 KiB/s for AAC. The [CPU measurements](spikes/2026-12-19-video-speed.md#fourth-round)
show the tradeoff on each board.

Choose **Options → Smoother video** to trade picture detail for fewer missed frames.
The player remembers this choice. **Full detail** restores the normal screen-based policy.
For MPEG-2, MPEG-4 Part 2, H.263+ and MJPEG at 320 × 240 the decoder can produce
160 × 120 directly. At 640 × 480 it can use a quarter size when supported. The player
scales that picture to the same view. Info shows when reduction is active. Changing the
decode size keeps the view and play or pause state and can jump back to the previous
keyframe. Changing the preference on a clip that cannot benefit leaves playback alone.

On S75, Compact view can send an unobscured RGB565 picture in one transfer using
the panel's normal colour format. The player draws through the UI when a control
or overlay covers the picture. **Direct LCD (test)** separately allows the display
to convert YUV until the player closes. Choose **Normal display** to turn that
experiment off. It leaves the global display settings alone. Physical panel checks
are still pending.

For H.264, HEVC and VP8 the decoder lacks this size control. To prepare a smaller
file on a computer with FFmpeg installed, run

```sh
python3 tools/video/convert.py input.mp4 phone.mkv
```

The default is MPEG-4 Part 2 at 25 fps with a 160-pixel long side. For H.264 use
`--preset h264` (Baseline at 15 fps). Other options are `--preset mjpeg` (25 fps) or
`--preset msvideo1` (320-pixel long side at 25 fps, fast to decode but much larger).
The converter keeps the display aspect ratio within encoder alignment limits, takes
the first video and optional first audio track, and encodes mono 32 kHz audio.
The default is 48 kbit/s AAC except for lite and el71. Use `--audio aac` or `--audio ima`
to override it. Give the converter a new .mkv path. It refuses to replace existing files.

See the [EL71 and S75 measurements](spikes/2026-12-19-video-speed.md) for the source
recipes, the H.264 compiler changes, VP8 SDRAM cost and RGB555 scaling results.

On SGOLD2, the FFmpeg package maps about 60 KiB of code in SDRAM
while open. The [placement list](../third_party/ffmpeg/package/sgold2.hot)
includes selected VP8 and H.263 functions, motion compensation and the
ARMv5TE simple IDCT. See the [H.263 measurements](spikes/2026-12-20-h263.md#sgold2-code-placement)
for the CPU and memory tradeoff and the separate handset test protocol
in [hardware profiling](hardware-profiling.md).

## What plays

| | |
|---|---|
| Files | 3GP and 3G2, MP4, M4V, MOV, AVI, FLV and F4V, MKV, WebM, TS (M2TS, MTS), MPG and VOB (MPEG program streams), OGV (Ogg with Theora): by the extension or, without one, by the first bytes (an MP4 with only sound, such as M4A, and Ogg sound stay Music's) |
| Picture | H.264 (Baseline, Main and High, 8-bit), H.265/HEVC (Main, 8-bit), MPEG-4 Part 2 (Xvid, DivX 4-6, with B-frames, quarter-pel and GMC), H.263 and H.263+, Sorenson (FLV), DivX 3 and MS-MPEG-4 v1/v2, Microsoft Video 1 (16-bit), MJPEG, VP8, VP6 (FLV), MPEG-1 and MPEG-2, Theora |
| Sound | AAC (LC, HE, HE v2) in mono and stereo, MP3, AMR-NB and AMR-WB through audiod's decoders; decoded by the player and fed to audiod as PCM: Opus (libopus), Vorbis (Tremor), FLAC, AAC with more than two channels, AC-3, PCM (8 to 32-bit, float, A-law, µ-law, DVD and Blu-ray) and ADPCM (IMA, MS, QuickTime, Flash). More than two channels are mixed to stereo |

Not played: 10-bit H.264 and HEVC (refused at once: *This video's format isn't supported*), VP9,
AV1, WMV. Sound without a decoder here (MP2, E-AC-3, DTS, TrueHD, WMA, ALAC) is left out: the
picture plays alone on the system clock, a toast says *No sound: MP2* (the codec), and Info
says so. A file whose picture is too large for the memory is refused before anything is
allocated: *Video too large*.

**Tracks:** the player takes the first video stream with a decoder (not a cover picture or
another attached image; other video streams are ignored), and the sound it can play, preferring
stereo or mono to more channels, then the file's default track.

## How it works

- **One thread** (the engine, SCHED_FIFO priority 90, 64 KB stack) opens and probes the file,
  reads it through libavformat, decodes the picture with libavcodec and scales it into a view.
  `fw89_video_open` waits for the open's result on the caller's thread but runs none of it
  there: probing opens decoders, which can build tables on the stack,
  which overflowed the UI thread's 16 KB on the phone (round 3, below). The app's timer
  (normally 20 ms, 40 ms for compact or full-screen playback at up to 12 fps
  without the technical overlay)
  copies the newest picture straight into its image element (`fw89_video_frame`).
- **The sound goes through audiod as a feed** ([audiod.md](audiod.md), "Feeds"): the engine
  writes the sound packets into a ring, framed as the files audiod already plays (ADTS, MP3
  frames, AMR storage frames, native FLAC in forced mode, or WAV for the PCM the engine decodes), and audiod plays it as its
  current track. Volume, EQ, routing, the headset and calls are audiod's as for music; the file
  is read once. The engine hands ready sound packets straight to the decoder or
  feed. AAC header and payload enter the ring together. If the feed is full, the
  packet stays queued for retry. Decoded PCM goes straight to the ring when space
  permits. Once a block fails to fit, the engine stages it and any subsequent
  blocks from that packet, then writes them in order in chunks of up to 32 KiB.
  It marks the end only after both the queue and any staged PCM drain.
- **DSP audio.** The default video feed uses the [TeakLite interpolation
  filter](video-audio-dsp.md) for supported upsampling ratios. For direct
  decoder comparisons a debug build also accepts `audio.dsp_decoders = 2`
  in `/card/fw89-test.cfg` at startup. This permits DSP partial transforms
  for AAC and MP3. For a FLAC track with raw STREAMINFO and a registered
  FLAC DSP decoder, the player can also feed whole FLAC frames to audiod.
  The supported range is one or two channels, 4 to 16 bits per sample,
  a maximum block size of 4,608 samples and a maximum compressed frame
  size of 20,464 bytes. Other FLAC tracks retain FFmpeg. A seek starts a
  new native FLAC stream with unspecified duration and checksum. Three
  complete packets suffice for startup even during compressed silence.
- **The engine's own sound decoders** (`services/video/src/pcm.c`) are integer ones, as the
  ARM926 has no FPU: Opus through libopus's fixed-point decoder (`third_party/codecs/opus`),
  Vorbis through Tremor (audiod's), FLAC and AC-3 (`ac3_fixed`) through FFmpeg. AAC is always
  audiod's PacketVideo decoder, which takes mono and stereo: a track of more than two channels
  plays silent (FFmpeg's `aac_fixed` was left out, 2026-12-14, as a second AAC decoder). FFmpeg's own Opus and Vorbis decoders are floating point and
  cost 7 to 9 times more (table below). More than two channels are mixed to stereo: front at
  full level, centre and surround at -3 dB, LFE left out, scaled so nothing clips.
- **Reading:** the file is read through four 32 KB windows; libavformat's reads are served
  from them. An MP4 written without interleaving (its sound after all of its picture) is read
  in two places at once, and before each switch read a whole buffer again (11.9 MB in 5 s
  for the owner's 3GP, which sat at 0:00).
- **Opening S75 camera recordings.** FFmpeg gets the H.263 dimensions from the first picture
  in a 3GP. The camera can store 50 AMR-NB packets (one second of audio) ahead of that picture.
  When the H.263 dimensions are missing, the engine lets FFmpeg probe up to two seconds instead
  of half a second. The 512 KiB probe limit still applies.
- **The sound is the clock.** The engine asks audiod for the position every 200 ms and smooths
  it between replies. Without playable sound the system clock runs instead.
- **When decoding can't keep up**, the player drops pictures and keeps feeding sound. See
  [H.264 pacing](#h264-pacing) below. Other codecs skip non-reference pictures past 40 ms
  late, the loop filter past 150 ms, and everything but key frames past a second when keys come
  at least every 2 s. At 300 ms behind, the decoder jumps to the newest due key frame in the
  read-ahead. After 12 on-time frames it normally relaxes one step.
  Some AVI and Matroska files mark every H.263 packet as a key frame.
  The engine checks PTYPE or PLUSPTYPE before trusting that flag. Restarting
  on a predicted frame would leave the decoder without its reference and
  can turn most of the picture black until the next intra frame.
  On non-reordered MPEG-4, H.263, FLV1 and Theora streams a temporary stall can
  trigger keys-only mode without arming clock recovery. In this case the first
  timely key provides a clean reference and the player resumes decoding
  interframes immediately. The player shows pictures up to 120 ms late. After 500 ms without a picture it allows 250 ms of lag, and for sparse keys
  it still shows a picture after 100 ms at any lag.
- **The CPU:** while a video plays the engine holds `CPU_CLIENT_VIDEO` at 208 MHz (D70): the
  idle thread waits at the running clock, so a frame's decode starts without a switch up. It
  never lifts the clock above the user's cap (Settings, Processor).
- **Larger than the screen:** a picture whose long side is at least twice the screen's is
  decoded at half size (a quarter at four times) where the codec allows it (MPEG-4, H.263,
  MJPEG; not H.264 or VP8). Info says *shown at half size or less*.
- **The scaler** fits the picture into the view with its aspect (pixel aspect included),
  nearest-neighbour from the centre of each pixel, BT.601 to RGB565, two pixels a step; turned
  a quarter counter-clockwise for landscape (the picture's top at the screen's left), as the
  stock player turns it ([hw/stock-video-rotation.md](hw/stock-video-rotation.md); clockwise
  before round 3, which the owner saw as the wrong way). `#` (or Options, Rotate) toggles full screen. Portrait files stay upright. `0`, which did
  this before, no longer does (the owner's choice, 2026-12-11). In full screen the picture is
  alone: the time and progress bar appear only while scrubbing and for 2 s after a seek, a
  scrub, play or pause. The other keys are in [ui/README.md](ui/README.md), "Video".
- **The technical overlay** (`*`, on and off; off at first, it stays on for the next videos
  until the app closes): a small dark box at the picture's top left, turned with it in full
  screen, above the band. Four lines, the same strings on every phone (the S75's 132 pixels
  are the measure), refreshed once a second:
  1. the frames shown in the last second against the file's rate (whole numbers), then the
     dropped and shown frames so far: `25/30fps drop 12/340` (`-` in the first second, `0`
     while paused; counts of 10,000 and more as `12k`, of ten million as `12M`);
  2. the coded and the drawn size: `640x480=>132x99`;
  3. the picture's codec, profile, level and bit rate: `H.264 High 4.1 768k` (MPEG-4 Part 2's
     level `L5`, MPEG-2's `Main@High`); a line too wide shortens the profile to its initials
     (`H.264 CBP 3.1 384k`), then drops the level;
  4. the sound's codec, profile, rate, channels and bit rate: `AAC LC 44k st 128k`, or
     `no sound`, or `Vorbis: no play`.

  Only "drop", "no sound", "no play", "mono" and "st" are translated. It is drawn in the
  time's 5-pixel font (Latin and Russian; `apps/video/video.c`) one scale below the time's
  (1 on the S75 and S68, 2 on the EL71), and a line is at most 116 font pixels (the EL71's
  240 at scale 2 less the padding; the S75 has 128): the widest first line,
  `999/999fps drop 9999k/9999k`, takes 105. The lines and the box's mask are made once a
  second; each new picture gets the box darkened to a quarter and the mask's pixels white
  (at most 120 x 31 pixels on the S75, 240 x 62 on the EL71). `fw89 video overlay` prints
  the lines.
- **Hardware profiling.** See [EL71 profiling](hardware-profiling.md) for the release log
  report tool, debug counters and proposed on-device profiler.
- **Playback measurement.** Leave the overlay off for speed tests. Play in full
  screen with `#`. At EOF, on failure or when leaving a playing clip (including
  short Left or Right), the serial console automatically prints one summary.
  It identifies the codec, dimensions and nominal frame rate without a filename.
  The preceding `video timing` line includes `audio_underruns`. It counts
  output blocks audiod could not fill on this track during playback,
  sampled every 200 ms. A short gap after the last poll can go uncounted.
  This counter measures the audio service's ring. The separate DSP PCM
  counter covers a later stage.
  For example, an EL71 emulator run gave

  ```text
  video summary: end H.264 160x90@25.00 ms=6960 segments=1 decoded=174 shown=174 dropped=0 skipped=0 ui=174 copied=0 direct=174 vuy=174 rgb=0 shown_fps=25.00 ui_fps=25.00 direct_fps=25.00
  ```

  The preceding `video timing` line records the configured display bounds
  and the source audio format. `key_ms` gives the last observed interval
  between key packets. `decode_ms` is the player's latest smoothed decode
  estimate. Zero can mean no estimate was available. Before waiting or
  converting each picture, the player compares its timestamp with the
  playback clock. `late` counts pictures over 120 ms behind and `very_late`
  counts the subset over 250 ms behind. `max_late_ms` is the worst delay.
  A late picture can still be displayed during recovery.

  `ms` adds elapsed monotonic time across active playback segments. Pausing or
  seeking ends a segment. Opening, the initial preview, seek preroll, time paused
  and an audio-only tail are excluded. File reads and decoder stalls during play
  count. Restarting after EOF starts a fresh report. A clip that never entered
  playback has no report.

  `decoded` counts decoded pictures. `shown` counts the engine's presentation
  decisions, `dropped` counts pictures discarded after decoding and `skipped`
  counts packets bypassed before decoding. A clip change can leave a decoded
  picture waiting for presentation. The UI takes the latest picture available,
  so `ui` can be lower than `shown`. Each picture counts once on first delivery.
  `copied` records deliveries to the compositor, which can combine updates.
  `direct` counts completed synchronous transfers to the panel, split into
  `vuy` and `rgb`. All three rates use the **same active time**, including
  periods with controls visible. For a mixed path use `ui_fps` for distinct
  pictures delivered and `direct_fps` for the portion sent directly. Neither
  measures how many composite redraws reached the LCD.

  Check short Right, an in-play seek, EOF and dismissal with
  `python3 test/emu/video_test.py --board el71 --only summary --yuv` and
  repeat without `--yuv` for the RGB565 compositor.
- **Profiles and levels** come from the decoder once it has read the stream's headers
  (`services/video/src/profile.c`): FFmpeg is built with CONFIG_SMALL, which leaves out its
  profile names (`avcodec_profile_name` answers NULL), so the engine names FFmpeg's public
  `AV_PROFILE_*` ids itself. The AAC profile is the container's, or else read from the
  AudioSpecificConfig (SBR and PS as object types 5 and 29 or as the backward-compatible
  extension); an implicitly signalled HE-AAC shows as LC.
- **Memory:** before opening the decoder, the engine estimates what it will need from the
  stream (below, "Memory"), allocates what of that it doesn't hold yet, in the pieces it will
  be allocated in, checks that 1.5 MB more is still free, then frees it all; if that fails:
  *Video too large*. Pictures over 2048 x 2048 are refused outright.
- **Seeking** goes to the key frame at or before the time; the sound restarts as a new feed
  from there.

### H.264 pacing

On the RAM-booted EL71 the owner saw several seconds of slow motion followed by a jump
at about 3 displayed frames/s. With long or unknown intervals between key frames, the old
player showed a decoded picture every 100 ms even if it was seconds behind the audio.
H.264, HEVC, VP8 and MJPEG use these rules (D77). MPEG-4 Part 2,
DivX 3, MS MPEG-4 v2, H.263, Sorenson, Microsoft Video 1 and Theora switch to them when recovery
requires it. The switch needs no reordered pictures, two consecutive
pictures more than 120 ms late, and a measured average decode time longer than the
frame interval. These conditions keep a brief UI stall from changing how the
decoder handles a clip. Microsoft Video 1 must also have measured keys at
most two seconds apart. Its first timely key restores normal in-place updates
after a stall. With no frame rate, the original policy stays active.
A seek clears the measurements and restores the starting policy.

1. Past 20 ms late, ask FFmpeg to skip pictures that no later picture needs. A B-frame can
   itself be a reference, so dropping every B-frame or every nth packet is unsafe. Past 120 ms,
   skip the loop filter too. Show a picture between 120 and 250 ms late only if the last one
   was at least 100 ms ago. Discard older pictures before scaling.
2. While skipping, look for the newest key frame due within the estimated decode time.
   The engine smooths packet decode times with a quarter of each new measurement and allows
   for the decoder's reorder depth. When already skipping the loop filter, it budgets another
   decode to avoid missing a key by starting the current packet. MJPEG needs just
   one decode per picture and can switch packets without flushing the decoder. The usual
   lead cap is 500 ms. Once a chain is abandoned, H.263 and H.264 without
   reordering can start the next key up to three measured picture times
   early within that cap. The player can decode the next reference during the wait for the
   key's presentation time. While waiting for a restart, heavily overloaded
   H.264 with a reorder depth of at least two
   can start up to 850 ms early with keys at least one second apart.
   The engine waits for presentation time before displaying an early picture.
   While skipping the loop filter it tries to keep 16 video packets queued within the
   existing byte and packet caps. A silent clip would otherwise have just two packets
   queued, often hiding a key frame already due. Audio can still drive longer read-ahead.
3. If a picture more than 300 ms late is followed by an even later one, stop decoding the
   current prediction chain. Discard packets at playback speed, keep the sound fed and advance
   the playhead. A jump flushes the decoder's old reordered output and resumes reference
   decoding at the chosen key. No second jump is allowed before its first output.
4. H.264 and HEVC may hold that key in the reorder buffer. When the last key
   interval was at most two seconds and the estimated time to decode the key
   and its reorder depth reaches that interval or the 500 ms lead cap, drain
   the pending key. For H.264 with a reorder depth of at least two, include
   queued non-key packets while the estimated work fits the key's deadline.
   Discard the drained decoder's references and wait for the next key before
   retrying. Every-frame mode bypasses this policy.

**Limit.** If decoding just the references takes longer than playback, the last timely
picture can remain visible until the next key frame. For clips with keys 5–10 s apart this
can be a long hold. More frequent key frames give the player more safe restart points.

**Host measurements.** One run of `vidtool play --delay` on six-second 320 × 240 clips at
25 frames/s with AAC. The delay is an artificial cost per decoded picture. The gaps are
between successive shown frames. These runs test scheduling, not EL71 decoder throughput.

| Key interval | B-frames | Added delay | Shown before → after | Longest gap before → after |
|---|---|---|---|---|
| 400 ms | none | 280 ms | 4 → 16 | 1972 → 409 ms |
| 1 s | up to 3 | 130 ms | 1 → 28 | only the first picture → 600 ms |

## Memory

The estimate (`services/video/src/memest.c`, D77's amendment of 2026-12-11) is what FFmpeg's
decoder will hold for this stream, read from FFmpeg 9.1's code, plus the engine's buffers; the
open test-allocates it, a block per picture plane and per picture table and the rest in 64 KB
pieces, less the 232 KB it already holds (the engine's stack, file windows and queues, and
libavformat's read buffer, all counted in the rest), and with that held wants **1.5 MB more free
for the rest of the phone** (`RESERVE`), in blocks of any size, as pictures do (D76).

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
  - HEVC: the SPS's `sps_max_dec_pic_buffering` (read from the hvcC or Annex B) plus 2, as
    for the level's maxDpbSize at this size when the SPS can't be read (18 without a level).
    Round 3: the level's DPB counted 14 pictures for the owner's 320 x 240 MP4, whose SPS
    says 5; the estimate went from 3.6 MB to 1.9 MB (the real peak is 1.4 MB).
  - MPEG-4, H.263, Sorenson, DivX 3, MS-MPEG-4: 4 (the two references, the picture decoded,
    the engine's last).
  - Microsoft Video 1 uses two packed 16-bit pictures, one held for redraw and one being
    decoded, plus a 32 KiB allowance for the context. It uses RGB565 display buffers.
  - MJPEG: 2 (FFmpeg's and the engine's), and two frame-sized buffers (the packet and the
    unescaped scan); VP8: 6 (`vp8.c`'s five frames and the engine's); VP6: 6.
- **The decoder's own tables:** H.264 820 KB (the `H264Context` 284 KB, two PPSs at 174 KB
  each, whose dequantisation tables cover every QP up to 14 bits, two SPSs, the slice context)
  and 192 bytes a macroblock; MPEG-4 and H.263 the edge-emulation and scratch buffers
  (408 lines of the picture's width) and `ac_val` (32 bytes per 8 x 8 block).
- **The read-ahead** follows the stream: video packets for 3 s at its bit rate (384 KB to
  1.5 MB; 1.5 MB when the bit rate is unknown), sound for 4 s (64 KB to 256 KB); a queued
  packet counts 256 bytes more than its data (AVPacket, buffer reference, padding). audiod's
  feed (128 KB), the views (the screen's size, twice, in RGB565, or in 4-byte VUY words while
  the display-path prototype "yuv" is on) and 384 KB for the rest come on top.
  When the sound's share fills up before the first video packet (a picture that starts long
  after its sound), the sound starts alone, the position follows it, and the first picture
  waits for its time. A shorter lead-in is skipped: playback starts at the first picture.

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

**Round 3, the RAM-booted EL71** (the owner's phone: the firmware loaded over the cable, 6.0-6.1 MB
free; in the emulator, `third_party/bsp/boot.sh` into a debug RAM image, 6,262,240 bytes free
and 6,102,912 the largest block at idle). The owner's "a couple say too large" were the
HEVC MP4 and the 1080p MKV; the FLV would have been the third had its probe not crashed
first. What each needed and why:

- **FLV: 2 MB in the demuxer's context.** `FLVContext` holds a resync window twice its
  1 MiB size, for every open FLV. Patch 0007 makes it 64 KiB (resync looks for two whole
  tags in a row inside it). The probe kept up to 512 KB of packets, read to count 20 frames
  for a frame rate the engine doesn't need: it now stops at 0.5 s and counts none
  (`fps_probe_size` 0), 180 KB fewer. The FLV opens and plays, also after other videos.
- **HEVC: the level's DPB.** The estimate took Level 3's DPB at 320 x 240, 12 pictures
  and 2 more (3.6 MB); the SPS says 5. It now reads `sps_max_dec_pic_buffering`, 7
  pictures, 1.9 MB (the real peak is 1.4 MB). The MP4 opens on a fresh start. After another
  video it is still refused, 155 KB short (4.79 MB with the margin against 4.63 MB free). A
  177 s MP4's index takes about 1 MB of the heap (13,600 samples). Telephony's GPRS
  (`gprs_rlcmac_entity`, 124 KB, and an uplink TBF's block store, 115 KB, osmocom's talloc)
  is allocated while the first video plays and stays between the large free blocks after
  it; made small since (below, "GPRS in the middle of the heap").
- **The player's own copy** of the picture was allocated after the open, in the middle of
  the heap: with it the 3GP was refused after the Aloe Vera MKV. The engine now copies
  frames straight into the player's image (`fw89_video_frame` into the box at its stride).
- **The 1080p MKV** needs about 86 MB and is refused, as it should be.

A refusal prints `video: too large: <pictures>, decoder <bytes>, buffers <bytes> and 1572864
more; heap free <bytes>, largest <bytes>` on the debug console, for the owner's logs.

**GPRS in the middle of the heap** (2026-12-12, D77's owner note; `tools/emu/heapmap.py`,
doc/development.md "The heap, block by block"). On a boot with a SIM and a GPRS cell, GMM starts the
GPRS attach once the SIM is read and the cell's SI13 has reached RLC/MAC: about 30 s after the start
in the emulator, so while a video opened right after the start plays. Two blocks of libosmo-gprs's
RLC/MAC came with it and stayed:

- **the RLC/MAC entity**, 123,848 bytes, made by GMMRR-ASSIGN at the attach and kept as long as the
  stack runs; 123,700 of it was a copy of the last downlink assignment message (a whole decoded
  `RlcMacDownlink_t`) that nothing reads;
- **an uplink TBF's RLC block store**, 114,688 bytes, made for the attach's first uplink data: 1024
  blocks for EGPRS's sequence space, of which a GPRS TBF uses 128 (a downlink TBF has one too). A
  receive-only boot (a RAM boot, `doc/ramboot.md` "SIM and radio") refuses the TBF's channel
  request, and the TBF waits for an assignment for ever, so it stays; with transmitting allowed it
  ends with the transfer and the next transfer makes another.

Both are made small at the cause (`third_party/osmocom/patches/rlcmac-dl-ass-no-copy.patch`,
`rlcmac-gprs-sns.patch`, D77's note of 2026-12-12): 144 and 14,336 bytes; the build fails if they
grow back. What the attach leaves now is 24 KB in 23 blocks of 16 bytes to 14 KB (the block store,
GMM's and LLC's entities, the TBF's FSMs, the cell's system information). Not changed: in packet
transfer every control block on the PACCH is decoded into a 123.7 KB `gprs_rlcmac_dl_block_ind` that
is freed again at once (it needs that much free, it leaves nothing).

Measured on the EL71 RAM boot in the emulator (debug, `third_party/bsp/boot.sh`, a card with the
owner's files; bytes; "at the open" is the refusal line's):

| | Before | After |
|---|---:|---:|
| idle, attached (`fw89 heap`): free / largest | 5,512,296 / 5,487,208 | 5,737,256 / 5,601,952 |
| HEVC first, at the open: free / largest | 4,251,976 / 3,621,000 | 4,476,944 / 3,834,040 |
| the MVI MKV for 45 s (the attach during it), then HEVC, at the open: free / largest | 4,133,648 / 2,882,568 | 4,358,600 / 3,186,168 |
| after that: free / largest | 5,392,752 / 2,882,568 | 5,617,704 / 3,186,168 |

The HEVC MP4 needs 4,787,999 (7 pictures, decoder 1,894,435, buffers 1,320,700 and the 1,572,864
margin): **it is refused in both columns, first or after another video**. The image has grown 248 KB
since round 3 (7.53 MB against 7.28), and round 3's own image, run so, has 5,760,680 free at idle
and 4,500,344 at the HEVC open, not round 3's 6,262,240: the first open is 536 KB short before and
311 KB after. After another video it has 118 KB less than first: the player's picture (a 240 x 246
box, 118,088 bytes) is allocated after the first open, in the middle of the heap, and kept for the
next. The largest block after another video is still 0.6 MB under the first open's: the player's
picture and the attach's small blocks lie among the video's freed ones. The Osmocom stack's VTY
commands hold 702,688 bytes of the idle heap (10,279 talloc blocks, made at its start).

**Refused again in the RAM boot** (2026-12-12; the owner's EL71, FW89 225f66e4: "video: too
large" for every clip, 4 and 7 pictures, 1-2 MB decoders). Measured in the emulator's EL71 RAM
boot (debug, `boot.sh`; the same clips and order on each build; bytes):

| | 5bc523a2 | 866ad5b1 (YUV prototype) | 609ccdb4 (libarchive, SDK 0.36) |
|---|---:|---:|---:|
| image and .bss end | 0xA88760A8 | 0xA8879E98 | 0xA88BE898 |
| idle (`fw89 heap`): free | 5,738,184 | 5,722,328 | 5,441,240 |
| first open, at the check: free | 5,490,672 | 5,474,776 | 5,193,712 |
| the owner's 320 x 240 H.264 size (7 pictures, decoder 2,074,365, buffers 1,290,240) after other clips | opens | opens | refused: 5,012,280 free, 3,744,096 largest |

The heap lost exactly what the image grew, 296,944 bytes (16 KB the YUV prototype, 281 KB
libarchive, zlib, Zstandard, bzip2 and Documents); idle use, the estimate and the margin were
the same on all three, and libarchive's worker is made only when an archive is opened. Clips
that had a few hundred KB to spare no longer fit. The check counted twice what the open
already holds (the rest's 128 KB of file windows since 8d97736e, the stack, the read buffer and
the queues: 237,568 bytes), and wanted the margin in 64 KB pieces, which a heap cut by earlier
videos lacks though it has the memory. With both corrected, the same run opens every clip of
the owner's sizes (320 x 240 H.264 with 4 references, MPEG-4 at 176 x 144, 480 x 272 and
640 x 480) after the others; a 480 x 272 H.264 with 3 references (decoder 2.9 MB) is refused
as on 5bc523a2. In the owner's own lines the 320 x 240 H.264 and the 640 x 480 MPEG-4 now have
about 40 KB to spare; the HEVC MP4 (above) is still refused after another video, and the 3GP's
line had only 2.8 MB free, 2.6 MB less than idle, investigated below.

### The VTY's tables

On the EL71 RAM boot, 2026-12-13, the Osmocom port frees the VTY allocation context when
`telnet_init_default()` runs after configuration loading. FW89 has no telnet console and
edits the configuration as text. Any future live VTY, command registration or config reload
would have to keep or rebuild these tables. The video reserve stays at 1,572,864 bytes.

In the baseline idle heap snapshot (2,188,744 bytes used), VTY commands and vectors accounted
for 454,856 and 247,776 bytes. Matching the partial allocation trace against this snapshot
suggests another 428,104 bytes in sieffs setup, 420,840 in the audio player (including the
384,000-byte PCM ring) and 263,648 in its cache (32 blocks of 8,192 plus overhead). These
are estimates across two runs. The trace does not identify every allocation.

On the rebased debug build with the Java ARGB frame, the emulator reported 702,744 bytes
released in 10,280 blocks at startup. `fw89 heap` showed 6,077,648 bytes free at idle,
5,313,520 in the largest block, 6,075,992 free after playing and stopping an MP3, and
6,075,120 after running and stopping JBenchmark. In the same session, `fw89 video state`
reported playing, at least one frame shown and error 0 for each clip in sequence. The
640 × 480 MOV and 320 × 240 FLV match the phone's estimates exactly (decoder and buffers
1,217,800 + 2,414,313 and 2,074,365 + 1,290,240 respectively). The HEVC MP4, 3GP and the
Aloe Vera and Moscow MKVs followed. This checks startup only. The test used an emulated
2 GiB FAT32 card. Physical EL71 memory and playback remain to be checked.

The 1,100-second Prostokvashino 3GP uses much more memory before the admission check.
On the host, measuring allocated bytes across `avformat_open_input` in `vidtool info`
with ASan gave 2,300,140 bytes retained for this file, against 58,605 for the 640 × 480
MOV and 131,392 for the FLV. FFmpeg's video and audio indexes alone took 161,592 and
1,320,576 bytes (6,733 and 55,024 entries). This accounts for much of the low free
memory during open. Host allocator totals do not give exact ARM heap usage.

## Speed

### EL71 with memory timing, 2026-12-16

These measurements use the debug image, flash boot and an emulated EL71 at 208 MHz.
Both images use the same merged build inputs (acdc5f5), relinked with just the video
objects changed. Set `PMB887X_MEMORY_TIMING=1` before starting `tools/emu/emu.py`, which passes
`--memory-timing`, and check for `memory-timing=on` in `emu.log`. Use the headset,
a FAT32 card, the normal portrait player and default YUV output. The view is 240 × 180.
In these earlier runs, the startup overlay used the UI path before direct VUY took over.

For each of `h264` (libx264) and `mpeg4`, generate the silent clip with

```sh
ffmpeg -f lavfi -i testsrc2=size=320x240:rate=25:duration=25 \
  -an -threads 1 -g 12 -bf 0 -c:v "$codec" -b:v 380k -pix_fmt yuv420p "$codec.mp4"
```

Use `fw89 cpu-info reset`, `fw89 video open /card/Videos/<file>` and `fw89 cpu-info`
at the end. In `video summary: end`, `shown_fps` counts pictures the engine made ready.
The UI can coalesce them. Use `ui_fps` for actual presentations (copied plus direct).
Play H.264 first, then MPEG-4. Two alternating runs per build, with no profiler
attached, gave these ranges for the first three changes (look-ahead, VUY triplets
and coefficient clearing).

| Clip | Shown/s before | Shown/s after | Decoded then dropped before → after | CPU busy before → after |
|---|---:|---:|---:|---:|
| H.264 | 4.06–4.25 | 9.82–9.90 | 213–220 → 50–52 | 96% → 94% |
| MPEG-4 | 19.73–19.81 | 23.22–23.26 | 127–129 → 43–44 | 96–97% → 86–87% |

The main H.264 gain is timing. Seeing an approaching key frame avoids decoding
pictures that would already be too late to show. With the new read-ahead the player
decoded 297 pictures and displayed 245–247. Previously it decoded 320–322 and displayed
102–107. A six-second host regression with 70 ms of artificial delay per picture
checks that most decoded frames are displayed and that timestamps increase.

In separate runs, sampling the guest PC with the emulator monitor every 2 ms for 16 s
and resolving against the linked ELF gave 6,314 MPEG-4 samples before and 6,434 after.
The VUY scaler fell from 18.3% to 6.3% of samples. For an unrotated 4:3 width reduction
each four input luma samples give samples 0, 2 and 3, sharing the second chroma pair.
The host checks this against the general mapping. Block clearing fell from 7.0%
(`memset` returning to `mpeg4_decode_mb`) to 3.8% (`clear_blocks_c`). The first version of patch 0009
cleared six aligned coefficient blocks with doubleword stores on ARMv5TE. Unaligned
buffers still use the original path. The three changes together cost 320 bytes of
linked text and no static RAM.

Audio already drives read-ahead. With the same picture and a 15 s 440 Hz mono AAC
track at 44.1 kHz, 80 kbit/s, one run gave 7.26 → 7.63 shown/s. A separate encode
with `-g 25 -bf 3` gave 4.23 → 4.57. The captured sound had no missing 20 ms tone
windows within either clip, before or after. The much heavier 480 × 360 30 fps
Mandelbrot clip from `test/emu/video_test.py` still overloaded the decoder on both
builds. These emulator results do not establish physical handset frame rates.

**H.264 weighted prediction, patch 0010.** The parser enables prediction weights
per slice. Individual references can still have zero offset and a weight of
`1 << log2_denom`. In that case the multiply, rounding, shift and clipping return
the original byte for every pixel. Skip the entire operation for that block.
On the same silent sample three of four references normally use the default weight.
The 16-wide function fell from 3.3% of 6,372 samples to below the top 30 functions
(6,423 samples, 0.5% cutoff). This adds 96 bytes of linked text.

- Repeating the silent run with patch 0010 gave **10.62–10.69 shown/s** and 326–327
  decoded frames. The control rerun without it gave 9.78 shown/s and 294 decoded.
- With AAC, two runs gave **7.91–8.10 shown/s** with no B-frames and **4.59–4.79**
  with B-frames. The first capture again had continuous 440 Hz sound on both clips.
- Checked the four ARM weight functions in qemu-arm against the scalar equation on
  16 rows with stride 32, including unchanged row padding. Widths 2/4/8/16, exponents
  0–7, offsets −128/−1/0/1/127 and six weights (default, 127, −128, 0, 1, −1)
  gave 960 cases. The ARM block clear also preserved the guard bytes at all four
  halfword alignments modulo 8.

**Other experiments.** Keep the inlined CABAC helper. Forcing a shared routine
gave 8.80 shown/s, and moving its 1,343-byte probability table to SDRAM gave 9.78
before patch 0010. Compiling just the CABAC decoder at `-O2` with patch 0010 cost
3,296 extra bytes and gave 10.57 shown/s. AAC results overlapped the normal build.
The macroblock CABAC function still accounted for 17.3% of samples, with time spread
among motion vectors, neighbouring blocks and syntax decoding. These measurements
give no basis for weakening prediction or skipping reference pictures.

In full screen the 320 × 240 MPEG-4 clip rotated into 240 × 320 at 22.77 shown/s.
Increasing VUY strip width from 16 to 48 produced the same rate. Compiling the
scaler at `-O3` gave 22.02. A separate RGB565 triplet conversion reduced the
portrait result to 21.82. Retain the existing RGB565 and rotation paths.

**Audio under severe overload.** The 8 s, 1.5 Mbit/s Mandelbrot stress clip had
96 missing 20 ms windows of 440 Hz tone in one baseline run and 90 after the
first three changes. This is still audible. Lowering video priority below audio
refill reduced gaps in some runs but showed fewer pictures both here and on normal
AAC clips. A paired ARM fixed-point resampling experiment matched the original dot
product in 32,768 comparisons including halfword-aligned inputs and reduced the
resampler from 10.9% to 6.3% of PC samples. It still produced 167 missing windows
in a stress run. Neither change was adopted in that build. See the later camera trials below.

**MPEG-4 Part 2 under sustained overload.** To reproduce the large clip use the
same test source at 640 × 480, 15 s and 1,500 kbit/s with `-g 12 -bf 0`.
For the sound test add the 440 Hz AAC track described above. The ordinary player
could fall back to showing little more than key frames. After two consecutive
late pictures, if the smoothed decode cost exceeds the frame interval, the
player now uses the measured lead and discards stale output on a key-frame
restart. This policy applies to MPEG-4 without reordering. Applying it immediately
to all MPEG-4 sacrificed pictures on smaller clips.

| Clip | Engine shown/s before → after | UI presentations/s before → after |
|---|---:|---:|
| Silent | 1.88 → 5.63 | 1.88 → 5.63 |
| AAC | 1.27 → 4.43 | 1.27 → 4.43 |

The silent control used the first three changes and the AAC control also included
patch 0010. The 15 s tone was continuous in 20 ms windows both times. In the host
test, a 70 ms delay per picture on six seconds of 320 × 240 MPEG-4 changed 13
shown out of 45 decoded to 60 out of 75.

**MPEG-4 with B-frames.** Keep the original 40 ms threshold for skipping non-reference
pictures. Ease the discard level after one timely picture. With two B-frames between
references, waiting for twelve timely references could skip another 24 pictures.
For the 15 s AAC clip at 320 × 240, 380 kbit/s and `-g 12 -bf 2`, changing only the
recovery count gave the following results.

| Timely pictures needed | UI presentations | UI frames/s | Host pictures shown | Host 95th percentile late |
|---|---:|---:|---:|---:|
| 12 | 171 | 11.24 | 75 | 75.1 ms |
| 3 | 189 | 12.43 | 108 | 76.1 ms |
| 1 | 267 | 17.55 | 130 | 75.0 ms |

The host check is six seconds of the same content with an artificial 43 ms delay.
There were no host underruns or gaps in the emulated 440 Hz tone. Also tried a
120 ms skip threshold with a three-picture recovery. It delivered more pictures
in the emulator but raised the host 95th percentile to 139 ms.

**Final combined run.** Repeating the original silent sequence on the image with
all video changes through 0a94e484, again with memory timing and no sampler, gave
the following results. Both clips ran for 25 s and reached the end.

| Clip | Original UI frames/s | Final UI frames/s | Final engine shown/s | Decoded | Shown | UI presentations |
|---|---:|---:|---:|---:|---:|---:|
| H.264 | 4.06–4.25 | 11.06 | 11.06 | 331 | 276 | 276 |
| MPEG-4 | 19.73–19.77 | 22.15 | 22.79 | 588 | 570 | 554 |

Frame rates vary with build and playback order. For example, opening MPEG-4 first
gave 14.92 shown/s after patch 0010, compared with 21.26 just before it, although
the MPEG-4 decoder does not call the changed H.264 code. Use the same order, image
and clips when comparing player settings. The measurements are for these builds
and inputs, not a fixed speedup for other firmware layouts.

**Video feed refill, follow-up on 9237f312.** The overload detector included wall
time from a background decode preempted by video. In one trace, a refill that started
with 1.83 s of audio in the ring took 1.27 s. Treating the whole interval as decoder
work could leave the next urgent refill below video priority. The player now excludes
background feed chunks from overload busy time. A feed gets priority back below
600 ms of PCM, leaving more time for the video thread to finish a picture and demux
the next sound packets. File playback, startup prefill and ring size are unchanged.

On the EL71 480 × 360 Mandelbrot stress run above, the new baseline missed 74 tone
windows. Correcting just the accounting left two. With the 600 ms threshold, three
runs had all 8.02 s of the tone. A separate build combining this change with a
decoder experiment missed two windows. The test counts 20 ms windows below the
440 Hz threshold between the first and last audible windows of the recorded WAV.
It does not guarantee uninterrupted sound for every clip.

**Other codecs, EL71 debug, memory timing enabled.** Comparing 9237f312
with the feed and scheduling changes, using 12 s of FFmpeg testsrc2 at
320 × 240, 25 fps, one encoder thread, GOP 12, 380 kbit/s unless specified.
The last column includes compiling vp8.c at `-O2` and the MPEG-2 recovery
experiment. Rates count pictures presented by the engine.

| Stream | Original fps | Clock pacing | Further changes |
| --- | ---: | ---: | ---: |
| VP8 WebM, libvpx speed 3 | 0.78 | 14.55 | 17.28 |
| VP8 with Opus at 64 kbit/s | 2.72 | 6.20 | 6.45 |
| Motion JPEG AVI, yuvj420p q6 | 0.07 | 7.15 | 7.15 |
| Motion JPEG with PCM at 16 kHz | 2.01 | 5.27 | 5.26 |

With the original silent VP8 run only nine of 223 decoded pictures reached
presentation. With the changes 208 of 219 did. For Motion JPEG the counts
went from one of 153 to 86 of 86. In separate PC samples the VP8 macroblock
row decoder alone took 34% and the Motion JPEG scan decoder 28%. Compiling
both files at `-O2` yielded 16.93 and 6.57 fps, respectively. Keep the change
for VP8 alone. The last build above added 1,296 bytes of text vs clock pacing
alone. Moving both files into SDRAM required 74,208 resident bytes, with no
clear advantage over compiling VP8 for speed.

For silent MPEG-2 in an MPEG program stream with two B-frames per reference,
easing discard after one timely reference as for MPEG-4 took playback from
9.33 to 17.50 fps (17.08 at the UI). Clock-based jumps instead gave 8.83 fps.
A host test with a 43 ms delay per picture and AAC in MP4 checks both MPEG
codecs for timely recovery, synchronization and complete sound.

In HEVC the first output after a jump can take several packets even for
a short GOP. Clock-based jumps alone made the silent QVGA clip worse at
0.10 fps. Draining a pending key under sustained overload let all 26 decoded
pictures reach the UI. Same timing and generator as above with libx265
veryfast. Reordered clips used three B-frames, others a closed GOP.

| HEVC clip | Original fps | With recovery |
| --- | ---: | ---: |
| 320 × 240 reordered | 0.50 | 2.10 |
| 320 × 240 reordered with AAC 80 kbit/s | 0.23 | 1.60 |
| 320 × 240 with AAC 64 kbit/s | 0.00 | 1.90 |
| 176 × 144 at 160 kbit/s with AAC 64 kbit/s | 1.25 | 4.13 |

Reusing the H.264 ARM CABAC optimization gave 1.60, 1.98 and 4.17 fps
on the three clips with sound, too small a difference to justify a change.
H.264 with two B-frames gave 6.17 fps vs 6.09. The 480 × 360 H.264 stress
clip showed seven pictures vs four with just the audio correction and had
no missing 20 ms tone windows across 8.02 s. These clips remain far below
their source frame rates.

**VP8 integer-pixel copies, patch 0011.** The ARM build calls libc for tiny
row copies. Testing alignment once per block lets GCC inline word copies for
the common case (LDM and STM for 16 bytes). With the VP8 speed setting and
the same generator, two silent runs rose from 17.28–17.36 to 19.97–21.12
shown/s. With Opus the repeat went from 7.20 to 10.74. CPU samples in
memcpy with an unrecognizable return address fell from 17.4% to 3.2%.
On qemu-arm with `-cpu arm926`, a standalone comparison against byte copies
checked all three widths and heights (4, 8 and 16), source and destination
offsets 4–7 and strides 24–27, including untouched padding.

**Uniform blocks, patch 0012.** The Motion JPEG profile after clock recovery
still spent 13.2% of sampled PCs in `ff_simple_idct_put_armv5te`, plus 2.6%
and 2.0% in its row and column helpers. Check a few low frequencies first,
then verify all 63 AC coefficients before filling an aligned 8 × 8 block.
The first trial wrapped the ARMv5TE simple IDCT put operation.
Reduced-resolution decoding is unchanged. With the same QVGA generator and
timing, the first trial rose from 7.27 to 13.88 fps silent and from 5.26 to
10.45 with PCM. The benefit depends on how many blocks are uniform. MPEG-2,
MPEG-4 and H.263 stayed within 0.5 fps of a JPEG-only trial.

For a standalone comparison, expose `put_block` in the firmware object with
`arm-none-eabi-objcopy --globalize-symbol=put_block` and link the original
`simple_idct_armv5te.S` object. On qemu-arm, CPU arm926, compare the entire
destination, padding included, with `ff_simple_idct_put_armv5te` using fresh
input blocks for both calls. All 65,536 possible signed DC values matched.
Another 65,536 cases each populated one AC location in turn, varying the
destination offset and stride. These matched too.

Tracking DC-only blocks in the JPEG bit reader yielded 11.06 fps silent and
8.45 with PCM. Deferring coefficient clearing to the first AC coefficient
gave 10.93 and 8.23. A direct full-range RGB565 scaler for the 4:3 reduction
gave 11.26 and 8.40. Neither variation gave a consistent improvement. Also
rejected a CLZ replacement for the VP8 range normalization table (21.24
silent, 9.91 with Opus) and removing patch 0009 after the SGOLD2 memset
change (20.75 fps MPEG-4 with PC sampling vs 21.77 retaining it).

**Other formats under sustained overload.** Same 12 s 25 fps source, EL71
debug flash with memory timing. For the larger clips use 850 kbit/s and
480 × 360. Theora uses `-q:v 6` instead of a bitrate target. No audio.
The QVGA controls use 380 kbit/s. Small differences can reflect the build
layout or opening order.

| Encoder | 480 × 360 before → after | QVGA before → after |
| --- | ---: | ---: |
| msmpeg4 (DivX 3) | 1.75 → 8.85 | 21.32 → 22.16 |
| msmpeg4v2 | 1.72 → 15.47 | 22.07 → 22.49 |
| h263p (decoded as H.263) | 4.30 → 14.95 | 22.07 → 22.24 |
| flv (Sorenson) | 4.80 → 17.41 | 22.32 → 22.32 |
| libtheora | 3.72 → 15.92 | 22.24 → 22.49 |

For MPEG-1 with two B-frames, the MPEG-2 recovery rule improved QVGA
from 8.69 to 16.20 fps at 380 kbit/s, 13.51 to 21.52 at 850 kbit/s.
The host checks MPEG-1 with AAC and the other formats under silent
overload, including strictly increasing presentation timestamps.

**Camera audio and fixed-point resampling.** With the feed refill fix in
place, retested the paired ARM dot product using the first 15 s of the
owner’s `100_4964.MOV` (640 × 480 MPEG-4 Simple Profile at 29.99 fps,
4.05 Mbit/s, 16 kHz µ-law). This stream spends 25.2% of PC samples in
`resampler_basic_direct_single` on the EL71 with memory timing on. Its
ordinary playback went from 24 shown of 28 decoded (1.68 fps) to 30 of
39 (2.02). The extra decode budget can also go to pictures which end up
late. Rates vary with image layout. The stress test now played all 8 s
with no missing 20 ms tone windows in the paired build.

The direct SpeexDSP filter on little-endian ARM with DSP instructions
now loads pairs of 16-bit filter taps. Filter lengths are multiples of
eight. Each input can start at either half of a word. The multiplication
order, clipping and rounding are unchanged. The interpolated filter and
other targets keep the original code. A standalone qemu-arm test with
`-mcpu=arm926ej-s -marm -O2 -fwrapv` compared 128 pseudorandom vectors
at both input alignments and lengths 8 to 1024 in steps of eight. All
32,768 matched the scalar output. Three one-second samples of the camera
audio matched after aligning captures. For AAC the capture start phase
varied even between controls. With the same phase the first 700,000
samples of the tone matched exactly.

**Constant residual addition, follow-up to patch 0012.** In a motion-heavy
QVGA MPEG-4 re-encode of MVI (below), the simple IDCT add operation and its
column helper accounted for 4.5% and 3.6% of PC samples. The same DC check
as for a constant fill works for these inter-frame residuals. Add the signed
constant to each predicted pixel and clip to 0–255. A zero residual leaves
the prediction untouched. Repeated the standalone ARM comparison above
for both operations, initializing the destination to a varying byte pattern
for addition. All 131,072 cases per operation matched the original assembly,
including row padding. This optimization preserves the decoded pixels.

On the 600 kbit/s camera re-encode with AAC, adding only the residual shortcut
gave 8.68 vs 7.44 shown/s. A second pair playing MPEG-4 first gave 8.01 vs
7.05. In contrast, adding an early return just for zero rows in the assembly
gave 7.49. Kept only the block shortcut. The original 640 × 480 MOV uses a
reduced-size IDCT and therefore benefits from the resampler change instead.

**MPEG-4 Part 2 empty inter blocks (patch 0014).** The inter decoder
used to call the coefficient decoder for all six blocks even if the coded
block pattern was zero. Mark absent blocks directly with last index −1.
When all six are absent, motion compensation supplies the entire prediction
and there is no need to clear 768 bytes of coefficients. Intra blocks and
data partitioning retain their own decoding paths.

On EL71 debug firmware based on `af06b1a9`, memory timing enabled,
the 15 s MPEG-4 camera re-encode described below presented 255, 282 and
291 frames on the UI before the change and 306, 335 and 332 afterwards.
The first two runs were consecutive plays from a fresh boot. The third
followed the two silent tests below. The captured 440 Hz AAC tone had
no gaps in any of the six plays. The phone was near saturation in both
cases. These are emulator results and frame counts vary with scheduling.

For a lighter load, encode 12 s of FFmpeg `testsrc2` at 320 × 240,
25 fps, MPEG-4 Part 2, 380 kbit/s, GOP 12, first with two B-frames and
then without. ARM busy time over each play fell from 10,893 to 10,439 ms
and from 10,314 to 10,056 ms respectively. Neither run reported dropped
or skipped frames. Host `vidtool frames` RGB565 output matched byte for
byte on the three clips (975 frames) and on five damaged copies of each.
For copy i = 1…5 overwrite 18 bytes starting at floor(i × file size / 7)
with byte value 43 × i.

**Detailed camera motion.** EL71 debug flash, QEMU memory timing verified in
the running process. Compare cba2a006 with the paired resampler, residual
shortcut and 500 ms reorder budget. Use the first 15 s of the 1080p
`MVI_1586.MOV.mkv`, scale to 320 × 240 with Lanczos, square pixels and
YUV420P, one encoder thread, 25 fps, 600 kbit/s, GOP 25. H.264 uses
libx264 medium, two B-frames and scene cuts disabled. MPEG-4 Part 2 uses
FFmpeg mpeg4 with no B-frames. Both have 44.1 kHz 440 Hz mono AAC at
80 kbit/s. Also trim the first 15 s of the existing QVGA MVI and camera
MOV with stream copy. Play in table order. Separate ten-second PC samples
used the emulator monitor. The table uses runs without sampling.

| Stream | Packets | Shown/s before → after | Shown / decoded before → after | Late drops before → after | Packets skipped before → after |
| --- | ---: | ---: | ---: | ---: | ---: |
| H.264 and AAC | 375 | 0.40 → 1.00 | 6/31 → 15/15 | 25 → 0 | 301 → 358 |
| MPEG-4 and AAC | 375 | 7.44 → 9.28 | 112/214 → 140/242 | 102 → 102 | 160 → 132 |
| Original QVGA H.264 High and 48 kHz FLAC | 377 | 0.20 → 0.20 | 3/6 → 3/6 | 3 → 3 | 361 → 361 |
| 640 × 480 MPEG-4 camera MOV and µ-law | 450 | 1.68 → 2.09 | 24/28 → 31/40 | 4 → 9 | 421 → 409 |

These are engine summaries taken as the last video segment ends. A final
picture can still reach the UI after the summary. FFmpeg can also discard
non-reference pictures internally, so decoded plus skipped need not equal
input packets. The player kept both 15 s tones continuous in 20 ms windows.
The 480 × 360 stress run showed eight pictures of ten decoded, with all
8.00 s of tone. The camera clips still lose much of the motion. In the
H.264 re-encode just the 15 keys are shown. A trace showed the first key
held behind two more packets, already 722 ms late on output. After a jump,
draining the pending key when the reorder cost consumes the allowed lead
can trade intervening predictions for a timely key. The existing overload
rules can skip deblocking, which can leave visible block edges. No new
scaling or colour approximation is involved. Every-frame mode bypasses
clock recovery.

The 10 s key interval in the original MVI leaves long holds. Its 40.2%
of CPU samples in clock wait includes the time waiting for the next safe
restart. Delaying audio until the first picture left it at three pictures.
Allowing up to 850 ms of lead still gave three, and the AAC re-encode
still showed 15. Keeping FFmpeg's extra simple macroblock paths cost
41,728 bytes of text with 0.40 fps on the re-encode and 4.93 on the
QVGA test pattern vs 6.09 before. These trials were discarded.

On the same final image, the 12 s silent QVGA controls played at 21.04 fps
for VP8, 14.62 for MJPEG, 6.17 for H.264 with B-frames, 22.44 for MPEG-4
and 2.09 for HEVC. The earlier 15 s H.264 controls with AAC played at
5.66 fps with three B-frames and 8.33 with none. The wider lead trial
gave 5.87 and 8.52 on these less demanding inputs, too little to justify
changing the lead cap given the camera results.

**Use the remaining time before releasing a delayed H.264 key.** On the
integrated 96f74527 image, 33% of PC samples on the AAC camera re-encode
were in clock wait. A key could finish well ahead of its presentation time.
If the key and one further packet fit, submit both in decoding order and
let FFmpeg emit them in presentation order before discarding the prediction
chain. Recheck after the key to account for a slower than expected decode.
Use half the normal 120 ms late allowance in the estimate. Actual presentation
still uses the usual deadlines. A seek clears the pending drain.

EL71 debug, memory timing on, 15 s per clip, same source and AAC tone as
above, libx264 medium, two B-frames unless specified. The entries are engine
counts before and after. Each clip has 375 input frames.

| Camera clip | Shown / decoded | Late drops | Skipped packets | Shown/s |
| --- | ---: | ---: | ---: | ---: |
| 600 kbit/s, GOP 12 | 31/31 → 53/53 | 0 → 0 | 342 → 320 | 2.08 → 3.55 |
| 600 kbit/s, GOP 25 | 15/15 → 28/28 | 0 → 0 | 358 → 345 | 1.00 → 1.88 |
| 600 kbit/s, GOP 50 | 8/9 → 15/16 | 1 → 1 | 363 → 356 | 0.54 → 1.00 |
| 220 kbit/s, GOP 25 | 27/42 → 32/44 | 15 → 12 | 295 → 300 | 1.81 → 2.14 |
| Baseline, 380 kbit/s, GOP 25, no B-frames | 40/71 → 41/71 | 31 → 30 | 303 → 303 | 2.68 → 2.76 |
| 600 kbit/s, GOP 25, three B-frames, start at 45 s | 14/16 → 27/29 | 2 → 2 | 353 → 340 | 0.94 → 1.81 |

The picture can still hold for most of a GOP. The extra pictures cluster
near keys. All six tones were continuous in 20 ms windows, as was the 8 s
stress tone. The stress run showed eight of ten decoded pictures. The host
test adds 210 ms per picture and checks for useful intermediate pictures,
increasing timestamps, bounded lateness against played sound and no audio
underruns. Allowing another packet in HEVC slowed the QVGA AAC example
to 1.01 fps, so the new behavior applies only to H.264.

**Longer lead while waiting for a restart.** In keys-only mode the previous
prediction chain is already abandoned. For H.264 with at least two reordered
pictures and an estimated reorder cost of 500 ms or more, look ahead up to
28 packets within the existing byte and packet limits. When the last key
interval was at least one second, start up to 850 ms early. Keep the
two-second limit for intentionally draining a short sequence. The decoder
may now have time for a third picture. Recheck the deadline after each
packet and stop extending the sequence when a submission takes more than
120 ms less than the estimated picture cost. This allows for deferred work
at output. Without that check the host's 210 ms test decoded 18 pictures
while showing only 11. The guarded version passes the original upper bound
of 14 decodes. A seek clears the deadline and previous key interval.

Same clips, order and EL71 timing as the preceding table. Counts on the
build with the longer lead follow. The 220 kbit/s clip showed one fewer
picture in this run, and its late drops increased from 12 to 18. A separate
trial of the guard gave 34 shown pictures on that clip.

| Camera clip | Shown / decoded | Late drops | Skipped packets | Shown/s |
| --- | ---: | ---: | ---: | ---: |
| GOP 12 | 53/53 | 0 | 320 | 3.55 |
| GOP 25 | 36/41 | 5 | 324 | 2.41 |
| GOP 50 | 22/23 | 1 | 349 | 1.47 |
| 220 kbit/s | 31/49 | 18 | 282 | 2.07 |
| Baseline | 41/72 | 31 | 302 | 2.76 |
| Start at 45 s | 36/40 | 4 | 325 | 2.41 |

All six 15 s tones were continuous in 20 ms windows. In separate runs logging
the player's presentation clock after each picture, the GOP 25 and 45 s
offset clips showed strictly increasing timestamps. The first pictures
arrived 702 and 642 ms late. Subsequent median lateness was 15 and 16 ms,
with maxima of 245 and 208 ms. The longest gaps between presentations were
0.99 and 1.47 s. Logging changes the timing. A 1,000 ms lead gave similar
results to 850 ms and would start work earlier still. On the original
10 s key-interval MVI, the longer lookahead gave four pictures instead
of three. The stress run showed 14 of 16 with the whole 8 s tone.

**H.264 decoder experiments on 96f74527.** In the 380 kbit/s Baseline
camera run, PC samples included 9.0% in the CAVLC macroblock decoder,
5.5% in motion compensation, 4.2% in macroblock reconstruction and
3.1% in neighbor-cache setup. In the 220 kbit/s CABAC example the
quarter-pixel vertical filter and 16-wide prediction copy each accounted
for 1.9%. An independent ARM harness compared all 96 put/average
quarter-pixel routines with the firmware versions on qemu-arm, CPU arm926.
Four source alignments, four strides and four input patterns gave 6,144
matching blocks per variant, padding included. The changes below were
discarded.

- Direct source-stride vertical filtering eliminated temporary copies and
  saved 336 stack bytes in a 16-wide diagonal path and 1,632 linked bytes.
  Summing 32-bit instruction words in QEMU's executed translation blocks
  for all 96 routines at four source alignments and stride 48 gave
  1,523,260 vs 1,655,040 instructions, including the harness. However,
  the 15 s AAC controls slowed from 5.05 and 8.23 fps to 4.50 and 7.04.
- Word-aligning the scratch stores gave 4.70 and 7.58. Specializing aligned
  source and destination pairs produced 2.49 fps on the camera Baseline
  control vs 2.50. Packing two vertical filter lanes raised the harness
  count to 1,685,616 instructions.
- Paired chroma interpolation matched all 16,384 cases (put and average,
  64 offsets, four heights, eight strides, four source alignments). The
  8 × 8 harness rose from 103,447 to 121,027 instructions. A camera run
  at 2.49 fps tied its control.
- Compiling just CAVLC at `-O2` added 4,608 linked bytes. Baseline
  improved 2.50 to 2.63 fps, but the AAC controls fell to 4.92 and 7.08.
  Compiling the quarter-pixel and chroma routines at `-O2` added 12,736
  bytes, moving the Baseline and low-bitrate controls from 2.49 and 1.67
  to 2.56 and 1.61. Small differences depend on code placement and clip order.
- Submitting one more non-reordered packet before presentation, with two
  or three decodes of lead, produced 42 and 41 Baseline pictures vs 40–41
  and 131 and 124 MPEG-4 pictures vs 133. This would also complicate
  error recovery and overlap the lifetimes of more frame buffers.

**First H.264 picture, patch 0013.** The engine can start audio after
sending the first packet. With reordering, it could then spend most of a
second decoding more packets before showing the opening picture. In FW89
fast mode, release the first IDR immediately if the stream is progressive,
the queue contains just that picture, PTS is zero and type-0 picture order
starts at zero. FFmpeg initially biases the picture order count by 65,536,
so compare it to the decoder's current high bits and require zero low bits.
This leaves the picture in the reference buffer with the normal reorder
depth. Missing timestamps, field-capable streams and later keys keep the
original output rules.

EL71 debug, memory timing on, logging from submission of the first video
packet to completion of the audio feed request and to first engine
presentation. Compare 053488da with the decoder patch and startup recovery.

| First 15 s | Audio feed before → after | First picture before → after |
| --- | ---: | ---: |
| QVGA MVI re-encode, H.264 and AAC, GOP 25 | 270 → 270 ms | 980 → 290 ms |
| Original QVGA MVI, H.264 and FLAC | 200 → 200 ms | 1,340 → 210 ms |

The first picture may now appear during preroll, before the measurement
segment begins. Use timestamps to measure startup separately. These numbers
exclude file opening, panel scanout and analog audio latency. They say
nothing about closing a later gap between widely spaced keys.

An on-time opening picture can hide a stall while the reorder buffer
fills. Start the existing recovery (skip non-reference pictures and
deblocking) if the playback clock passes 300 ms with only the picture
at zero decoded, the decode exceeded the frame budget and filling the
reorder buffer would cost at least 500 ms at this rate. This applies to
H.264 with a reorder depth of at least two in real-time mode.

In uninstrumented runs the AAC clip showed 39 pictures before, 33 with
just the decoder patch and 38–39 with startup recovery. Its 440 Hz tone
spanned 15 seconds without a gap. The original FLAC clip with 10 seconds
between keys showed 4, 3 and 3 pictures respectively. Both timestamped
runs showed three pictures on that clip. This is still too slow for
smooth playback, even with the faster first picture. The eight-second
heavy clip showed 12–13 pictures with startup recovery versus 14 before,
with all eight seconds of tone in each run. Treat this as a startup
latency improvement with a possible small cost in visible pictures.

For a host pixel comparison, SHA-256 of each complete unscaled RGB565
`vidtool frames` dump matched before and after. Inputs were the two clips
above, the 220 kbit/s, Baseline and 45 s offset camera encodes, and the
12 s H.264 test pattern with two B-frames. This verifies the full sequences
in every-frame mode. Real-time playback can still discard late pictures.

**Decoder trials after 4082008c.** Repeated EL71 sampling on the camera
pair with QEMU memory timing enabled. Across 25,451 samples on the AAC
re-encode, 38.0% landed in the low clock wait and 7.8% in the usual
clock wait. CABAC macroblock decoding, non-DC residuals and the shared
CABAC helper accounted for 5.1%, 1.8% and 1.7%. The original FLAC file
had 39.0% and 26.5% in the two waits across 26,274 samples. This sampling
window includes idle periods. Separate playback runs measured the following
trials by pictures shown at end of playback, including the opening picture.
Neither change was retained.

- An ARM conditional subtract and a flag-setting shift for refill shortened
  the shared CABAC helper by five instructions and the linked text by 32
  bytes. The 15 s AAC controls showed 78 → 74 pictures with B-frames and
  119 → 119 without.
- During non-reference discard, release the lowest queued picture if the
  current packet's DTS has reached its PTS. Three host pacing and seek
  tests passed. The 15 s camera runs showed 39 → 42 (GOP 25), 42 → 41
  (45 s offset), 22 → 22 (GOP 50), 31 → 30 (220 kbit/s) and 55 → 50
  (GOP 12). The original ten-second interval remained at three pictures.
  The synthetic B-frame control showed 69. Those results do not justify
  depending on container timestamps for a change in decoder output order.

**Decode while waiting to present a restarted H.264 key.** In the original
FLAC camera clip the second key arrived in the decoder at 9,163 ms. Its
reordered output was ready at 9,723 ms, but decoding the next reference
started after the 10,000 ms deadline and took 210 ms. Use this wait if the
estimated cost fits and the decoder is already skipping non-references and
deblocking. The next output stays in FFmpeg until the ordinary receive loop
resumes. Release the old display picture first so the held key takes its
place in the memory estimate. Retry only after a cheap submission, for
example a discarded B-picture. Leave other keys, missing PTS and unaccepted
packets for the usual path.

EL71 debug, QEMU memory timing on, 15 s per clip, same QVGA MVI encodes
and 440 Hz AAC tone as above. For the new long intervals set GOP 75, 125
or 250, retaining two B-frames, or GOP 75 with three B-frames at the 45 s
offset. Counts below use the engine's measured segment, which excludes
the opening presentation. UI counts are the pictures actually copied by
the UI. Long and short intervals were tested separately in the order below.

| Camera clip | Shown / decoded before → after | UI before → after |
| --- | ---: | ---: |
| GOP 75 | 7/19 → 9/21 | 7 → 9 |
| GOP 125 | 4/10 → 5/11 | 4 → 5 |
| GOP 250 | 2/7 → 3/8 | 2 → 3 |
| GOP 75, 45 s offset | 8/19 → 9/21 | 8 → 9 |
| GOP 25 | 38/40 → 43/45 | 34 → 43 |
| GOP 25, 45 s offset | 41/41 → 40/41 | 40 → 40 |
| GOP 50 | 21/23 → 23/27 | 20 → 22 |
| GOP 25, 220 kbit/s | 30/47 → 30/48 | 29 → 30 |
| GOP 12 | 54/54 → 55/55 | 52 → 53 |

All nine 15 s tones were continuous in 20 ms windows. This spends some
previously idle time on decoding. On GOP 50 the extra four decodes gave
two more presentations and two more late drops. The longer intervals
still leave stretches of several seconds with a stationary picture.

**Show delayed pictures before abandoning an overloaded long GOP.** On the
three-second camera sequence, continuing to decode as the delay grew left
two more pictures in the reorder buffer. By the time the player gave up,
these were too late. Use the existing ordered drain when all of the following
hold.

- H.264 was already discarding non-reference pictures and skipping the
  loop filter, and is still doing so after this packet.
- The last measured key interval exceeds two seconds and the restart
  picture has already emerged.
- The reorder depth is at least two, the predicted cost is at least
  500 ms and decoding a reference averages at least four frame periods.
- Lateness has reached 120 ms and increased since the previous output.

The same presentation deadlines apply. Flushing releases the prediction
chain, so subsequent packets are skipped until the next key. This can lose
motion if the rate suddenly improves. Unknown key intervals and every-frame
decoding keep their old behavior. The host pacing test now also simulates
210 ms per picture at a three-second key interval, checking audio underruns,
sound duration, picture order and deadlines against played sound.

EL71 debug with QEMU memory timing on. Same long-interval camera runs and
counts as above. Compare predecode alone with predecode and the guarded
drain. The last three controls use 220 kbit/s at two B-frames or 380 kbit/s
with up to seven B-frames. All clips are 15 seconds.

| Camera clip | Shown / decoded | Late drops | Skipped packets | UI |
| --- | ---: | ---: | ---: | ---: |
| GOP 75 | 9/21 → 15/22 | 12 → 7 | 333 → 346 | 9 → 14 |
| GOP 125 | 5/11 → 8/11 | 6 → 3 | 352 → 358 | 5 → 7 |
| GOP 250 | 3/8 → 4/8 | 5 → 4 | 358 → 361 | 3 → 4 |
| GOP 75, 45 s offset | 9/21 → 16/20 | 12 → 4 | 327 → 345 | 9 → 15 |
| GOP 75, 220 kbit/s | 9/20 → 14/20 | 11 → 6 | 337 → 345 | 9 → 12 |
| GOP 250, 220 kbit/s | 3/7 → 2/7 | 4 → 5 | 361 → 361 | 3 → 2 |
| GOP 75, seven B-frames | 14/27 → 22/24 | 13 → 2 | 304 → 330 | 14 → 19 |

All seven 15 s AAC tones were continuous in 20 ms windows. The low-bitrate
ten-second interval lost one picture. A separate timestamped run of the
earlier candidate on that clip showed three after the opening picture
and recorded no early drain. Timing and code placement can affect these
small counts. Repeating the original AAC and FLAC pair in that order
gave 40 and 4 UI copies versus 37 and 2 before either change. Including
the opening picture, the original FLAC file showed five versus three.

Earlier trials allowed the first late picture to initiate recovery.
With timestamp logging on GOP 75 and its 45 s offset, both showed 16
pictures including the opening picture. Timestamps increased throughout.
Median lateness was 54 and 28.5 ms, with maxima of 237 and 209 ms. Waiting
up to 25 ms between closely spaced pictures to let the UI catch up gave
14, 8, 4 and 15 UI copies on the four 600 kbit/s cases, and 41 and 43 on
the two GOP 25 controls. This gave little benefit on the long intervals over the
guarded version and added presentation delay. Even after these gains most
pictures are lost on difficult footage. Useful frames still cluster close
to the keys, and overload recovery can leave visible block edges.

**Direct full-range Motion JPEG.** When the picture is unobscured and the
panel permits direct video, lend it the existing RGB565 result of the
software conversion. The same checks as Microsoft Video 1 apply, including
falling back to a UI copy for the controls. This keeps JPEG levels out of
the hardware video-range matrix. It leaves the normal S75 gate off.

EL71 debug with memory timing on. In order, play 10 s of testsrc2 at
25 fps, MJPEG quality 5, full-range 4:2:0, one thread, AVI. The first
has 44.1 kHz mono PCM with a 440 Hz tone. The others are silent.

| Source | UI fps before → after | Direct RGB / UI frames after |
| --- | ---: | ---: |
| 160 × 120 with PCM | 14.50 → 19.61 | 161 / 193 |
| 240 × 180 | 17.23 → 22.57 | 176 / 225 |
| 320 × 240 | 13.99 → 19.66 | 157 / 196 |

On a separate 160 × 120 SMPTE bars clip, the entire 240 × 320 screenshot
after hiding the controls was identical with and without direct RGB.
Pausing to restore the controls left the center of the bars unchanged.

**Direct RGB for full-range video.** The player now keeps the colour
range with each published frame. The same panel and overlay checks
can lend an already converted full-range RGB565 picture to the display
for other codecs too. It still uses CPU conversion with full-range
coefficients. The normal S75 display gate remains off.

In matched EL71 images differing only in this switch, with memory
timing on, 10 s of camera video in H.264 Baseline at 160 × 120 and
20 fps with 64 kbit/s stereo Opus went from 49 to 72 UI pictures.
Skipped packets fell from 121 to 99 and late drops from 29 to 28.
With Vorbis the display count rose from 87 to 152, skips fell from
82 to 41 and drops from 30 to 6. The full-range 320 × 240 High
profile at 25 fps remains slow. With 24 kbit/s mono Opus it gave
24 → 28 pictures, with 96 kbit/s stereo 11 → 9 (239 → 237 skips,
1 → 5 drops). The test tones lasted all ten seconds without gaps.

A separate Baseline 320 × 240 SMPTE bars clip at 10 fps went from
all UI copies to 90 of 92 presentations direct. Screenshots matched
pixel for pixel across the entire rotated screen, the 240 × 170
central picture in normal view and the 140 × 195 centre after pause
restored the controls.

**3:2 enlargement.** At 160 × 120 to 240 × 180, centered nearest-neighbor
sampling selects 0, 1, 1 then 2, 3, 3 on each axis. For unrotated 4:2:0
read one 2 × 2 square and a chroma pair, convert four pixels and write
the resulting 3 × 3 square. No extra frame or table is required. The
EL71 debug text grew by 1,216 bytes. No static RAM was added.

A standalone ARM926 run on qemu-arm traced executed instructions for
a tightly packed zero-filled frame with a simple word copy for repeated
rows. Subtract mapping alone to obtain 1,196,800 → 449,175 instructions
for RGB565 and 383,438 → 126,790 for VUY. This excludes memory wait states
and panel transfer. A sanitizer comparison of both paths against the
previous scaler matched in 240 cases including negative strides, RGB
offsets and padding. The host video.vuy test also covers the 160 × 90 and
88 × 72 inputs and an odd-width full-range result with reversed rows.

Same EL71 timing as the Motion JPEG tests. Use 10 s of testsrc2 at
160 × 120. For MPEG-4 and H.264 use 210 kbit/s, one thread, no B-frames,
GOP 12 and mono AAC at 80 kbit/s. Frame rates are the engine and UI
summaries. The comparison includes direct Motion JPEG presentation.

| Clip | Engine fps before → after | UI fps before → after |
| --- | ---: | ---: |
| MJPEG 25 fps and PCM | 16.21 → 22.10 | 14.30 → 20.18 |
| MPEG-4 30 fps and AAC | 26.90 → 28.77 | 23.05 → 25.05 |
| H.264 25 fps and AAC | 17.40 → 19.54 | 17.40 → 19.44 |

All three 10 s tones were continuous in 20 ms windows. The SMPTE bars
image matched the original at every video pixel, including when the
controls came back. Only a digit in the status bar differed across the
full screenshots. In a separate eight-clip run the two MPEG-4 controls
at 176 × 144 and 240 × 180 varied from 24.87 to 24.37 and 25.08 to 24.87
UI fps respectively. Neither uses the 3:2 conversion.

**Native 4:2:0.** At even source dimensions and without scaling or
rotation, process the same 2 × 2 source squares without duplicating the
bottom row and right column. On full-range 240 × 180 Motion JPEG the
RGB scaler accounted for 13.5% of 8,014 PC samples before this change.
The initial ARM926 trial at this size took 1,611,064 → 953,906
instructions for RGB565 and 269,521 → 250,550 for VUY. The combined
build below took 910,531 and 207,442 respectively. Both the native and
3:2 conversions matched the previous scaler in the 240 sanitizer cases.

Same EL71 timing and 10 s clips as above at 240 × 180, increasing Motion
JPEG to 30 fps. All three tones remained continuous in 20 ms windows.

| Clip | Engine fps before → after | UI fps before → after |
| --- | ---: | ---: |
| MJPEG and PCM | 18.35 → 20.89 | 16.94 → 19.37 |
| MPEG-4 and AAC | 24.92 → 26.59 | 23.60 → 24.37 |
| H.264 and AAC | 12.90 → 14.01 | 12.90 → 14.01 |

The silent 25 fps Motion JPEG control gave 22.67 → 22.49 UI fps. A
cheaper conversion does not always produce more panel updates.

**Other VUY enlargements.** At 176 × 144 to 240 × 196 with MPEG-4
and AAC, 13.1% of 7,092 PC samples were in the VUY scaler. For even
source widths with horizontally subsampled chroma and an unrotated
enlargement between 1× and 2×, walk the source in order and read each
chroma pair once. Each luma occurs once or twice. Only consult the
existing column map to decide when to repeat a pixel. A sanitizer
comparison with the original scaler matched all 14,208 cases across
4:2:0 and 4:2:2, including negative strides, padding and every intermediate
width at six input sizes. The host test includes widths 17 and 31 from 16.

Use the same EL71 runs as above, in the following order. Compare 10abae7a
with both the native and general enlargement changes. The first two have
the same AAC tone and encoding settings as their 160 × 120 counterparts.
The remaining two are silent. Both tones were continuous over 10 s.

| Clip | Engine fps before → after | UI fps before → after |
| --- | ---: | ---: |
| 176 × 144 MPEG-4 at 30 fps | 25.91 → 26.52 | 24.19 → 24.90 |
| 176 × 144 H.264 at 25 fps | 14.77 → 17.61 | 14.77 → 17.61 |
| 240 × 180 MJPEG at 25 fps | 22.77 → 23.80 | 22.67 → 22.79 |
| 240 × 180 MPEG-4 at 30 fps | 26.88 → 28.39 | 24.67 → 25.58 |

For the 176-wide input the standalone VUY instruction count went up
from 439,981 to 455,024 even though timed playback improved. This path
uses fewer source reads. The instruction trace alone does not model
memory timing. A running integer remainder took 431,193 instructions.
Precomputing repeat flags took 326,326 and required 88 additional bytes
in this map. Those two trials gave 24.39 and 24.90 UI fps for MPEG-4,
18.34 and 18.36 for H.264. Using the existing map alone before combining
with the native path gave 24.29 and 18.35. Keep one mapping calculation
and avoid extra map storage.

**Playback clock in the border.** When the time and progress bar fit entirely
outside the picture, the EL71 can send the picture straight to the display
even during the initial three seconds with the clock visible. Use the lower
margin in picture coordinates, including its extra pixel when centring leaves
an odd number of rows. In a quarter turn this is the right margin. The bar
now redraws with the clock once a second during direct playback. Scrubbing,
the technical overlay and a clock overlapping video keep the ordinary path.
The existing checks for layers, clipping and panel support still apply.

For this trial both debug images used the same 96f74527 platform archives
and 240f558d video code with only the app changed. QEMU memory timing was
on. Test patterns were ten seconds of testsrc2 with a 440 Hz 44.1 kHz mono
track at 64 kbit/s. Use MPEG-4 at 30 fps, 210 kbit/s, GOP 12 without
B-frames, or x264 Baseline at 25 fps, veryfast, GOP 25, both with AAC.
For MJPEG use 25 fps, Q8, yuvj420p and MP3. All runs had zero PCM underruns.

| Portrait view, coded size | UI frames before → after | Direct frames | Late drops | Skipped packets | CPU busy |
| --- | ---: | ---: | ---: | ---: | ---: |
| MPEG-4 160 × 90 | 260 → 284 | 217 → 283 | 6 → 1 | 0 → 0 | 86 → 84% |
| MPEG-4 160 × 120 | 253 → 274 | 212 → 273 | 6 → 0 | 0 → 0 | 84 → 82% |
| MPEG-4 120 × 160, clock overlaps | 249 → 248 | 217 → 218 | 34 → 37 | 0 → 0 | 88 → 88% |
| MJPEG 160 × 90 | 235 → 244 | 198 → 244 | 0 → 0 | 4 → 3 | 92 → 92% |
| MJPEG 160 × 120 | 232 → 246 | 197 → 246 | 0 → 0 | 9 → 1 | 92 → 92% |
| H.264 160 × 90 | 217 → 240 | 182 → 240 | 19 → 2 | 7 → 1 | 92 → 93% |

The first trials left the UI timer at 20 ms. Cutting it to 10 ms increased
UI frames for 160 × 120 MPEG-4 from 250 to 259 but late drops rose from
6 to 22. Waiting up to 10 or 20 ms to let the UI take an unclaimed frame
gave 240 and 248 UI frames. Scaling before waiting for presentation gave
242. None of these scheduling changes was retained.

**Polling during long panel transfers.** With the clock in the border,
the UI now checks for a new picture every 10 ms when all of these hold.

- The player is running above 25 fps, with the technical overlay off.
- The picture is unrotated, at least as wide as the source, and clear of
  the clock.
- The picture covers more than 16,384 pixels (64 KiB of VUY words).
  Smaller transfers on S75 showed no consistent benefit.

Other views keep the 20 ms interval. Rebuilding a screen or toggling the
overlay updates the interval. Playback timing and late-frame policy are
unchanged. An unconditional 10 ms trial reduced UI pictures on the 25 fps
QVGA camera clip from 263 to 241 and increased late drops on 120 × 160
portrait MPEG-4 from 35 to 39. Both cases retain the slower poll.

EL71 debug, memory timing on, 7954b923 firmware archive contents, 10 s of
testsrc2 at 30 fps with a 44.1 kHz mono AAC tone at 64 kbit/s. MPEG-4 used
210 kbit/s, GOP 12 without B-frames. H.264 used x264 Baseline, veryfast,
CRF 23 and GOP 30. Each row counts UI pictures after the preview, of 299.

| Clip | UI pictures, 20 ms → selective | Late drops | Skipped packets | CPU busy |
| --- | ---: | ---: | ---: | ---: |
| MPEG-4 120 × 90 | 280 → 287 | 0 → 0 | 0 → 0 | 80 → 79% |
| MPEG-4 160 × 120 | 281 → 290 | 0 → 0 | 0 → 0 | 80 → 78% |
| MPEG-4 240 × 176 | 283 → 294 | 0 → 0 | 0 → 0 | 85 → 81% |
| H.264 240 × 176 | 157 → 168 | 79 → 64 | 62 → 67 | 94 → 95% |
| H.264 120 × 90 | 271 → 291 | 2 → 2 | 0 → 0 | 94 → 91% |
| H.264 160 × 120 | 263 → 276 | 13 → 12 | 9 → 11 | 95 → 93% |

Total CPU time was 60,590 → 59,721 ms. All 440 Hz tones lasted
10.00–10.02 s in 20 ms windows and no PCM underruns occurred. S75 controls
at 66 × 48, 88 × 64 and 132 × 96 kept the original cadence and gave
1,739 → 1,734 UI pictures across six runs, with no late drops or underruns
and six skipped packets in each image.

**Direct sound packets.** Counts from the host player with an allocation
counter at the sound queue. With 12 s of MPEG-4 at 160 × 120, 15 fps, the
44.1 kHz AAC streams at 64 kbit/s mono and 128 kbit/s stereo each avoided
517 of 518 AVPacket allocations. The stereo stream passed 193,699 bytes
straight to the feed. The 128 kbit/s stereo MP3 AVI avoided 460 of 461
allocations and passed 192,262 bytes directly. The staging buffers for
AAC (4,103 bytes) and MP3 (4,513 bytes) disappeared. The three-second
AMR and PCM sync tests avoided all 150 and 130 queue allocations respectively.
PCM kept its 6,144-byte staging buffer. The five captured WAVs matched
byte for byte with zero underruns.

A single-frame MKV with four seconds of 320 kbit/s MP3 fills the 128 KiB
ring before playback. Previously the player signalled end of input to
audiod with packets still queued, cutting the audio off at 144,000 samples
per channel (3.27 s). Waiting to send the remaining 31 packets produced
178,560 samples (4.05 s with padding). The regression test checks duration,
sound and underruns.

**Decoded audio.** FFmpeg's aligned packed S16 and mono planar S16 can
go straight to the mixer or feed within the frame's lifetime. On the host,
13 WAV captures covering PCM, FLAC, Opus, Vorbis, ADPCM and AC-3 remained
byte-identical with no underruns. A three-second stereo FLAC fixture with
32,768 samples per block used to stall before playback. Its first 128 KiB
block could never fit alongside the WAV header in a 128 KiB ring. Splitting
the pending writes produced 132,480 output frames at 44.1 kHz, including
the output buffer's final padding. The host test exercises this case.

**Video DSP resampling.** An EL71 debug run with memory timing on, after
8fa2cc64 and before the direct PCM writes, played nine-second MPEG-4 clips
at 160 × 120 and 15 fps. Across AAC at 8, 12 and 22.05 kHz, MP3 at 11.025,
16 and 24 kHz, PCM at 24 kHz and FLAC at 16 kHz, automatic DSP filtering
reduced total busy CPU time from 63,712 to 59,940 ms (5.9%) compared with
software. It showed 1,044 versus 1,056 pictures of 1,072 after previews.
Forcing decoder offload as well took 62,249 ms for 1,050 pictures. Native
44.1 kHz AAC and MP3 and 48 kHz FLAC controls used no DSP filtering.
Across all 33 plays there were no PCM underruns. Every captured 440 Hz tone
spanned 8.94–9.02 seconds and every stereo 660 Hz tone 9.00–9.02 seconds,
measured in 20 ms windows. See [video audio on DSP](video-audio-dsp.md)
for the policy and reproducible checks.

**Native FLAC feed comparison.** The host DSP model played a four-second
16-bit stereo FLAC track in Matroska with H.264 and produced a byte-identical
WAV to FFmpeg. The flash-and-beep test also covered seeking, default
selection with the DSP registered, and 24-bit fallback.

The EL71 debug flash with memory timing and stereo headset confirmed the
native route. These 12 s MPEG-4 clips used 160 × 120 testsrc2 at 15 fps
and 210 kbit/s with a 440 Hz tone and 660 Hz in the right channel for
stereo. CPU busy counts all active ARM time from the open command through
the end of playback. No run had a PCM underrun.

| FLAC | CPU busy, default → forced | UI frames | FLAC frames decoded on DSP |
| --- | ---: | ---: | ---: |
| 44.1 kHz mono | 62 → 73% | 176 → 177 | 115 |
| 48 kHz stereo | 70 → 92% | 171 → 176 | 125 |
| 16 kHz mono | 64 → 68% | 176 → 173 | 167 |

The 48 kHz stereo stream transferred 1,152,000 decoded samples through
the DSP. The 64-sample command limit protects the stock audio stream
([FLAC on the DSP](audiod-decoders.md#flac-on-the-dsp-t51d)). Command,
interrupt and copy costs made this path more expensive in video playback,
so it remains opt-in. The separate interpolation filter was added after
this comparison.

**Grouped FLAC commands.** After 02c1d7ce the DSP handles multiple
slices per wakeup. EL71 debug with memory timing and stereo headset,
same video encoder settings as above, GOP 12 and no B frames. Six
nine-second MKVs covered 16 kHz mono and 44.1 kHz stereo at 15 and
30 fps, 48 kHz stereo at 15 fps and 44.1 kHz stereo with additional
frequency-modulated tones at 25 fps. Both paths allowed automatic
DSP resampling. One pass started with the forced decoder, the other
reversed both the player order and the file order.

| Six clips | Active ARM ms, default → forced | UI pictures | Skipped packets | Decoded but dropped | FLAC frames on DSP |
| --- | ---: | ---: | ---: | ---: | ---: |
| First pass | 40,912 → 45,861 | 1,084 → 1,097 | 0 → 30 | 20 → 14 | 598 of 605 |
| Reverse | 41,045 → 46,162 | 1,096 → 1,101 | 0 → 30 | 15 → 15 | 588 of 605 |

Forced FLAC took more active ARM time on every clip, even though a
few more pictures reached the display in total. Each 440 Hz tone and
each stereo 660 Hz tone spanned 9.00–9.04 seconds of continuous
20 ms windows, and no PCM underruns were counted in 24 plays. Keep
FFmpeg FLAC as the video default. The DSP continues to serve the
interpolation filter where applicable.

**MPEG-4 Part 2 block decoding.** On ARM build just
`libavcodec/mpeg4videodec.c` at `-O2` in addition to the existing FFmpeg
exceptions. This adds 9,344 linked text bytes on both EL71 and S75 debug
images, of which 9,312 are copied into SDRAM. A standalone arm926 trace
replayed 1,024 inter residual blocks sampled every 53rd block from a
320 × 240 Simple Profile camera re-encode. QEMU translation-block counts
inside `mpeg4_decode_block` fell from 305,305 to 268,331 ARM instruction
slots (12.1%). Status, bit position, last index and all 64 coefficients
matched for every block. This count excludes memory stalls. `-O3` used
270,844 slots. Reusing the lookahead across multiple symbols used 300,195
at `-O2`. Neither alternative was retained.

Memory-timed debug flash runs played a 15 s, 25 fps camera re-encode with
mono AAC, and the original 640 × 480, 30 fps MOV with µ-law audio. Counts
exclude the preview. The EL71 comparison used the video and audio changes
through ff42c4ff and inserted padding after the `-Os` object in the control
only, to match addresses for shared reconstruction, H.263, the player and
the end of static RAM. S75 used ordinary links, with both run orders.
There were no PCM underruns in these comparisons.

| Camera clip | UI pictures, `-Os` → `-O2` | Late drops | Skipped packets | CPU busy |
| --- | ---: | ---: | ---: | ---: |
| EL71 320 × 240 | 184 → 245 | 88 → 55 | 102 → 73 | 96 → 95% |
| EL71 MOV | 30 → 40 | 7 → 9 | 412 → 400 | 88 → 89% |
| S75 320 × 240 | 125 → 154 | 121 → 124 | 128 → 96 | 98 → 99% |
| S75 repeat | 136 → 169 | 121 → 117 | 117 → 88 | 97 → 97% |
| S75 MOV | 34 → 41 | 5 → 5 | 410 → 403 | 88 → 88% |
| S75 MOV repeat | 27 → 43 | 11 → 6 | 411 → 400 | 88 → 90% |

Results depend on the clip and build. On a synthetic QVGA control, S75
showed 294 → 298 and 284 → 293 pictures, with CPU busy falling from 83
to 78% and 88 to 81%. EL71 showed all 300 pictures both ways, but CPU
busy rose from 71 to 77%. Even the unchanged H.263 control varied from
61 to 71% on EL71. In an earlier EL71 build, extending `-O2` to H.263,
motion compensation and shared MPEG video decoding gave only 234 and 239
pictures on the 320 × 240 camera test, versus 298 and 299 for the narrow
change. Those extra flags were dropped.

**Recovery from a temporary stall.** The host player’s
`--stall 1600 1350` pauses the presentation callback for 1,350 ms at
1,600 ms, outside the measured decode time. A six-second silent 176 × 144
testsrc2 AVI at 15 fps with one key every 12 frames showed 29 → 67 of
90 pictures in both MPEG-4 and H.263. In the last three seconds the
count rose from 4 to 42. With one key every six frames, MPEG-4 showed
32 → 67. The previous wait for twelve timely keys outlasted these clips.
The regression test checks the gap during the stall and the number of
subsequent pictures with increasing timestamps.

**H.263 recovery on S75.** In the owner's 177 s `25fps.mkv`, 320 × 240
H.263 at 25 fps with 22.05 kHz mono AAC, the demuxer reported all
4,424 packets as keys. The H.263 header check matched all 370 I and
4,054 P pictures in a sequential decode. Flushing references and
resuming on a P picture made FFmpeg predict from a black image.
Check PTYPE or PLUSPTYPE before accepting a flagged restart point.
The filter leaves intact reference chains alone.

At a simulated 70 ms per picture for the first 20 seconds on the host,
159 of 179 RGB565 frames differed from a sequential decode at the same
timestamps. With the check, all 211 presented frames matched exactly.
In three six-second H.263+ AVIs made from C25 at 132 × 176, 176 × 132
and 320 × 240, each original run showed 44–45 nearly black pictures
(mean luma under 8) out of 54. Each corrected run showed 65 pictures
with minimum mean luma 116.

The S75 debug emulator with memory timing played the full MKV, comparing
8ae6eda0 with 35751b34. No PCM underruns were counted. Measuring from
the start of playback excludes the opening preview.

| Run | Decoded | Skipped | Late drops | UI pictures | UI fps |
| --- | ---: | ---: | ---: | ---: | ---: |
| Unchecked flags, corrupted | 3,568 | 855 | 2 | 3,555 | 20.07 |
| Verified restart pictures | 3,469 | 954 | 237 | 3,152 | 17.80 |

For 84 screenshots per run between 4 and 60 seconds, compare the full
132 × 74 image to the closest RGB565 reference in a window of 15 frames
before to 25 after the last position query. Median absolute RGB error
fell from 7.75 to 0.32 levels out of 255. The worst corrected capture
was 3.53. This checks visible image content. The window allows for
serial and capture delays, so it cannot measure synchronization.

Comparing the scaler before and after e5878906 separately produced
identical output for 14,592 conversions under host sanitizers and
1,140 on ARM926, covering both screen sizes and rotations across
18 hardware test clips and the three AVIs. On timed S75, the central
120 × 103 pixels matched across 18 paused, sought and rotated screen
pairs for those AVIs and the S25, C25 and W192 controls.

**ARM926 coefficient clearing.** In the first 12 seconds of the S75
H.263 run, clearing six coefficient blocks accounted for 3.2% of
6,714 guest PC samples. The revised patch 0009 uses eight STMIA stores
of four zero words per 8 × 8 block. Halfword-only alignment still
takes the memset path. Code grew by 32 bytes. Under qemu-arm on ARM926,
2,000 aligned clears including the harness took 360,372 → 148,372
instructions. All 256 initial byte values at four halfword offsets
passed, including guards on both sides of the 768-byte region.

Timed S75 runs with the verified key check, copying the opening
21 seconds and an 18-second excerpt starting near 80 seconds from
the same MKV without transcoding. No PCM underruns were reported.

| Order | UI pictures per clip | Decoded total | Skipped | Late drops |
| --- | ---: | ---: | ---: | ---: |
| Opening then middle | 369 → 386, 303 → 299 | 755 → 800 | 222 → 177 | 72 → 99 |
| Middle then opening | 281 → 303, 383 → 406 | 754 → 784 | 223 → 193 | 72 → 63 |

With arm-none-eabi-gcc and qemu-arm installed, building the host
target `video_arm_blocks` and running `ctest --test-dir build/host -R
video.arm_blocks` repeats the guard and byte tests. A separate ARM926
decode compared all 4,424 frames of the original MKV with the old
and new clear functions. The complete 320 × 240 YUV420P output was
byte-identical, SHA-256
`45bcb696cf5edf8e437a349c5dbfd2a454b9cc32616af373a3945c5780f9fe8f`.

Additional S75 trials on the same clips kept the verified restart
check throughout. The following alternatives were discarded.

- Building only `ituh263dec.c` with `-O2` displayed 364 and 280
  pictures, or 279 and 384 in reverse order. Skipping coefficient
  work for inter blocks with no residual gave 391 and 314 with
  `-Os`, but combining it with STMIA gave 399 and 295. The second
  excerpt lost four pictures relative to STMIA alone. Avoiding a
  clear on a malformed block also needs separate error-path tests.
- Increasing restart lead to three frame decodes gave 371 and 299
  pictures. On its own, allowing an already-late H.263 picture
  through after a 50 ms display gap up to 150 ms late gave 391 and
  327. Combining that policy with both block changes fell to 380
  and 252. Keep the stricter timing rule pending hardware validation.

**Overdue H.263 keys with compressed sound.** In the same S75 MKV,
decoding a picture can take 31 ms of a 40 ms frame interval while
audio and display work push delivery more than 150 ms behind. Waiting
for the 300 ms recovery threshold can mean decoding and discarding
most frames in a sequence. During this interval, when lag is at least
level two and keys are frequent, the player can restart at a queued
key whose timestamp has already arrived. The H.263 header check still
applies. This requires an active compressed audio feed, no B-frames
and normal playback. The 120 ms display deadline stays unchanged.

A first trial without the audio guard used the full 177 s MKV with
22.05 kHz mono AAC twice against 079f7850 on S75 with
`PMB887X_MEMORY_TIMING=1`. CPU usage stayed at 98%. Peak lateness
includes frames discarded before display.

| Run | UI pictures | Skipped | Late drops | Peak lateness (ms) |
| --- | ---: | ---: | ---: | ---: |
| 1 | 3,574 → 3,659 | 636 → 578 | 102 → 60 | 202 → 249 |
| 2 | 3,573 → 3,664 | 642 → 581 | 94 → 64 | 209 → 183 |

The unguarded trial lost one picture on a silent synthetic clip
after a 230 ms stall. The final version leaves silent and local PCM
playback unchanged. Timed S75 results below use this version and
two 12 s stream copies from the opening and near 80 s. Each row
reports both clips together except for the two UI counts. Order
affected the results, including a loss on the first opening play.
Neither trial reported PCM underruns. These are emulator results.

| Order | UI pictures per clip | Skipped | Late drops | CPU time (ms) |
| --- | ---: | ---: | ---: | ---: |
| Opening then middle | 236 → 216, 127 → 219 | 35 → 77 | 189 → 73 | 26,220 → 25,803 |
| Middle then opening | 214 → 223, 243 → 252 | 101 → 91 | 25 → 26 | 25,918 → 25,747 |

The host test `Engine.test_h263_due_key` stalls a 25 fps H.263/AAC
clip at 800 ms for 260 ms before the 960 ms key. It checks recovery,
audio underruns and the RGB565 pixels at every displayed timestamp.
With 33 ms of artificial decode delay and a 220 ms stall at 900 ms
on the original MKV, all 545 frames captured over 22 s matched
sequential decoding, including after three skipped packets.

Other timed S75 trials failed to improve both excerpts consistently.
Bypassing uncoded H.263 inter blocks gave 203 and 183 UI pictures
in opening-first order and 195 and 252 in reverse. Compiling
`mpegvideo_dec.c` at `-O2` gave 166 and 147, then 142 and 169.
Reusing chroma across mapped output rows reduced UI pictures on
the card's H.264 L192 clip from 246 to 183. A two-row variant gave
252 but lost three pictures on W256 and nine in reverse order.
None of those changes were retained.

**Uncoded H.263 inter blocks, patch 0015.** A fresh memory-timed
S75 profile of the two excerpts above found 3.8–4.6% of sampled PCs
in `ff_h263_decode_mb` and 3.2–3.3% in `h263_decode_block`
(13,683 samples). For an uncoded inter block the latter consumes no
bits and only sets the last coefficient index to −1. Set that index
in the caller. Keep coefficient clearing, error handling and intra
DC decoding. This revisits a shortcut with mixed results on earlier
firmware, using the current audio and recovery paths.

On ARM926 under qemu-arm, 120 packets from the start of the recording
took 163,608,746 → 161,990,094 guest instructions including the decoder
harness. All 4,424 decoded 320 × 240 YUV420P frames matched byte for
byte. Host RGB565 comparisons also matched on 11 AVI and FLV clips
including H.263+, slices, unrestricted vectors and overlapped motion.

S75 debug against af06b1a9, with `PMB887X_MEMORY_TIMING=1` verified
on QEMU. Each run played both 12 s excerpts. No PCM underruns occurred.

| Order | UI pictures | Skipped | Late drops |
| --- | ---: | ---: | ---: |
| Opening then middle | 436 → 434 | 122 → 99 | 31 → 49 |
| Middle then opening | 423 → 447 | 112 → 97 | 49 → 35 |
| Opening then middle, repeat | 437 → 425 | 120 → 89 | 29 → 71 |
| Middle then opening, repeat | 426 → 443 | 116 → 99 | 42 → 37 |
| Total | 1,722 → 1,749 | 470 → 384 | 151 → 192 |

CPU time was nearly unchanged at 104,399 → 104,312 ms. The decoder
finished 1,918 → 2,004 pictures, including more discarded after decode.
The UI gain depended on order. An extra baseline run using the same
image gave 415 and 420 UI pictures, so the instruction count provides
the clearer evidence of a small speedup.

Five shortcuts for skipped blocks, direct motion compensation and
residual handling lowered ARM instruction counts but reduced UI
pictures on both orders. Four-pixel packed DC addition matched 393,216
block comparisons. Combined with the guard it took 159,246,457
instructions but displayed 418 and 420 UI pictures. Neither motion
nor packed addition changes were retained.

**Opus small divisors.** ARM builds enable libopus's
`USE_SMALL_DIV_TABLE`. The CELT range decoder and band allocation use
the high half of a reciprocal product plus an exact correction for
divisors up to 256. Larger divisors still use division. The EL71
debug image grew by 1,504 bytes, including 992 bytes of SDRAM code.
The general division helper stays in the boot image's first 64 KiB
for the image check.

Under qemu-arm on ARM926, the first 20 packets of 48 kHz stereo Opus
at 96 kbit/s took 11.38 → 10.80 million instructions. Decoded PCM
matched byte for byte across 55 seconds of inputs including mono,
stereo, voice and low-delay modes at 12–192 kbit/s with packets from
2.5 to 60 ms. A 12 kbit/s voice control showed no instruction gain.

Memory-timed EL71, nine-second MKVs with 160 × 120 MPEG-4 testsrc2
at 210 kbit/s, GOP 12, no B frames and Opus tones. Reversing run
order gave a second comparison. At 15 fps with 96 kbit/s stereo,
displayed frames went 81 → 93 and 82 → 90, with active CPU time
8,857 → 8,728 and 8,836 → 8,655 ms. Skipped packets went 18 → 7
and 12 → 7, late drops 5 → 15 and 16 → 18. At 20 fps with 32 kbit/s
stereo the display counts were 111 → 122 and 111 → 112. Both channels
were continuous in those captures. The 15 fps mono control was within
one picture. At 30 fps, 96 kbit/s stereo still had audible gaps
with this change alone (189 → 186 and 175 → 184 displayed frames).

**Opus SILK resampling.** The ARMv5E decoder uses the same eight
coefficients and Q15 rounding as the generic filter, with packed 16-bit
multiply-accumulate instructions for 16 to 48 kHz. The Q16 step of
43,691 repeats phases 0, 8 and 4 across each 160-sample batch. Other
ratios and unaligned buffers retain the general loop. EL71 code grew
by 672 bytes. The ARM926 `video.opus_silk` test compares the original
and optimized output and saved state for 14,400 blocks. Across the
same 55 seconds of Opus streams as the reciprocal-table test, all PCM
matched. On 20 packets, ARM instructions fell from 11.36 to 10.51
million on 32 kbit/s stereo and 5.79 to 5.34 million on 24 kbit/s mono.

Debug emulators with memory timing, 160 × 120 MPEG-4 testsrc2 at
20 fps with stereo and 15 fps with mono, then 320 × 240 H.264 and
MPEG-4 camera footage with mono Opus. S75 omitted the H.264 case.

| Run | Active CPU ms | UI pictures | Skipped | Late drops |
| --- | ---: | ---: | ---: | ---: |
| EL71 | 35,747 → 34,857 | 420 → 447 | 310 → 298 | 69 → 54 |
| EL71 reverse | 35,464 → 34,748 | 404 → 408 | 318 → 303 | 82 → 91 |
| S75 | 27,039 → 26,380 | 354 → 390 | 89 → 89 | 113 → 77 |

All plays reported zero PCM underruns. EL71 captured continuous
tones throughout. The reverse H.264 run alone lost one UI picture
(24 → 23), and the first gained three (22 → 25).

**RGB565 reduction and enlargement.** Full-range video uses CPU colour
conversion. During 4:3 horizontal reduction the centred map picks lumas
0, 2 and 3 from each group of four. Reuse chroma corrections for the last
two and for the next row when the chroma row matches. When widening an
even-width input by less than a factor of two, convert each pair once
and repeat RGB565 words according to the existing map. Neither path
allocates extra memory. The EL71 debug image grew by 1,152 bytes.

On the memory-timed EL71, the scaler took 9–11% of PC samples on
full-range MJPEG. The table gives ten-second `testsrc2` AVIs at 25 fps
with `yuvj420p`, FFmpeg MJPEG, mono 44.1 kHz PCM and the normal UI.
Each run dropped one late picture per file. Skips are separate.
The 440 Hz captures lasted the full ten seconds without gaps.

| Input, quantizer | UI pictures | Skipped packets | Active CPU ms |
|---|---:|---:|---:|
| 320 × 240, 5 | 153 → 166 | 95 → 81 | 10,089 → 9,950 |
| 320 × 180, 7 | 206 → 216 | 42 → 29 | 9,757 → 9,474 |
| 320 × 240, 10 | 185 → 198 | 63 → 49 | 10,053 → 9,815 |
| 176 × 144, 7 | 200 → 196 | 41 → 38 | 9,500 → 9,233 |

In the last case the decoder published three more pictures, but more
coalesced before display. Two comparisons at identical code addresses
gave 186 → 190 and 196 → 198 UI pictures with 87 → 83% CPU both times.
Full-range H.264 camera controls (GOP 12, lower bitrate, Baseline)
gave 51 → 52, 26 → 30 and 40 → 42 UI pictures. All 768 reduction
and 20,544 enlargement comparisons against the previous scaler matched
byte for byte under ASan and UBSan. `video.vuy` covers both paths with
padded, bottom-up input and halfword-offset output on host and ARM926.

**Native PCM feeds.** On little-endian systems the video engine's
16-bit interleaved PCM is already in the format audiod needs. The WAV
backend reads it directly into the destination, at most 2,048 frames
per request to stay within the 8 KiB feed lookahead. It still calls
the reader's seek and read functions, so cancellation and short reads
work as before. A trailing partial frame is ignored. Ordinary files
and other encodings retain the buffered decoder. The audio unit test
checks samples in both channels, mono, an odd first request, EOF one
byte short of a frame and a seek back into retained data.

The EL71 comparison kept the same feed scheduling on both sides,
memory timing enabled. The nine-second, 160 × 120 MPEG-4 fixtures
had 48 kHz stereo audio. At 30 fps, Opus gave 129 → 142 UI pictures,
then 168 → 180 in reverse order. PCM gave 229 → 252 and 247 → 247.
Vorbis gave 263 → 262 and 264 → 255, with 0 → 9 packets skipped in
the second run. At 15 fps FLAC showed 134 both ways, then 129 both
ways, with active CPU time 7,243 → 7,140 ms and 7,675 → 7,527 ms.
Both 440 and 660 Hz tones were continuous in all 16 captures.

**Keeping PCM ahead without blocking pictures.** Waiting for the video
worker to supply more PCM could account for most of audiod's 500 ms
overload window. Demoting an idle decoder below the video worker
then starved the output even with decoded sound waiting in the feed.
Audiod now excludes the time blocked on the writer from the load
estimate. The test still charges the time spent decoding and resampling.

For fast, non-reordered decoders with adaptive pacing and for Microsoft
Video 1 with locally decoded sound, the worker counts
samples since the last seek, including those already moved to audiod.
Allow at least 200 ms for startup and keep at least two video packets.
The PCM lead target is 300 ms through 22.05 kHz and 150 ms at higher rates.
The longer lead lets audiod keep its [DSP filter reserve](video-audio-dsp.md#low-rate-pcm-lead)
while decoding the next pictures. For adaptive decoders, if pictures are already late
enough to drop, a key due within one decode can resume the sequence
before the ordinary 300 ms recovery threshold. When the measured
picture decode uses 65% or more of the frame budget, keep the deeper
reserve. Applying the shorter reserve to every MPEG-4 source cut
320 × 240 mono Opus camera playback from 101 to 56 UI pictures. A
90 ms target also produced a gap on a stereo pressure test.

Run the optional check on a debug image with memory timing enabled.

```sh
PMB887X_MEMORY_TIMING=1 python3 test/emu/video_test.py --board el71 --only opus --yuv --no-build
PMB887X_MEMORY_TIMING=1 python3 test/emu/video_test.py --board s75 --only opus --no-build
```

The nine-second 160 × 120 MPEG-4 clip (210 kbit/s, no B frames,
GOP 12) carries 96 kbit/s stereo Opus at 48 kHz. Check both tones,
the output underrun counter, duration within 500 ms and at least
30% of the source pictures reaching the screen. The 30 fps EL71 run
went from 23 PCM underruns and 10,360 ms playback to zero and 9,010 ms.
This prioritises continuous sound under overload. UI presentations
fell from 173 to 124, skips rose from 10 to 70 and late drops from 30
to 72. The new capture contained 9,020 ms of simultaneous 440 and
660 Hz tones without a missing 20 ms window. On S75 the 15 fps run
went from 78 to 103 UI pictures, with 7,460 ms of both tones after
the speaker fade-in. EL71 with DIF disabled also runs the 15 fps
case. It displayed 55 pictures with continuous sound.

**Further decoder and queue trials.** The following debug EL71
comparisons with memory timing did not justify shipping the changes.

- Making the H.264 pixel shift constant across the macroblock, slice and
  deblocking code preserved the complete RGB565 hashes of eight clips.
  The synthetic 240-pixel control improved from 145 to 163 UI pictures,
  then 133 to 144 in reverse order. The camera clip with a 25-frame GOP
  fell from 40 to 36 and from 40 to 35. A CAVLC single-coefficient
  shortcut gave 136 pictures on the first control. Arbitrary references
  were never skipped to improve a result.
- Moving the H.264 and HEVC CABAC objects' read-only tables into SDRAM
  cost 2,624 bytes. With equal space reserved in the flash-table control,
  six H.264 streams gave 145 → 143, 36 → 35, 23 → 23, 55 → 54, 70 → 69
  and 40 → 40 UI pictures. The tables stay in flash.
- Retaining one empty packet header per queue gave 283 → 283 and
  274 → 276 pictures on 160 × 90 and 160 × 120 MPEG-4, 242 → 241 on
  H.264 and 245 → 245 and 247 → 247 on MJPEG. Queues still free headers
  on use.
- Bypassing Opus multistream scratch for an identity channel map
  preserved WAV hashes for seven host tracks including gain, remapped
  stereo and surround. But the 48 kHz, 96 kbit/s stereo track with
  160 × 120 MPEG-4 at 15 fps gave 90 → 79 pictures. At 30 fps it showed
  142 both ways and PCM underruns rose from 3 to 17. This demanding
  combination can still interrupt sound.
- Packing the CABAC range and transition into one lookup matched 262,144
  arithmetic cases. ARM926 instruction counts from qemu-arm over 24 H.264
  packets of the camera re-encode with a 12-frame GOP went from 44.47
  million to 44.00 million in C and 44.03 million with inline assembly.
  The EL71 displayed 54 pictures in all three runs. Across six files the
  totals were 373, 372 and 376, at a cost of another 2 KiB of tables.
- Clipping motion compensation results through a table or conditional ARM
  instructions matched 6,144 blocks each. These and the CABAC trials also
  matched decoded YUV for the first 24 packets of eight clips in normal,
  non-reference discard and loop-filter skip modes. The clipping table
  brought the same 44.47 million instructions down to 43.01 million, but
  the EL71 displayed 55 → 46 pictures on the camera clip and 160 → 132 on
  the 240-pixel control. Conditional instructions gave 48 and 133.
- ARM assembly packing for DIF matched 756 cases at native, 3:2 and 2×
  size. With the shorter presentation timer, six 30 fps EL71 controls
  lost 27 pictures in total. The S75 showed no consistent benefit.
  A separate 4:3 reduction matched 504 cases and saved 30% of packing
  instructions. The camera control displayed 242 pictures either way.
- Unrolling the CELT decoder loops in libopus saved 1.2% of ARM
  instructions on 20 stereo packets at 96 kbit/s but added 34,936 bytes.
  Compiling the same code at `-O3` saved less than 1%.

**Remaining opportunities, in order.**

1. H.264 reference throughput limits long GOPs. In the AAC camera re-encode,
   12.5% of PC samples were in the CABAC macroblock routine, 3.3% in non-DC
   residual decoding and 3.2% in get_cabac. A further ARM entropy decoder
   rewrite needs decoded-frame comparisons across profiles and malformed
   streams. Skipping arbitrary references risks corruption. For inputs
   under the user's control, shorter closed GOPs give more restart points.
2. MPEG-4 spends 5.0% and 4.8% in macroblock and block decoding, plus 4.0%
   in motion compensation. Potential future work includes ARM-specific VLC
   decoding and packed saturating residual adds with full pixel comparisons.
3. Check these workloads on physical phones. The emulator does not establish
   handset NOR wait states, actual display contention or audible sync. More
   SDRAM-resident code competes with the decoder heap and needs a measured
   advantage on the target.

### Benchmark set, 2026-12-17

The owner's rule for this round: the emulator's ARM runs two to three times
faster than the phone's, so frame rates measured in it are optimistic by that
much. A clip that plays at 25 fps with the CPU 60% busy in the emulator is
already overloaded on the phone. Changes are judged by **ARM busy time** for the
same work (`fw89 cpu-info`, the phone's clock), PC-sample profiles and ARM926
instruction counts, and frame rates only where nothing else is possible.

`test/emu/video_bench.py --board el71 [--profile] [--full] [--clips A,B]` makes
eight ten-second clips with the host's FFmpeg from synthetic sources only (a moving
crop of `testsrc2` with temporal noise, sine tones), cached in
`build/video-bench/clips`. They cover what [What to expect](#speed) recommends
and the common heavier files: MPEG-4 Part 2 QVGA 25 fps with stereo AAC (MP4), with
stereo MP3 (Xvid-tagged AVI), with two B-frames, H.263 QCIF 15 fps in 3GP, H.264
Baseline and Main (two B-frames, CABAC) at QVGA 25 fps, Motion JPEG 160 × 120
with PCM and Microsoft Video 1 320 × 180. `--list` prints each recipe. The tool
boots the debug image with `PMB887X_MEMORY_TIMING=1`, the EL71 headset and the
radio on, plays each clip to its end and prints the engine's summary, the busy
time over the play and the `gfx-stats` stage averages. Build the image with the
fullflash variable set, otherwise it has no DSP stream and plays no sound, which
leaves audiod out of the profile.

**Profiles.** `--profile` stops the VM through the QEMU monitor every 3 ms of
host time, reads R15 and continues. While the VM runs, QEMU stores the PC
only at TB exits and indirect branches, so a running read charges a leaf reached
by `bl` to its caller: the earlier sampler (above) never once landed in the AAC
decoder. A stopped VM is at a TB boundary with the exact PC and the phone's clock
stopped. `--json` keeps each PC for `addr2line`.

**Spurious wakeups (NuttX patch 0012).** The first profiles put 5–12% of the
samples in the engine's own loop: `receive` (where `present` and its wait for the
presentation time are inlined), `demux`, `audio_poll`, `clock_now` and the clock
and semaphore system calls. A counter in `wait_ms` found 21,359 waits in ten
seconds of MS Video 1, 21,021 of them shorter than a millisecond: the 20 ms wait
ran about 85 times a frame. In NuttX 13.1.1, `pthread_cond_clockwait` raises the
condition's waiter count and a timeout never lowers it. Each later broadcast
(the UI's return of a lent picture, 25 a second) then posts once for every wait
that ever timed out, and the surplus posts make the next waits return at once.
The patch takes a timed-out waiter off the count, or consumes the post a
signaller already sent it. The same clip then made 579 waits. audiod's player and
DSP output and telephony also use timed waits on conditions others broadcast.

| Clip, EL71, ARM busy ms over the 10 s play | main | patch 0012 |
|---|---:|---:|
| MPEG-4 QVGA + AAC | 9,079 | 7,924 |
| MPEG-4 QVGA (Xvid AVI) + MP3 | 9,393 | 8,504 |
| MPEG-4 QVGA, two B-frames + MP3 | 6,840 | 6,224 |
| H.263 QCIF 15 fps + AAC | 7,288 | 5,609 |
| H.264 Baseline QVGA + AAC | 8,576 | 8,450 |
| H.264 Main QVGA + AAC | 8,613 | 8,501 |
| Motion JPEG 160 × 120 + PCM | 7,444 | 5,441 |
| Microsoft Video 1 320 × 180 + AAC | 7,403 | 5,601 |

Displayed pictures did not change by more than a few. The H.264 clips stay
overloaded and decode for most of the time saved.

**Microsoft Video 1 in place.** FFmpeg's decoder keeps one picture and updates
only the changed blocks (`ff_reget_buffer`). The engine's reference to the
shown picture (`v->last`, kept for a redraw while paused) made every packet copy
the whole picture first: `memcpy` was 10.2% of the samples. The engine now drops
that reference before sending a Microsoft Video 1 packet and takes it again when
the picture is presented. In the view, 5,601 → 5,137 busy ms and `memcpy` 1.4%.
In full screen (`--full`, the codec's intended use) the clip takes 4,394 ms, of
which `vscale_rgb555`, the RGB555 to RGB565 turn, is 8.5% of the samples.

**Xvid AVI with B-frames.** The same MPEG-4 with two B-frames showed 229 pictures
from MP4 and 117 from AVI. The AVI demuxer gives B-frame packets their DTS as
presentation time and leaves I and P packets without one. The engine paired only
the pictures without a time with the packets' DTS. When the first late picture
switched B-frames off, a P picture took a B packet's DTS and the offset froze at
three frames, not one. With B-frames back, each P picture then fell 80–120 ms
behind the B pictures before it, which switched B-frames off again: lag went
0 → 1 → 0 about three times a second for the whole clip. Now, if the first packet after
a start or seek has no time, every packet's DTS joins the calibration and every picture
takes the offset. Once a packet with a time shows the stream mixes the two (MPEG-4 with
B-frames), the first pair's offset holds: later pairs grow when B-frames are skipped,
and shrink after the DTS gap libxvid's packed B-frames leave behind the key (0, 4, 5, …;
the host test `avi-xvid-mp3` then showed its flashes 120 ms late). Streams with no
times at all (H.264 in AVI) calibrate as before. The clip shows 229 pictures (ARM 86%
busy, like the MP4's).

**Xvid IDCT on ARMv5TE (FFmpeg patch 0016).** MPEG-4 from Xvid, or any stream with the
`XVID` tag (most AVIs), switches FFmpeg to the Xvid IDCT so that the picture does not drift
from the encoder's. It was C: `ff_xvid_idct`, its `idct_row` and the C clamped put and add
took 16.7% of the samples on the Xvid AVI, against about 5% for the ARMv5TE simple IDCT on
the same video from MP4. `arm/xvididct_armv5te.S` does the rows with SMULxy on halfword pairs
and the columns with SMULWx, writing the pixels straight from the column pass. A
DC row and rows 4–7 left empty are skipped. Every result is the C code's, including its
32-bit wraparound, its 16-bit row stores and a DC row it leaves as it is
(`test/arm/video/test_xvid_idct.c`, 600,000 blocks from the full int16 range to DC alone,
put and add; `video.arm_xvid_idct` in the host tests). On qemu-arm, typical coded blocks take
824 instructions instead of 1,475 for the C (FFmpeg's ARMv5TE simple IDCT: 1,107). On the
Xvid AVI with MP3 the IDCT is 4.9% of the samples and the ARM is busy 7,330 ms instead
of 8,504.

**With the DSP MP3 branch (fw89-cx75-helix, D108), not merged.** Merged into a scratch tree
on top of this work, MP3 soundtracks go to `mp3-dsp`. Three plays of each clip, EL71, busy ms
over 10 s:

| Clip | this work | with fw89-cx75-helix |
|---|---|---|
| MPEG-4 QVGA (Xvid AVI) + MP3 | 7,581, 7,603, 7,580 | 7,824, 7,917, 7,833 |
| MPEG-4 QVGA, two B-frames (AVI) + MP3 | 7,211, 7,952, 8,012 | 7,354, 7,427, 7,369 |

So with a 25 fps QVGA picture the DSP MP3 frees little or no ARM time: +270 ms on one
clip, −340 ms (noisy) on the other. In the profiles, the MP3 decode on the ARM falls
from 7.7–9.5% of the samples to 1.3–1.4%, but the DSP traffic (`hal_dsp_shared_write`,
`hal_dsp_shared_read`, `dsp_irq`) rises from 5% to 10–15%. On the Xvid AVI, `fw89 dsp-info`
after a play counts 716 granules on the DSP and 52 (7%) back on the ARM
(`mp3 … fallback=52`). Those go through the bit-exact C model of the DSP's synthesis
(`mp3_synth.c`: `mac`, `imdct`, `polyphase`), 9.1% of the samples, more than Helix took
on the ARM for all 766 granules. The B-frame AVI had no such samples. Why
a granule falls back during video was not traced: that code belongs to the other branch.

**S75.** The ARM stays busy at 94–98% on all MPEG-4 clips, so here the gains show as
pictures. Main → this work, shown pictures (busy ms):

| Clip, S75 | main | this work |
|---|---|---|
| MPEG-4 QVGA + AAC | 169 (10,038) | 168 (10,050) |
| MPEG-4 QVGA (Xvid AVI) + MP3 | 136 (9,741) | 203 (9,584) |
| MPEG-4 QVGA, two B-frames (AVI) + MP3 | 106 of 128 decoded (7,784) | 183 of 183 (9,658) |
| MPEG-4 QVGA, two B-frames (MP4) + AAC | 181 (9,940) | 177 (9,876) |
| H.263 QCIF 15 fps + AAC | 149 (7,060) | 149 (6,989) |
| H.264 Baseline / Main QVGA + AAC | 27 / 14 (8,542 / 8,356) | 29 / 14 (8,409 / 8,259) |
| Motion JPEG 160 × 120 + PCM | 246 (8,172) | 247 (8,217) |
| Microsoft Video 1 320 × 180 + AAC | 249 (7,682) | 249 (6,864) |

Every S75 picture goes through LVGL: `render` takes 18–22 ms a picture, a third of
the ARM at 16 pictures a second, against 3.8 ms for the panel transfer. The direct
transfer (`yuv`) is off on the S75 until hardware step 6
([S-display-path.md](spikes/S-display-path.md)).

**The S75's direct transfer in the emulator.** Switched on, it first refused every picture
with `gfx-yuv: layer`. `fw89 ui-state` during the play said `video/video+lowbattery`:
the emulated S75 battery read 10% at the emulator's 3700 mV
([emu gap](emu-gaps/README.md#fixed-upstream)), and "Battery low" stays over every screen
until a key closes it. The same dialog was in the screenshots of main's S75 orient and overlay
failures. Since 2026-12-18 `tools/emu/emu.py` starts every phone at 3800 mV and the dialog no
longer comes up; with `--yuv` the S75 passes orient and overlay and takes the direct transfer
for about four pictures in five (the rest while the OSD is up). The build mask still keeps
it off on the phone. Busy ms, S75, this branch (as left: LVGL) → `gfx-proto yuv on`:

| Clip, S75 | LVGL | direct (`yuv`) | shown, LVGL → direct |
|---|---:|---:|---|
| MPEG-4 QVGA + AAC | 9,572 | 8,440 | 237 → 238 |
| MPEG-4 QVGA (Xvid AVI) + MP3 | 8,470 | 7,461 | 242 → 245 |
| MPEG-4 QVGA, two B-frames (AVI) + MP3 | 8,677 | 7,670 | 239 → 242 |
| MPEG-4 QVGA, two B-frames (MP4) + AAC | 8,788 | 7,852 | 225 → 234 |
| H.263 QCIF 15 fps + AAC | 5,461 | 4,694 | 149 → 149 |
| H.264 Baseline / Main QVGA + AAC | 8,754 / 8,247 | 8,682 / 8,410 | 29 / 17 → 34 / 19 |
| Motion JPEG 160 × 120 + PCM | 6,629 | 5,491 | 249 → 249 |
| Microsoft Video 1 320 × 180 + AAC | 4,864 | 3,717 | 249 → 249 |

**The scaler's 4:3 row in assembly.** `scale_armv5te.S` does `vscale_run_vuy`'s 320 → 240
reduction from word loads: eight luma and four chroma pairs in, six VUY words out, 4.8
instructions a pixel where the compiler made eight with seven byte loads. Per 320 × 240
picture: 341,903 → 223,283 instructions (qemu-arm, `test_vscale bench aligned|unaligned`).
In the memory-timing profile the scaler fell only from 6.1% to 5.4% of the samples (about
12.8 → 11.3 cycles a pixel): its 172 KB of output a picture, written past the cache
(the ARM926 doesn't allocate on a write), costs more than the loads saved. On the phone
the gain lies between those two figures.

**MPEG-4 B-frame averaging in assembly (FFmpeg patch 0017).** `hpeldsp_armv5te.S` gives
`avg_pixels_tab[0..1][0..2]` (whole, x2 and y2 half-pel; 16 wide as two 8-wide calls) for
ARMv5TE: aligned word loads shifted into place, one loop per source alignment, four
instructions per `rnd_avg32`. Per 16 × 16 average: 1,995 → 920 instructions. On the B-frame
clips the averages fell from 5.7% to 2.5–3.3% of the samples; xy2 (0.3%) stays in C.

| Clip, EL71, ARM busy ms | before the assembly | log hold + scaler + averages |
|---|---:|---:|
| MPEG-4 QVGA + AAC | 8,261 | 7,764 |
| MPEG-4 QVGA (Xvid AVI) + MP3 | 6,962 | 6,434 |
| MPEG-4 QVGA, two B-frames (AVI) + MP3 | 7,477 | 6,997 |
| MPEG-4 QVGA, two B-frames (MP4) + AAC | 7,314 | 6,897 |
| H.264 Baseline / Main QVGA + AAC | 8,485 / 8,406 | 8,268 / 8,100 |
| Motion JPEG 160 × 120 + PCM | 5,526 | 5,441 |
| Microsoft Video 1 320 × 180 + AAC | 4,583 | 4,506 |

H.263 QCIF (neither path) read 4,889 → 5,210 in this run: within the run-to-run spread
under the host's load. Pictures shown did not change.

**Left for later:** H.264. Its time is spread: CAVLC or CABAC entropy decoding 10–12%
(branches, no data parallelism), `mc_part_420_complex` 4–7%, `hl_decode_mb_complex` 4%, the
three qpel lowpass filters 1–1.6% each, chroma MC 1.2–1.5%. No single routine would give
what the IDCT or the averages did; the qpel filters are the next candidates. The S75's LVGL
picture path, until the direct transfer is cleared on the phone.

**No flash writes during playback.** `hal_cfi_put` and `cfi_get` were 3–4% of the samples in
every build. A gdb breakpoint on `hal_cfi_put` during a play (the monitor's `gdbserver`, then
`bt`) showed one writer, the system log: `fw89_logs.c` appends the console's lines to
`/data/logs/dmesg.log` (sieffs on the NOR) every 30 s or per 4 KiB. The video engine now holds
it while it plays (`platform_log_quiet()`, with its CPU level): the writer then appends only before
its 16 KiB ring would overwrite lines. Both clips profiled had no flash samples left; MPEG-4 + AAC
8,261 → 7,988 busy ms.

**The DSP for video: not worth it (analysis only).** Each word the ARM moves through the
DSP's shared memory is a 16-bit uncached access. Sending 44.1 kHz stereo PCM (88,200 words/s)
shows as 3% of the samples here, about 0.34 µs of ARM time per word. An 8 × 8 IDCT on the
DSP needs its 64 coefficients there and 64 results back: 128 words, about 44 µs of ARM
time, and the decoder waits for the result before motion compensation can use it. The
ARMv5TE IDCT computes the block in about 824 instructions, roughly 10 µs. Colour
conversion is worse still: 0.75 words a pixel in and one or two out, against a few
instructions a pixel on the ARM. Motion compensation reads whole reference pictures that
are in SDRAM, not in the DSP's 8 K free words. There is also no room: the free P-RAM
(P:1A5E–1FFF) already holds the FLAC, MP3 and interpolation kernels, and the free XRAM
(D:0A00–2A5F) is lost to a traffic channel ([dsp-memory-map.md](hw/dsp-memory-map.md)
facts 18, 26). The DSP pays only where little data goes in for a lot of arithmetic, which
is audio. It is busy with the soundtrack anyway.

### Standalone decoder counts

**Instruction counts** (qemu-arm, `-Os` FFmpeg as built, ARM926 code; M instructions per
second of media; the phone has about 140 M a second: 208 MHz at about 1.5 cycles an
instruction, less the system's share):

| Stream | Full | Skipping non-reference frames | and the loop filter |
|---|---:|---:|---:|
| H.264 High 320 x 240, 25 frames/s (owner's MVI, busy) | 175 | 105 | 85 |
| H.264 High 320 x 240, 30 frames/s (owner's FLV) | 133 | 111 | |
| H.264 High 320 x 240, 25 frames/s (Moscow, Aloe Vera) | 86-123 | | |
| HEVC 320 x 240, 59 frames/s (owner's MP4) | 568 (452 at `-O2`, as built) | 349 | 307 (239 at `-O2`) |
| MPEG-4 SP 640 x 480, 30 frames/s, 4 Mbit/s (owner's MOV) | 264 | | at half size: 172 |
| Sound: libopus stereo 48 kHz (music) / 5.1 | 25 / 68 | | |
| Sound: FLAC / `aac_fixed` stereo / 5.1 / AC-3 5.1 to stereo | 13 / 15 / 42 / 26 | | |
| Sound, not used: FFmpeg's float Opus / Vorbis / AAC | 218 / 105 / 113 | | |

The original trial of `-O2` for the whole of FFmpeg saved 3% on H.264
and MPEG-4 for 455 KB. The firmware uses selected per-file flags in
`third_party/ffmpeg/CMakeLists.txt`.

**H.264 on ARM926, patch 0008.** The CABAC decoder keeps the arithmetic interval in
registers and uses ARM conditional instructions and CLZ. The 8-wide quarter-pixel
filters factor the six coefficients and keep a rolling window down the column.
On the first ten video packets of each 320 × 240 file, including decoder setup and
drain, the following counts are millions of ARM instructions per run.

| Stream | Before | After |
|---|---:|---:|
| MVI | 108.34 | 102.16 |
| FLV | 72.05 | 68.29 |
| Aloe Vera | 26.39 | 26.05 |
| Moscow | 24.94 | 24.81 |
| Baseline control (x264, testsrc2, 25 frames/s) | 27.78 | 27.36 |

The standalone test used the ARM build of FFmpeg at `-Os` with GCC 14.2, newlib,
one thread and `AV_CODEC_FLAG2_FAST`. It fed Annex B packets directly to the decoder
and counted `qemu-arm -cpu arm926 -d in_asm,exec,nochain` with
`test/arm/audio/icount.py`. This excludes demuxing, audio, display and SD reads.
The 5–6 % saving on the two busiest samples measures decoder work only. Physical
frame rate still needs checking. SHA-256 of the visible YUV planes matched before
and after for each file in each mode (full, skipping non-reference frames, and
also skipping the loop filter), over the first 55 packets per file and 50 for the
control, 638 output pictures across the 15 runs.

**Turning a 320 × 240 frame on EL71.** In a physical RAM-boot run with YUV off,
`video_conv` averaged 144.75 ms per 240 × 320 picture over 103 pictures (448 per
thousand of elapsed time). That timer includes preemption. The earlier scaler read
one column of the picture at a time. Each column touched 240 luma rows and 120
rows of each chroma plane, about 15 KiB of source cache lines at 32 bytes each
before the maps and conversion tables. This makes the turn sensitive to cache
misses. The run had no cache counters.

For a counter-clockwise turn at native size with even dimensions and 4:2:0 chroma,
the scaler now processes 16 output columns at a time, touching only 16 luma and
8 + 8 chroma rows in a strip. Each 2 × 2 block shares one chroma lookup. The RGB565
path needs word-aligned output and an even stride in pixels. Other layouts keep
the mapped loop. No extra frame buffer is needed.

| One frame, ARM926 instructions | Before | After |
|---|---:|---:|
| RGB565 conversion and turn | 2.86 M | 1.70 M |
| VUY packing and turn | 0.93 M | 0.47 M |

These are counts inside the scaler for a video-level planar frame with Y and
chroma strides of 384 and 192 bytes and output stride 240 pixels. GCC 14.2 used
`-O2 -marm -mcpu=arm926ej-s -ffunction-sections -fdata-sections`, measured with
`qemu-arm -cpu arm926 -d in_asm,exec,nochain` after mapping. These counts exclude
cache stalls, interrupts and display transfers. Physical timing after the change
remains to be measured. `video.vuy` compares the rotated output to unturned RGB
and the original YUV planes, including partial strips, negative input strides,
padding, both RGB ranges and the RGB alignment fallbacks.

**In the emulator** with `--icount shift=3,sleep=off` (one instruction every 8 ns, 125 M a
second, close to the phone's budget; the emulator's timing is not the phone's, so compare the
before and after rather than the absolute numbers), `test/emu/video_test.py --files`, 20 s of
each of the owner's files:

| Owner's file | Before (EL71, main's image) | After, EL71 | After, S75 |
|---|---|---|---|
| 3GP, MPEG-4 SP 176 x 144 6 frames/s + AMR-NB, not interleaved | stuck at 0:00, nothing shown | every frame (6.0/s), sound | every frame (6.0/s), sound |
| MKV, H.264 320 x 240 + Opus (Aloe Vera) | the player didn't answer for 15 s | 11.0 shown/s of 17.3 decoded, sound | 14.1 of 17.3, sound |
| MKV, H.264 320 x 240, 5.1 + stereo AAC, second H.264 (Moscow) | 14.6 shown/s, silent | 12.9 of 14.7, sound (the stereo track) | 18.3 of 18.4, sound |
| MKV, H.264 High 320 x 240 + FLAC (MVI) | 0.7 shown/s, silent | 3.3 of 11.1, sound | 3.3 of 11.9, sound |
| FLV, H.264 High 320 x 240 30 frames/s + AAC | 1.2 shown/s, sound | 3.4 of 15.5, sound | 4.4 of 16.6, sound |
| MP4, HEVC 320 x 240 59 frames/s + AAC | refused, no decoder | 2.0 of 5.7, sound | 2.0 of 5.4, sound |
| MOV, MPEG-4 640 x 480 30 frames/s 4 Mbit/s + µ-law | 3 frames, the position 3.5 s in 16 s | 1.5 of 4.8, sound, in real time | 1.9 of 5.3, sound, in real time |
| MKV, H.264 1920 x 1080 (MVI) | refused at once, *Video too large* | the same | the same |

"Decoded" is the frames shown plus those decoded too late to show; the other dropped frames were
skipped undecoded. Pictures appear 1-3 s after the open.

**Round 3, calibrated to the phone.** The emulator with `PMB887X_MEMORY_TIMING=1` (NOR and
SDRAM wait states fitted to the phone) runs the stock firmware's Java benchmark at 2223, the
owner's S75 at 2500 with Jazelle ([hw/stock-java.md](hw/stock-java.md) fact 11): taken as
the phone's speed, at most about 10 % slow for C code. It decodes the owner's files 0.85-1.4
times as fast as `--icount shift=3` above, so round 2's table was about right; it was the
phone's "really laggy" already. The CPU is at 208 MHz while a video plays (`fw89 cpu-info`:
`request video=208`, `cpu_mhz=208`). On the EL71 RAM boot (`third_party/bsp/boot.sh`, as the
owner's), 8-10 s of each file, after the round-3 changes:

| Owner's file | On the phone, round 2 (owner) | EL71 RAM boot, memory timing |
|---|---|---|
| 3GP, MPEG-4 SP 176 x 144 6 frames/s + AMR-NB (Prostokvashino) | plays well | every frame (5.5-5.9/s), sound |
| FLV, H.264 High 320 x 240 30 frames/s + AAC | crashed the phone | 8.4-9.0 shown/s of 16.4 decoded, sound |
| MP4, HEVC 320 x 240 59 frames/s + AAC | *Video too large* | 3.3 of 11.3 on a fresh start; *Video too large* after another video (155 KB short) |
| MKV, H.264 High 320 x 240 25 frames/s + FLAC (MVI) | laggy | 6.7 of 13.6, sound (3.4 shown before the 100 ms rule) |
| MKV, H.264 320 x 240 25 frames/s + Opus (Aloe Vera) | laggy | 14.7-15.6 of the same, sound |
| MKV, H.264 320 x 240 25 frames/s + AAC (Moscow) | laggy | 15.1 of 15.3, sound |
| MOV, MPEG-4 SP 640 x 480 30 frames/s 4 Mbit/s + µ-law | laggy | 1.9 of 6.7 (at half size), sound |
| MKV, H.264 High 1920 x 1080 | *Video too large* | the same (86 MB) |

What each change did there (the same 8 s runs; the runs vary by about 10 %):

| Change | Effect |
|---|---|
| The scaler two pixels at a step, one 32-bit store | none measurable (vscale_run was 5.5-6 % of the time in a PC-sampling profile) |
| The engine's frame straight into the player's image (one copy of the picture less) | none measurable in speed; the 3GP opens after another video (refused before) |
| A late frame every 100 ms instead of 250 with long GOPs | MVI 3.4 → 6.7 shown/s at the same 13.6 decoded; FLV and MOV unchanged (Aloe Vera and Moscow show what they decode: the rule doesn't touch them) |
| FLV patch 0007, the probe, HEVC's DPB | the FLV and the HEVC MP4 open (refused before on the RAM boot) |

Where the time goes (PC sampling through the emulator's monitor, EL71 RAM boot): the MVI file
spends 12 % in H.264's CABAC (the largest single function), 8-9 % writing PCM to the DSP's
shared memory (`hal_dsp_shared_write`, 16-bit writes; audiod always sends 48 kHz stereo), 6 %
in the scaler, 5 % in `memcpy`, 4 % in FLAC; the Opus MKV 29 % in libopus. Telephony's layer 1
takes about 4 % and interrupts 3-4 % while camping. Not changed here: audiod and the DSP path
are another part's, and libopus at a lower rate would still synthesise CELT at 48 kHz.

**Flash boots: the hot code in SDRAM (D83).** Round 3 measured flash boots 4-5 times slower
than the RAM boot, in media seconds per host second. Measured by the phone's clock
(`video_test.py --files` prints `<ms> ms by the phone, cpu <n>%`, from `fw89 cpu-info`), the
gap doesn't reproduce: on one host the position per host second varied 3.5 times between runs
of one image. The EL71 RAM boot plays MVI at 6.5 shown/s and Aloe Vera at 3.2 in memory timing,
and the flash boot at 5.8 and 2.8. Round 3's 15 shown/s for Aloe Vera on the RAM boot matches
the flash image without memory timing (14.1), so that run probably had it off. The model charges a NOR
line about 1.3 times an SDRAM line at 208/104 MHz (`hw/arm/pmb887x/board/timings/memory.c`):
from either, a decoder much larger than the 16 KiB I-cache misses at nearly the same cost.

Flash images now copy the hot code to SDRAM at boot (`.sdram_text` in `ld.script`: FFmpeg's
H.264, HEVC, MPEG-4/H.263 and FLAC cores, the engine, audiod and its codecs, the Java
interpreter's loop and javad, the DSP PCM path, IRQ entry, `memcpy`): 970 KiB, 77 % of a
video's PC samples then run from it. Debug flash images, memory timing, 25 s of each of the
owner's files, `media ms / phone ms, shown/s, decoded/s`:

| Owner's file | EL71 before | EL71 after | S75 before | S75 after |
|---|---|---|---|---|
| MKV, H.264 High + FLAC (MVI) | 11120/25555, 5.8, 5.8 | 11600/25526, 6.1, 6.2 | 11120/23738, 5.8, 5.9 | 12080/25414, 6.3, 6.4 |
| MKV, H.264 + Opus (Aloe Vera) | 20480/25522, 2.8, 3.0 | 20440/24826, 3.1, 3.4 | 23720/25876, 2.6, 3.3 | 23720/25606, 3.0, 3.8 |
| FLV, H.264 High 30 frames/s + AAC | 10767/25422, 8.9, 9.0 | 11133/25756, 9.3, 9.3 | 11367/25468, 9.2, 9.5 | 11667/25003, 9.5, 9.8 |
| 3GP, MPEG-4 SP + AMR-NB (CPU load) | every frame, 79 % | every frame, 76 % | every frame, 68 % | every frame, 65 % |
| MP4, HEVC 59 frames/s + AAC | 1.8, 2.2 | 2.1, 2.4 | 2.0, 2.4 | 2.6, 2.8 |
| MOV, MPEG-4 640 x 480 + µ-law | 0.5, 1.6 | 0.2, 1.9 | 0.3, 1.9 | 0.3, 3.5 |

The EL71 RAM boot, for comparison: MVI 12480/25302, 6.5, 6.6; Aloe Vera 23720/25529, 3.2,
3.5 (the other four are *Video too large* in its 6 MB). So the move gains 5-15 % in the model,
about what the RAM boot has over the old flash image. Whether the phone's NOR costs more than
the model's fit (a burst-mode or wait-state difference) can only be told on a phone: MVI or
Aloe Vera shown/s on a flash boot, before and after.

**Re-encoding** (the MVI file's first 30 s, 320 x 240, AAC 96 kbit/s, EL71 RAM boot, memory
timing):

| Encoding | Shown/s | Decoded/s |
|---|---:|---:|
| As the owner's (H.264 High, 25 frames/s, CABAC, long GOP) | 6.7 | 13.6 |
| MPEG-4 Part 2 Simple (`-c:v mpeg4 -q:v 4 -bf 0`), 25 frames/s | 17.1 | 25.2 |
| H.264 Baseline (`-profile:v baseline -crf 23`), 25 frames/s | 9.9 | 25.1 |
| the same with `-tune fastdecode` | 11.0 | 26.5 |
| H.264 Baseline, 15 frames/s | 12.5 of 15 | 15.2 |

For these phones: MPEG-4 Part 2 (Xvid or DivX style, no B-frames) at 320 x 240 or less, or
H.264 Baseline at 15 frames/s; a key frame every 1-2 s (`-g 25`) so that a decoder behind
the sound can catch up; AAC or MP3 sound (audiod's decoders, the cheapest). 640 x 480 and HEVC
are slide shows.

**What to expect** on the phone, both boards (the S75's smaller screen helps only MPEG-4, H.263
and MJPEG, which decode at a reduced size):

| Video | Plays |
|---|---|
| 176 x 144 phone video (3GP: MPEG-4, H.263; AMR or AAC) | every frame |
| 320 x 240 MPEG-4 / Xvid / DivX, H.263, 25 frames/s | smooth (busy scenes with B-frames: about 20) |
| 320 x 240 H.264 Baseline or Main, calm (films, concerts) | 12-20 frames/s, the sound whole |
| 320 x 240 H.264 High, busy or 30 frames/s with 10 s between key frames (camera, YouTube re-encodes) | Round 3 measured 7–9 frames/s behind the sound. [H.264 pacing](#h264-pacing) now holds the last timely picture if the decoder cannot catch up. |
| 320 x 240 HEVC | about 3 frames a second at 60 frames/s, a little better at 25; the sound whole; on a 6 MB RAM boot only as the first video |
| 640 x 480 MPEG-4 at 30 frames/s, 4 Mbit/s (camera MOV) | 2 frames a second, the sound whole |
| 480 x 360 and up, H.264 or VP8 | a slide show, the sound whole |
| Larger than the memory allows (1080p H.264) | refused at once: *Video too large* |
| Sound in any of the codecs above | in sync; 5.1 mixed to stereo; MP2, DTS, E-AC-3, WMA: silent with a toast |

### Native 25 fps on EL71

For higher picture quality use the [H.263+ preset](#full-resolution-on-el71).
The earlier tests below used 16-bit Microsoft Video 1 in Matroska with mono AAC.
Open the MKV in Files and
press `#` while playing. Leave the technical overlay (`*`) off for maximum speed.
The picture fits upright for portrait and turns counter-clockwise for landscape.
A 16:9 source fills 320 × 180, leaving black bars. For a 4:3 source change the
scale below to 320:240, or to 240:320 for a 3:4 portrait source. Both dimensions
must be multiples of four. The example converts up to 30 minutes.

```sh
ffmpeg -n -i input.mp4 -t 1800 -map 0:v:0 -map '0:a:0?' \
  -vf 'fps=25,scale=320:180:flags=lanczos,setsar=1,format=rgb555le' \
  -c:v msvideo1 -threads:v 1 -g 25 -c:a aac -ac 1 -ar 32000 -b:a 48k output.mkv
```

This codec represents each 4 × 4 block with at most eight colours and can reuse
unchanged blocks. Expect visible colour steps and block edges in fine detail.
The eight-second samples below use roughly 75–303 kB/s including sound, or
135–545 MB for 30 minutes if the same rates hold. Files with more detail may
need much more card bandwidth and space.

Measured on the EL71 debug flash in the emulator with memory timing on,
208 MHz, no SIM and the stereo headset. Each run used a separate card directory.
The player opened a paused clip, began playing, then entered full screen.
Counts come from `fw89 gfx-stats` after controls hid. Drops include startup.
These short tests need repeating on a physical phone.

| Source | Screen | Direct transfers / guest time | Dropped | CPU busy |
|---|---|---:|---:|---:|
| Camera crop 240 × 320 | 240 × 320 | 108 / 4.292 s | 0 | 82% |
| Camera crop 320 × 240 | 240 × 320 | 108 / 4.293 s | 0 | 80% |
| Second camera 320 × 240 | 240 × 320 | 108 / 4.293 s | 0 | 77% |
| Concert 320 × 180 | 180 × 320 | 107 / 4.292 s | 0 | 79% |
| Film 320 × 240 | 240 × 320 | 107 / 4.292 s | 0 | 78% |

Two 30-second tests of a concert crop in both native orientations finished
with all 750 distinct frames shown and no engine drops. Starting playback with
the controls already visible in full screen cost six early drops on the second
camera clip. Pressing `#` during playback hid the controls immediately.
With a virtual SIM, a 60-second 320 × 180 concert trial sent 1,426 frames to
the panel in a 57.138 s window at 96% CPU, with no engine drops. The UI uses
the newest available frame, so a tight CPU budget can cost display updates
even if the engine reports no dropped pictures.

FFmpeg decodes to RGB555. The scaler expands green to six bits and discards the
high flag bit. At native size it converts pairs together, transposing two rows
at a time for a quarter turn. For aligned native widths divisible by
24, the ARM926 expands twelve pairs per loop. At native size up to
320 pixels on each axis, two change maps let the player update just the
blocks that changed since the destination buffer was last used. Dense
pictures, a missing map or a break in the sequence use a full conversion.
With the same display checks as the EL71 direct
VUY path, the engine lends the converted frame to the panel until the transfer
finishes. If a popup or animation covers the image, or the controls are visible,
the normal UI draws a copy. The direct gate is on by default on EL71 and off
on S75 and S68. The 8-bit paletted form of Microsoft Video 1 is unsupported.

### Smaller files at 25 frames/s in landscape

The 2× nearest-neighbour map repeats each source pixel in a 2 × 2 square, including
when turned. The scaler now converts that pixel once and stores the four copies.
It uses the same source map, with no extra frame buffer. RGB565 needs an even
destination stride and word-aligned output. Other RGB layouts use the general
loop. The VUY path works with padded rows too.

| Source → rotated display | VUY before → after | RGB565 before → after |
|---|---:|---:|
| 160 × 90 → 180 × 320 | 755,258 → 263,271 | 2,209,388 → 710,381 |
| 160 × 120 → 240 × 320 | 1,004,858 → 349,671 | 2,938,988 → 945,581 |

ARM926 guest instructions per frame with the same compiler flags and QEMU trace
method as the native-size turn above. Input was tightly packed 4:2:0 with zeroed
planes. The count subtracts a control run which maps the frame and skips the
conversion. Cache stalls, decoding and screen transfer are outside these counts.
The VUY cost for a native 320 × 180 turn changed by one instruction.
`video.vuy` checks both 2× outputs against the original planes and plain RGB,
including negative input strides, padding and misaligned RGB output.

For a 16:9 source with sound, try Motion JPEG in Matroska with limited-range
4:2:0 and mono AAC. Use `#` to turn the picture in FW89.

```sh
size=160:90  # EL71, or 176:99 for S75
ffmpeg -i input.mp4 -map 0:v:0 -map 0:a:0 \
  -vf "fps=25,scale=${size}:flags=lanczos,setsar=1,format=yuv420p" \
  -c:v mjpeg -threads:v 1 -strict:v unofficial -q:v 9 \
  -c:a aac -ac 1 -ar 32000 -b:a 48k output.mkv
```

For 4:3 input use `160:120` on EL71 or `176:132` on S75. These sizes assume
the specified display aspect. JPEG supports 176 × 99 here, even with 4:2:0.
The FFmpeg compliance option allows limited-range MJPEG. Full-range output
can force an RGB conversion on EL71. Quality 5 gives a larger, sharper file.

A moving 25 fps camera clip was scaled to each size, centre cropped for 4:3
and encoded with the same mono AAC-LC track. Debug flash, no SIM, 208 MHz,
`PMB887X_MEMORY_TIMING=1`, EL71 with headset and S75 speaker. The measurement
covers about four seconds after the controls disappeared. The table gives
pictures shown per media second, additional drops and busy CPU for Q9.

| Board | Source | Before (932c6b3c) | With 2× scaler |
|---|---|---|---|
| EL71 | 160 × 90 | 25.0, 0, 94% | 25.0, 0, 72% |
| EL71 | 160 × 120 | 24.4, 2, 100% | 25.0, 0, 75% |
| S75 | 176 × 99 | 25.0, 0, 80% | native size |
| S75 | 176 × 132 | 25.0, 0, 82% | native size |

EL71 also held 25 at 192 × 108 Q9 once the controls hid, with 97% CPU busy.
192 × 144 dropped 17 frames in 4.48 s. At 320 × 180 and 320 × 240 none of
MPEG-4 Simple, H.263+, MPEG-1, H.264 Constrained Baseline or MJPEG kept up.
The EL71 uses RGB when drawing controls over the picture. In the two improved
Q9 runs it had already dropped 32 and 39 frames respectively before the steady
window. S75 dropped none in those no-SIM runs. Radio activity, overlays and
scene complexity can all change the result. These are short emulator samples.
Physical-phone playback needs verification.

## Size

Linked into the EL71 debug image (`-Os` for FFmpeg, `-O2` for its HEVC files, the engine and
libopus):

| Part | Flash | Static RAM |
|---|---:|---:|
| FFmpeg (libavformat, libavcodec, libavutil; patches 0001-0007) | 1,794 KB | 797 KB |
| libopus decoder (fixed point) | 106 KB | 0 |
| services/video (engine, sound decoders' glue, scaler) | 31 KB | 11 KB |
| apps/video and the SDK's video.c | 7 KB | 0 |

Round 2 (2026-12-11) added 780 KB of flash and 114 KB of static RAM: the EL71's image went from
about 45.4 % of its firmware region to 50.4 %, the S75's from about 35.9 % to 40.9 %. What each
part costs (flash, from the link map; FFmpeg's shared code is counted once, with the part
listed first):

| Part | Flash | Note |
|---|---:|---|
| HEVC decoder (8-bit, `-O2`) | 212 KB | 147 KB at `-Os`, 20 % slower |
| Opus (libopus) | 106 KB | FFmpeg's float decoder: 151 KB with libswresample |
| Transforms for AAC and AC-3 (`tx`, int32, up to 8192 points: patch 0006) | 58 KB | unpatched: 1.2 MB more static RAM |
| TS, MPEG-PS and Ogg demuxers, the elementary-stream probes and parsers | 46 KB | |
| Theora | 35 KB | |
| AC-3 (`ac3_fixed`) | 25 KB | |
| MPEG-1/2 video | 24 KB | |
| FLAC | 18 KB | |
| Vorbis | 0 | Tremor is audiod's already |

Left out for their cost: MP2 (35 KB and 230 KB of Layer I-III tables, for MPEG-1 and DVB
files), FFmpeg's float Opus, Vorbis and AAC decoders (no FPU: 105-218 M instructions per second
of sound), and FFmpeg without `CONFIG_SMALL` or at `-O2` throughout (+455 KB to +1.2 MB for 1-3 %
on H.264 and MPEG-4). The static RAM is FFmpeg's VLC tables, filled the first time each decoder
opens. While a video plays the heap holds the decoder (its pictures and tables: for 320 x 240
H.264 Baseline about 1 MB), the read-ahead (384 KB to 1.5 MB, by the bit rate), the file
windows (128 KB) and the views; "Memory" above.

## Tests

- **ARM simple IDCT** (`ctest -R video.arm_simple_idct`) checks the ARM926
  transform and both pixel output modes against a fixed-point cosine matrix.
  See [H.263 transform measurements](spikes/2026-12-20-h263.md#armv5te-inverse-transform-follow-up).
- **Host** (`ctest video.engine`, test/host/video/test_video.py; ASan, and UBSan for FW89's
  code): 25 pairs of containers and codecs decoded frame by frame against the system's ffmpeg
  (mean difference under 1, the RGB565 rounding), scaled and turned views, Info, *Video too
  large*, files that aren't video, A/V sync within 100 ms for each sound codec through audiod's
  service with a real-time output, frames dropped under a slowed decoder while the sound stays
  whole, seek, pause, another app taking the sound, files cut short, and a fuzz of each
  demuxer (`FW89_VIDEO_FUZZ=300` for 300 mutations each). Round 2: HEVC, TS, MPEG-PS with
  MPEG-2 and AC-3, Ogg Theora; A/V sync for the engine's own sound decoders (Opus in stereo
  and 5.1, FLAC, Vorbis, 5.1 AAC (since 2026-12-14: silent) and AC-3); a 5.1 track before a stereo one with a second
  video stream and a cover (the stereo one plays, the first video shows); MP2 playing silent
  on the system clock; 10-bit HEVC refused; a 10 s GOP under a slowed decoder still showing a
  picture at least every 1.1 s when skipping non-references is sufficient. The QVGA pacing
  tests check audio-relative presentation times, zero underruns and restart with and without
  reordered frames at key intervals of 400 ms, 1 s and 3 s.
- **Host memory** (`ctest video.memory`, test/host/video/test_memory.py): the SPS reader
  against ffmpeg's `trace_headers` on x264's streams (avcC and Annex B), hand-made SPSs
  (scaling lists, emulation prevention, a cut VUI, values FFmpeg refuses, which fall back to
  10 pictures), the engine on a broken avcC and on AVI's in-band SPS; and the estimate against
  the decoder's real peak heap for the clip matrix above plus HEVC (x265's defaults, and 5
  references with B-frames), MPEG-2 and Theora (`vidtool mem`), the table written to
  `build/host/video-work/video/memory.txt`. Round 3: HEVC's DPB read from the SPS in the
  hvcC (x265 with 1 and 5 references) against `trace_headers`.
- **Host UI** (`ctest ui.video.<board>`, test/ui/video.walk): the screens on both boards, on
  clips made by test/ui/videos/make.py.
- **Emulator** (`test/emu/video_test.py`, check.sh's `video` row, EL71 and S75): A/V offset,
  the sound in the WAV capture at its rate, pause, seek, the end, frames dropped on a heavy
  clip while its tone plays without a gap, 640 x 480 and 1024 x 576 H.264 Baseline clips
  opening and playing (the earlier estimate refused the first with the S75's 7.6 MB, the
  second with the emulator's 12.4-12.6 MB), and a 1920 x 1080 one refused (*Video too
  large*). Round 2 (`--only codecs`): an Opus MKV, a 5.1 + stereo AAC MKV with a second video,
  an FLV with H.264 High and AAC and an HEVC MP4 play with their 440 Hz tone in the capture,
  an MP2 MKV plays without sound ("sound 0"), and in full screen the time is hidden, shown
  after a seek and hidden 2 s later. Round 3: `orient` (a clip white at the top, black at the
  bottom, turned: white on the screen's left, counter-clockwise as the stock player);
  `stack` and `deep` (open FLVs with AMF nested 40 deep and 60,000 key frames in their index,
  and an MP4 with boxes nested 40 deep, test/emu/video_craft.py: the FLVs play, the MP4 is
  refused, the video thread's stack stays under 56 KB of 64 KB and the UI thread's under
  12 KB of 16 KB; `fw89 stack all`). `--files DIR [--seconds N] [--icount]` plays each file of
  a folder (never committed) and prints a line for it: how the owner's files were checked.
- **CPU:** `ctest platform.cpu` (`test_cpu.c`): the video client's name; it is an ordinary
  idle-level request.

### Stereo AAC through the video feed

With a debug image and the fullflash variable for the board set, run

```sh
PMB887X_MEMORY_TIMING=1 python3 test/emu/video_test.py --board el71 --no-build --only aac
PMB887X_MEMORY_TIMING=1 python3 test/emu/video_test.py --board s75 --no-build --only aac
```

This separate check plays ten seconds of MPEG-4 with a 44.1 kHz stereo
AAC track. It requires no command
errors, visible pictures and both tones without a missing 20 ms window
between onset and fade-out. EL71 uses 440 Hz on the left and 880 Hz on
the right. The S75 speaker mixes them and its startup fade shortens the
measured tone. This complements the standalone decoder's PCM hashes.
The separate `--only drops` test also checks the mono tone during H.264
overload.

## Not done

- An icon of its own: videos use the Play icon in Files.
- MP2, E-AC-3, DTS, TrueHD, WMA and ALAC sound (played silent, "No sound: <codec>"); VP9, AV1
  and WMV pictures (*This video's picture format isn't supported*).
- ARMv5TE assembly beyond FFmpeg's own (its ARMv5TE simple IDCT, MPEG dequantisation and prefetch are in);
  internal SRAM or TCM for hot code (SDRAM holds it on flash boots, D83): the 96 KB SRAM holds NuttX's page tables and `.ramfunc`
  (flash programming), and the TCMs are 8 KB each, too small for a decoder's inner loops.
