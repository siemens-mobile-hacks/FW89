# Video recording

How the Camera records video: the formats, how pictures and sound are timed and written, what a
power cut leaves, measured rates and how to test. The camera itself is in [camera.md](camera.md);
only the EL71 and E71 can record.

The SDK's `fw89_camera_record_*` (`sdk/src/camera.c`, `fw89/system/camera.h`) runs in the Camera's
worker thread. It takes pictures from the camera session and sound from audiod's capture, and
`enc_rec` (`services/encode/src/rec.c`) times, encodes and muxes them.

## Formats

Camera → Video settings → Video format:

| | MPEG-4 (MP4), the default | Motion JPEG (AVI) |
|---|---|---|
| Picture | MPEG-4 Part 2 Simple Profile, level 3 | baseline JPEG 4:2:0, quality 80 |
| Sound | AAC-LC, mono, 16 kHz, 64 kbit/s | IMA ADPCM, mono, 16 kHz, 65 kbit/s |
| Frame rate | variable: each picture has its own duration | constant 15 fps, with empty chunks that repeat a picture |
| 6 s in the emulator, 176 × 144; 320 × 240 | 87 KB; 105 KB | 299 KB; 200 KB (fewer pictures) |
| For | small files, players on phones and computers | programs that need every frame to be a picture |

**Sizes** (Video settings → Video size): 176 × 144 (default) or 320 × 240. The camera always delivers
320 × 240. The small size is its centre 293 × 240, scaled 3/5 by nearest neighbour. Zoom and exposure
([camera.md](camera.md#zoom-exposure-and-flash)) are as the viewfinder has them when the recording
starts, and don't change during it.

**Rate:** at most 15 fps (`FW89_RECORD_FPS`), on a fixed schedule of slots. A phone that can't keep
up records fewer pictures; each carries its capture time, so playback speed is right.

**Sound** is recorded at 16 kHz, the most the microphone's converter gives
([audiod.md](audiod.md#capture)). At 64 kbit/s the AAC encoder keeps the whole 8 kHz band 16 dB above
its own noise (10 dB at 32 kbit/s, 7 dB at 24) and takes no more CPU than at the lower rates; at 96
it takes more.

**Why these codecs.** MPEG-4 Part 2 is the fastest inter-frame codec found for this ARM.
PacketVideo's H.264 encoder makes 14 to 19 % smaller files but takes 2.6 to 2.9 times as long per
picture, minih264e about 3 times and VP8 3.3 to 3.7 times. The stock records with the same
PacketVideo encoder, as H.263 with AMR in 3GP ([hw/camera-stock.md](hw/camera-stock.md)). AMR and
uncompressed sound were ruled out by the owner. `tools/video/reccodecs/run.sh` repeats the
comparison.

## Encoding

- **MPEG-4** (`services/encode/src/m4v.c`) drives PacketVideo's encoder
  (`third_party/codecs/pvm4venc`, Apache-2.0): a constant quantiser (8 at 176 × 144, 6 at
  320 × 240), half-pel search, AC prediction, one motion vector a macroblock, no resync markers, no
  scene detection, no frame skipping. It needs 216 or 496 KB of work memory, all taken when it
  starts. What every macroblock works in (7.6 KB) goes to the CPU's fast memory
  (`platform/fastmem.h`) unless a video player has it; `record: encoder data in fast memory` in the
  log says so. In a model of the phone's CPU
  ([hardware-profiling.md](hardware-profiling.md#what-memory-costs)) a 320 × 240 picture then takes
  about 40 ms to code, 50 without the fast memory and 61 with PacketVideo's own way of storing the
  picture. The emulator models neither the cache nor the fast memory and shows the opposite, about
  10 % fewer pictures; a phone's log has to decide.
- When a picture doesn't fit its buffer it is coded again at a higher quantiser, as a key frame,
  because the encoder's reference may hold the failed picture. A JPEG that doesn't fit is coded
  again at half the quality, down to 10.
- Sound comes from audiod's capture ([audiod.md](audiod.md), "Capture") in 20 ms blocks and is
  aligned by capture times. AAC's delay (1,760 samples) is trimmed. A lost block becomes silence, an
  overlap is cut, so sound stays within 10 ms of its place.
- Capture has the audio path to itself: playback stops and is refused meanwhile. If the microphone
  is busy, or the AAC encoder's package (`codecs`) isn't installed, the video is recorded without
  sound and the screen says so. If it fails during the
  recording, the pictures go on, the screen says so from then on, and the file keeps the sound up to
  there.
- `services/encode` is compiled as ARM code. minih264e stays in it, unused by the recorder.

## The camera while recording

The camera interface runs continuously into three DMA buffers (`siecamera_stream_*`), and its frame
interrupt marks the newest. Coding works on one buffer while the camera writes the next. Without the
interrupt the recorder falls back to single frames. The Camera shows every picture, every 2nd (the
default), 4th or 8th while it records, as Video settings → Video preview says. Drawing one takes time
from the coding, so on a slow phone fewer previews give the video more pictures a second.

**Memory while recording:** the encoder's work memory, a 128 KB fragment buffer, 96 KB of sound (3
s) and three camera buffers of 115,200 bytes. AVI takes 35 KB of writer state and a small JPEG
buffer in place of the MPEG-4 encoder's memory.

## Files and power cuts

**MP4** is fragmented: `ftyp` and a `moov` with empty tables come first, then one `moof` + `mdat`
per fragment. A fragment starts at a key frame, every 2 s (`FW89_RECORD_KEY_MS`), and holds at most
64 samples a track. It is built in RAM, written whole and followed by `fsync`. **A power cut or a
full card keeps every complete fragment**, so at most about the last two seconds are lost. Stopping
writes the last fragment; nothing has to be rewritten.

**AVI** uses OpenDML indexes only. Index chunks (1,024 entries, a new segment every 900 frames) are
reserved at full size, and every 2 s the buffer is written, the new index entries and the header's
changed fields are rewritten in place and the file is synced. A file cut anywhere plays to within
about 2 s of the cut (checked with FFmpeg; VLC not checked). After 1,000 MiB the file goes on in a
new RIFF part; at 4,000 MiB, or 4.6 hours of sound (512 index segments), recording ends
(`-EFBIG`). There is no old-style `idx1`, so AVI 1.0 players can't seek.

**Where:** `VID_NNNN.mp4` or `.avi` in `Videos` on the card, `/data/Videos` without a card, or the
folder chosen in the settings, Save location. A chosen folder that is gone falls back to the default
and the screen says so. A recording without a single picture is deleted.

**What ends a recording**, each time with a complete file and the reason on the screen: less than 1
MB free, a battery at 10 % or less while not charging, the card removed, a call (as soon as it rings or is
dialled: the ring starts once the file is complete), and leaving the Camera.

## Measured

**Emulator** (memory timing, `test/emu/camera_record_cam_test.py`):

| | File's fps, EL71; E71 | Recorder busy |
|---|---|---|
| MP4 176 × 144 | 14.2; 14.2 | 69 % |
| MP4 320 × 240 | 6.4; 6.2 | 98 % |
| AVI 176 × 144 | 12.8; 12.6 | 55 % |
| AVI 320 × 240 | 11.3; 11.6 | 94 % |

Recording the sound at 16 kHz and 64 kbit/s instead of 8 kHz and 16 kbit/s takes 11 % of the frame
rate from MP4 at 320 × 240, whose coding fills the CPU, and up to 4 % from the others.

**Handset** (the owner's EL71, a version from before continuous capture and the faster read-out),
time per picture:

| | 176 × 144 | 320 × 240 |
|---|---:|---:|
| MP4 | 173 ms | 262 ms |
| AVI | 162 ms | 236 ms |

The current version hasn't been measured on a phone. Estimates from the emulator, at 3 to 4 times
slower:

| | 176 × 144 | 320 × 240 |
|---|---|---|
| MP4 | 5.2 to 7.6 fps | 1.5 to 2.1 fps |
| AVI | 5.5 to 7.6 fps | 2.5 to 3.7 fps |

## Tests and console commands

Debug images:

- `fw89 camera-record SECONDS [SIZE] [test|camera] [PREVIEW] [mp4|avi]` records from the camera or
  from a test pattern; PREVIEW is the number of pictures between two previews (0, the default:
  none).
- `fw89 camera-bench [SECTION…]` times the encoders; sections `still`, `video176`, `video320`,
  `audio`, `cif`.
- At the end the recorder prints totals (`record: mp4 176x144, … pictures`) and `record: per picture
  X ms: capture …, convert …, encode …, write …, sound …, preview …, pacing …`. `silence` counts
  samples filled in for lost sound, `cut` samples trimmed, at the start for instance.

Emulator: `test/emu/camera_record_test.py` (test pattern and tone; the player then plays the file),
`camera_record_cam_test.py` (the modelled camera), `camera_bench_test.py`, `mic_test.py`. The
emulated microphone falls behind on a busy host
([emu-gaps](emu-gaps/2026-12-19-mic-clock-under-load.md)). Host: `test/host/encode/check_rec.py`
(sound 18 to 20 ms before the picture, within 67 ms; cut files), `check_h264.py`.

## Open

- Frame rates, the microphone's level and the sound's alignment of the current version on an EL71.
- The CIF's format 4, which the stock records from, is three planes
  ([hw/camera-stock.md](hw/camera-stock.md)); the order of the samples inside them hasn't been
  checked on a phone. FW89's streams refuse it. `fw89 camera-dump 4` writes one raw frame of it.
