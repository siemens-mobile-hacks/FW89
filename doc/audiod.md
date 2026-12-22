# audiod, the audio service (T5.2)

`services/audiod/` plays audio. It decodes through T5.1's registry
([audiod-decoders.md](audiod-decoders.md)), reads ahead, resamples, applies EQ and volume, mixes
beeps, routes to the loudspeaker or headset and publishes the playback state on the bus. The
core (`src/player.c`, `cache.c`, `pipeline.c`, `service.c`, `client.c`) is POSIX C over
`lib/bus`, `lib/settings` and the decoders, so the same code runs in the host tests and in the
firmware. `src/out_dsp.c` is the only file that talks to the platform: the DSP PCM path
(`platform/dsp`), the PMIC volume steps and accessory detection.

## Bus API

Endpoint `BUS_EP_AUDIOD`; messages `struct audiod_msg` (`include/audiod/audiod.h`); helpers in
`client.c`. Every request replies with 0 or a negative errno.

| Request | Type | Arguments |
|---|---|---|
| `AUDIOD_REQ_PATH` | 0x0401 | one part of a path (paths are up to 512 bytes, sent in contiguous parts of up to 48 bytes from the same endpoint instance and consumed by `OPEN`) |
| `AUDIOD_REQ_OPEN` | 0x0402 | slot 0 (replace the track) or 1 (the next track, for gapless), play, start ms (slot 0) or expected current track ID (slot 1) |
| `AUDIOD_REQ_PLAY`, `PAUSE`, `STOP` | 0x0403-05 | play after the end of a track starts it again |
| `AUDIOD_REQ_SEEK` | 0x0406 | ms |
| `AUDIOD_REQ_CANCEL_NEXT` | 0x0411 | current track ID in value. Discard its successor, preserving the current audio through its last frame. Ignore obsolete IDs. |
| `AUDIOD_REQ_VOLUME` | 0x0407 | level 0-20, or a step up or down (the volume keys) |
| `AUDIOD_REQ_EQ` | 0x0408 | preset, or `custom` and five gains of ±12 dB |
| `AUDIOD_REQ_BEEP` | 0x0409 | key, confirm, error, warning |
| `AUDIOD_REQ_STATUS` | 0x040A | replies `struct audiod_status` |
| `AUDIOD_REQ_FOCUS` | 0x040B | player, beeps; `AUDIOD_FOCUS_CALL` is reserved for calls |
| `AUDIOD_REQ_OPTIONS` | 0x040C | pause on headset unplug (default on) |
| `AUDIOD_REQ_TONE` | 0x040D | one tone: Hz, ms and a beep's level (`AUDIOD_TONE()`; Java's tones) |
| `AUDIOD_REQ_MIDI` | 0x040E | SMF bytes in the sender's memory (copied before the reply), plays (-1 for ever), level 0-100, play, start ms: the current track ("MIDI" below; Java's sounds) |
| `AUDIOD_REQ_MIDI_LEVEL` | 0x040F | the current MIDI track's level 0-100 |
| `AUDIOD_REQ_SRT` | 0x0412 | one of the stock's SRT tones (`AUDIOD_SRT()`: its number in the stock's table from 1, the target 1 DSP, 2 DSP and ringer, 3 ringer; 0 stops it), played by `lib/srt` as the stock's player does ([hw/srt.md](hw/srt.md), D105), alone: over the player, the synth or a beep the request is left unanswered until they end, and a beep or a play stops the tone first |
| `AUDIOD_REQ_CAPTURE` | 0x0413 | the microphone into a `struct audiod_capture` (`audiod/capture.h`, by address in `capture.capture`; audiod takes a reference): see "Capture". -EBUSY in a call or during another capture, -ENOTSUP without a microphone path |
| `AUDIOD_REQ_CAPTURE_STOP` | 0x0414 | ends the capture; its reader gets -EPIPE after the blocks still queued |
| `AUDIOD_REQ_FEED` | 0x0410 | a feed (`audiod/feed.h`) in the sender's memory, start ms, play: the current track ("Feeds" below; the video player's sound). The reply carries the state, so the writer learns the feed's track number |

Events on `BUS_TOPIC_PLAYBACK`: `AUDIOD_EVT_STATE` (0x0440: state, position, duration, format,
rate, output, volume, EQ, next track; on every change and once a second while playing),
`AUDIOD_EVT_TRACK` (0x0441: a track starts playing, with its format and rates),
`AUDIOD_EVT_ERROR` (0x0442, error code, stage, source and track number) and
`AUDIOD_EVT_END` (0x0443: end of a track).

The UI still delivers every error as a playback event. Only failure of a file opened
for current playback shows the file warning. A failed preload leaves the current song
playing and mediad can retry the next song at the transition. Video feeds and Java
MIDI data have their own callers. In particular, the video player's `audio_stop`
aborts its feed before requesting stop. A reader that wakes because of the abort
records the cancelled read. In this case audiod skips the resulting decoder I/O
error. A later stop cannot hide an earlier failure. The source travels with each
error even if the UI receives it after playback has stopped.

The debug line `audio: error ... source=... where=... track=...`
omits filenames. Source 1 is the current file (including a MIDI file), 2 a preload,
3 a video feed, 4 in-memory MIDI and 5 audio output. Stage 1 is open, 2 decode,
3 output and 4 read.

Settings (namespace `audio`): volume, EQ preset, custom gains, pause on unplug, and the path and
position of the current track. The position is saved every 30 s while playing, and on open,
pause, stop and a pause on unplug. audiod doesn't reopen the track at boot: the player app (T5.4)
reads `resume_path` and `resume_ms` back and opens it paused at that position if it wants to.

`fw89 audio` (services/init/src/audio_cmd.c) drives all of it from the console: `status`,
`stats [reset]`, `play|open|next PATH [MS]`, `resume` (play), `pause`, `stop`, `seek MS`, `vol N`,
`eq NAME [G1..G5]`, `beep ID`, `unplug-pause 0|1`.

## Feeds

A feed is sound another service writes for audiod to play as its current track: the video
player's (services/video, D77, [video.md](video.md)), which demuxes a file once and must not
open it twice. The least invasive way in was a track whose reader is a byte ring instead of a
file: the decoders, resampler, EQ, volume, focus, routing and output are the same as for a file,
and nothing in them knows the difference.

- **The stream** is framed as the files audiod's decoders already read: ADTS for AAC, MPEG audio
  frames for MP3, `#!AMR\n` or `#!AMR-WB\n` storage frames, and a WAV header and s16 PCM for
  everything the player decodes itself (PCM, ADPCM, and since round 2 Opus, Vorbis, FLAC,
  and AC-3, mixed to stereo). `dec_open_known` opens the decoder by the
  feed's format without probing.
- **The ring** (`src/feed.c`) is filled ahead by the writer; the decoder thread's reads block when
  it is empty. 16 KiB stay behind the furthest read (`AUDIOD_FEED_BACK`) for the decoders'
  look-back; the writer keeps at least 8 KiB queued (`AUDIOD_FEED_LOOKAHEAD`) or ends the feed.
  Reference-counted: the writer and audiod's track each hold one, so either side may let go
  first.
- **Stops:** audiod aborts the feed before it waits for the decoder (a stop, a new track, a
  focus change), so a blocked read returns at once. Another app's track replaces a feed as any
  track; the writer then sees the feed aborted and the video plays on without sound.
- **No seeking inside a feed:** the writer seeks the file and starts a new feed (`SEEK` on a
  feed track is refused); `open_next` for gapless replaces it.
- **The clock:** the writer asks STATUS for its track's position every 200 ms and smooths it
  between the replies.
- **A DSP restart** (D123) while a track starts: the route request times out on the hung DSP and
  the manager restarts it. `out_dsp.c` then starts the output again, once, on the restarted DSP
  (`audiod: output start failed -110, again`). Before this, the player paused the track on the
  output error, and a video went on without its sound to the end of the file (the owner's EL71,
  2026-12-20). `test/emu/video_sound_test.py` (check.sh `video-sound`) plays a recorded AVI
  (IMA ADPCM) stopped mid-way, then an MP4 (AAC), then the MP4 again after `fw89 dsp-hang` with
  GSM off, and checks the 1 kHz tone in the WAV capture of each.
- **With GSM on**, the new track can start before layer 1 finishes restarting. On EL71 at
  `21c8e876` the DSP sometimes stopped consuming PCM during that transition. In one traced
  run it requested 126 blocks after the new start, then left flag 8 set for a second while still
  answering READ_DSP. Layer 1 held neither XRAM nor staging at the hang. Reopening the route
  after requests stopped failed to restore them. Pausing just the buffer command around IDLE
  also failed. The PCM driver now closes the route before the radio worker sends IDLE and
  reopens it immediately afterwards, preserving the queued samples (D123). The
  `video-sound-gsm` test keeps the radio on, checks for both restarts and measures the 1 kHz
  tone in the first and last three seconds of the longer MP4 playback.

## Capture

The microphone, for any client (the Camera's recordings, D140): 16-bit mono PCM at 8 kHz in
blocks of 20 ms (160 samples), each with the time the phone saw it (`CLOCK_MONOTONIC`, µs). The
stock's sound recorder path supplies it: the routing script's request with Format AMR and Action
Record, then the mask ROM's voice memo recorder (VM_CMD), whose 20 ms uplink block the output
thread reads from the DSP on COM flag 0x4000 (`platform/dsp/mic.c`,
[hw/dsp-audio-el71.md](hw/dsp-audio-el71.md) facts 56-58). The recorder's work memory overlaps
FW89's DSP decoders' XRAM, so the capture claims it (`dsp_xram_claim()`).

- **Ring.** The client creates the `struct audiod_capture` with room for as many blocks as it
  wants buffered (the SDK: `buffer_ms`), and reads blocks from it, blocking or not. A reader
  that falls behind loses the newest blocks: they are counted (`audiod_capture_dropped()`) and
  show as a jump in the times, so a recorder fills the gap with silence and stays in sync.
- **Times.** Each block is read some time after it is ready, never before: by a poll's 10 ms
  tick or two, more when the output thread is held up. The ring therefore times a block by its
  place in the stream (the samples put so far, dropped ones too) on a clock set by the least
  lag of the last eight blocks' read times (160 ms). Late reads leave no step in the times; a
  dropped block leaves exactly its length; a block the DSP overwrote before it was read shows as
  a step once the blocks read before the loss have left the window; a microphone whose samples
  come slower than the timer's time shows as steps too (the emulator under host load,
  [emu-gaps/2026-12-19-mic-clock-under-load.md](emu-gaps/2026-12-19-mic-clock-under-load.md)).
  The owner (2026-12-19, D140): "Tolerate" a late read; only a lost block is a gap.
- **Rules.** Capture has the audio path to itself, like a call: the request stops playback,
  and while it runs `PATH`, `OPEN`, `PLAY`, `BEEP`, `TONE`, `MIDI`, `FEED`, `SRT` and another
  `CAPTURE` answer -EBUSY (the PMIC key click still sounds). A connected call ends it: the
  reader gets -EINTR. A DSP restart (D123) or another microphone error ends it with that error.
  `audiod_client_call()` sends a one-use id in place of the capture's address, as for a feed: a
  request that is handled after its client timed out answers -ECANCELED and leaves the playback
  alone, and a timeout after audiod took the capture ends it, which switches the microphone off.
- **Threads.** The output thread runs the capture (it owns the DSP's start and stop): it polls
  the flag every 4 ms, which the 10 ms tick makes every 10-20 ms (see Times); one READ_DSP of a
  block takes under 0.1 ms in the emulator.
- **SDK.** `fw89_audio_capture_start/read/dropped/stop` (fw89/audio.h, sdk/guide.md).
- **Phones.** EL71, E71 and S68 (and the S75's DSP code, whose emulator has no microphone);
  not the S66, whose output has no capture (-ENOTSUP).
- **Test.** `fw89 mic SECONDS` and `test/emu/mic_test.py` (check.sh `mic`): micfeed's 1 kHz
  tone, 500 of 500 blocks in 10 s with no step over 30 ms, 1000 Hz, and a play request refused
  meanwhile; then `fw89 mic 4 stall` (a reader 300 ms behind a 4-block ring) must show its
  dropped blocks as a gap. Host: `test_capture` and `test_capture_timeout`
  in `test/host/audio/test_audiod.c`.

## Threads and buffering

| Thread | Priority (SCHED_FIFO) | Stack | Work |
|---|---:|---:|---|
| output | 180 | 4 KB | takes blocks from the PCM ring, mixes beeps, EQ and gain, `dsp_pcm_write()` |
| reader | 170 | 8 KB | serves the decoder's reads from the block cache, then reads ahead |
| decode | 160 (80) | 16 KB | decoder, resampler; fills the PCM ring |
| service | 150 | 16 KB | the bus, settings, accessory polling; opens and seeks tracks (the decoders' stack) |
| UI | 100 | | |
| bank | 60 | 4 KB | once, at the first MIDI track: looks for the MIDI bank ("MIDI") |

All of them are above the UI, the output highest: the UI can't starve playback, and a slow
decoder can't starve the output while the ring has data. Once the ring holds 300 ms for a file
(`FILL_MS`) or 600 ms for a video feed (`FEED_FILL_MS`), the decoder decodes its chunks at 80,
below the UI and mediad (90) and above Java's VM (50): after a new track or a seek, the rest of the 2 s fill would
otherwise hold back the UI for as long as it takes (0.35-0.55 s in the emulator, about 0.4 s of
ARM time for a 44.1 kHz MP3 on the phone), and the screen showed the new song well after it was
heard. Only the decoding drops: the lock is taken and held at 160, since without priority
inheritance (not configured) the output thread would wait on it behind the UI, and the output
thread raises a chunk still being decoded at 80 as soon as the ring falls under its threshold.
The service thread needs the decoders' stack because `dec_open()` and `dec_seek()` run on it: with 6 KB, opening a Vorbis file
overflowed into the thread's TLS (found in the emulator).

The output still starts at 200 ms. A feed refill can wait behind the video decoder for
hundreds of milliseconds. The overload detector excludes chunks that began as background
feed refills from its busy time. Otherwise preemption alone can force the next urgent
chunk below video priority even with the PCM ring empty. An urgent feed read can also
block on the producer. The reader counts microseconds spent waiting for the next
packet and the detector subtracts that interval. It still charges urgent decoding
and resampling. The reported decode time remains elapsed time, including waits.
The 500 ms load window, 75% threshold and file playback policy are unchanged.
See [video.md](video.md#speed) for the stress test.

The decoder writes a contiguous chunk directly into free stereo ring space.
Only the decoder writes there. The output thread sees the samples once the
decoder reacquires the lock, verifies the track and generation and advances
the write cursor. A chunk crossing the wrap point still uses a scratch buffer.
Native-rate mono expands backwards in place. [Video feeds](video-audio-dsp.md)
can also resample directly into that space using the DSP after initial prefill.

- **Read-ahead:** 32 blocks of 8 KB (256 KB). A read that continues the previous one is
  sequential. The reader then keeps up to 28 blocks ahead of it, so 224 KB of compressed data is
  buffered: 14 s of 128 kbit/s MP3, 5.6 s at 320 kbit/s, about 2 s of 44.1 kHz FLAC and 1.3 s of
  CD WAV. Read-ahead follows the file being decoded; a next track's probe and first frames go
  through the cache when it is opened.
- **PCM ring:** 2 s at 48 kHz (96,000 stereo frames, 384 KB). Playback starts once 200 ms are
  buffered. Marks in the ring carry track boundaries and rate changes to the output side, so a
  gapless change of track switches its play info at the exact frame.
- **Stalls:** read-ahead and ring together ride out much more than 1 s. The host test stalls
  the file reads in real time: 1.2 s gives 0 underruns, and 4 s gives 51 underruns, 354 ms of
  silence. An underrun waits at most half a block for data, then writes silence and counts it.
- **Memory:** about 830 KB of heap while playing: ring 384 KB, cache 256 KB, decoder up to
  136 KB (AAC), stacks 48 KB, resampler and block buffers a few KB.

## Output format, resampling and gapless

The DSP plays at 32, 44.1 or 48 kHz (D22). audiod always plays stereo, at the rate of the
source's family:

| Source | Output |
|---|---|
| 8, 16, 32 kHz | 32 kHz |
| 11.025, 22.05, 44.1, 88.2 kHz | 44.1 kHz |
| 12, 24, 48, 96 kHz | 48 kHz |
| others | the lowest output rate at or above, else 48 kHz |

Same-family rates resample by whole ratios; the output rate changes only between families
(the DSP's graph is restarted). Mono is duplicated to both channels.

**Resampler:** SpeexDSP's fixed-point resampler (BSD, `third_party/codecs/speexdsp`, symbols
prefixed `fw89_`) at quality 4. An own polyphase filter would have been smaller (SpeexDSP is
7.8 KB), but not better or faster, so the brief's first choice stands. Pitch is exact:
host renders are within 0.05 % at every rate, and the emulator measures 1000.00 and 1500.00 Hz
for 22.05 and 48 kHz tones.

A Bluetooth sink can fix the output rate to 48 kHz for a 44.1 kHz track
or the reverse. For these ratios SpeexDSP builds a direct filter table
at track open. The 160 × 64 or 147 × 72 signed 16-bit coefficients take
20,480 or 21,168 bytes per resampler. The direct filter avoids computing
four dot products for each output sample. Other ratios retain the usual
table size selection. The host test checks stereo pitch in both directions.

A track is set up for a rate when it opens. If a sink connected or went away since, the rate is
wrong when the output starts: the player then sets the resampler up again and seeks to the
position it was at (`match_rate()`). A preloaded track is checked when it starts, which costs its
gapless start once. A stream that can't seek goes on from what is decoded next.

For wireless files with at least a second of ring capacity, the player
prefills 500 ms instead of 200 ms, or starts at EOF for shorter files.
This gives the decoder time to reach its background priority before the
Bluetooth worker starts sending. Video feeds keep their existing threshold.

An output write error pauses playback and closes the output. A failed PCM write
can still hold the DSP route, which would make the next start fail with EBUSY.
If the Bluetooth queue times out, discard its unencoded samples before another
track can start. The system log records queued and submitted stereo frames at
timeout and reports a wait of 500 ms for the controller to return ACL credits.

**Gapless:** `open` slot 1 (mediad's "next") opens the next track while the current one plays.
The decoder continues into it without a gap; if the rate changes, the output drains and
restarts at the new rate at the mark. The host test checks that the frames of two 44.1 kHz WAVs
come out back to back, with no sample missing or added.

When the decoder reaches the next file first, audiod keeps the audible file's
decoder in its existing slot until the output reaches the mark. Changing the
queue or repeat mode can then discard the successor's samples at that boundary,
including while paused. The current track keeps its position and remains seekable.
The slot 0 reply includes the opened track's status. Mediad uses that track ID
for preloads and cancellations. Audiod declines a delayed preload with
`-ECANCELED` if the track changed or ended, keeping a new video feed or another
client's song intact. Slot 1 with ID zero retains the unconditional behavior
used by the console.

## Volume

21 levels: 0 is mute, and 1-20 are spread evenly in dB over the span of PMIC steps 2-16
(`audio_route_gain()`: the gain code the stock script writes at each step, 1.5 dB each, D85).
That span is 42 dB on the EL71's and S68's headsets and the S75's and S68's loudspeakers (2.2 dB
per level), 33 dB on the EL71's loudspeaker (3 dB steps up to step 10, 1.5 dB above; 1.7 dB per
level) and 40.5 dB on the S75's headset (1.5 dB for the first two steps, then 3 dB). For each level, audiod picks the quietest step at or above the
target and makes up the rest with a Q15 digital gain (0 to -3 dB). So the curve is even in dB,
and the DSP's input keeps full resolution at the top level. One level serves both outputs, and
each output has its own step table, both from the phone's script.

## EQ

ARM biquads (D11's fallback: the DSP's JTAB EQ isn't confirmed working). Five bands, from the
RBJ cookbook:

| Band | Type | Hz |
|---|---|---|
| 0 | low shelf (slope 1) | 150 |
| 1-3 | peak (Q 0.9) | 400, 1000, 2500 |
| 4 | high shelf (slope 1) | 6000 |

The shelves' corners put half the gain at 150 Hz and 6 kHz, and the full gain (within 0.5 dB)
below 60 Hz and above 12 kHz.

| Preset | dB per band |
|---|---|
| flat | 0 0 0 0 0 |
| bass | 6 2 0 0 0 |
| treble | 0 0 0 2 6 |
| vocal | -2 0 3 2 -1 |
| rock | 4 1 -2 1 4 |
| pop | -1 2 4 2 -1 |
| jazz | 3 1 -1 1 3 |
| classical | 4 3 -1 2 3 |
| custom | user, ±12 |

Coefficients are Q28; samples carry 8 extra bits inside each band and saturate. Bands at 0 dB
are skipped, so flat costs nothing. EQ runs before the volume gain, and boosts can clip a full
scale source (as in most players).

Measured: the host test (`test_audiod_render.py`) checks every preset against flat on noise,
within 1.5 dB of each band's gain and within 1 dB where it is 0. In the emulator, bass raises
40-80 Hz by **+5.86 dB** (preset 6 dB) and 900-1100 Hz by +0.45 dB.

## Beeps and focus

Beeps are generated at the output rate and mixed in at -12 dBFS peak, while the music is ducked
by 12 dB with 5 ms ramps. Key: 1 kHz 25 ms. Confirm: 880 Hz 60 ms, then 1320 Hz 80 ms. Error:
440 Hz 120 ms twice, 60 ms apart. Warning: 660 Hz 150 ms. `AUDIOD_REQ_BEEP`'s value is the beep in bits 0-7 and a
level in bits 8-15: 1-15 (`AUDIOD_BEEP_LEVELS`) lowers the -12 dBFS peak by 2.5 dB per step below
15, 0 (old clients) is the loudest. Settings' key tones (`FW89_SYS_KEY_TONES`) are that level;
the SDK sends no beep at key tones 0. Beeps go through the media volume like the music. A beep
with nothing playing starts the output at its own rate. Focus: the player and beeps always share the output this way; the
`FOCUS` request accepts both and refuses `AUDIOD_FOCUS_CALL` with -ENOTSUP. That slot is for
calls, which will take the output and pause the player.

A tone (`AUDIOD_REQ_TONE`, Java's `playTone` and Nokia's `Sound`) is a beep of one part: a
sine of 1-16383 Hz (below half the output rate) for 1-4095 ms at a beep's level, packed by
`AUDIOD_TONE(freq, ms, level)`. It replaces the beep or tone that plays, so a melody's notes
follow each other.

## Routing

`accessory_detect()` (platform/accessory, from the stock accessory codes in
`doc/hw/accessory.md`) is polled every 250 ms. Two equal readings in a row count. A headset moves
the output to it; anything else moves it to the loudspeaker. Going from the headset to anything
else pauses playback when "pause on unplug" is set, which is the default. The output restarts
with the new route at the next block.

## CPU

ARM926 instruction counts under qemu-arm (`test/arm/audio/dspbench.py`, -O2, ~MHz = Minstr ×
CPI 1.5 as in [audiod-decoders.md](audiod-decoders.md)). Add the decoder's figure from there:

| Source | Output | Resampler Minstr/s | ~MHz | EQ, 5 bands active, + gain Minstr/s | ~MHz |
|---|---|---:|---:|---:|---:|
| 8 kHz mono | 32 kHz | 11.6 | 17 | 3.5 | 5 |
| 16 kHz mono | 32 kHz | 11.7 | 17 | 6.9 | 10 |
| 22.05 kHz mono | 44.1 kHz | 16.1 | 24 | 9.5 | 14 |
| 22.05 kHz stereo | 44.1 kHz | 31.8 | 48 | 9.5 | 14 |
| 32, 44.1, 48 kHz | same | 0 | 0 | 13.8, 19.1, 20.8 | 21, 29, 31 |
| 96 kHz stereo | 48 kHz | 66.2 | 99 | 41.5 | 62 |

(The EQ column is measured on the output side, so for 96 kHz it includes the larger input
chunks' work: read it as an upper bound.)

The usual case, 44.1 kHz MP3 with EQ off, is the decoder alone: about 21 MHz. The heaviest
common case is HE-AAC v2 at 44.1 kHz (56 MHz) plus a 5-band EQ (29 MHz). Resampled stereo is
the expensive part (32 Minstr/s at 22.05 kHz). If it ever matters, quality 3 roughly halves it.
96 kHz sources are beyond the ARM with EQ on.

In the emulator, the service's own counters for the 3-minute VBR MP3 show 46.4 s of decode
thread time for 180 s of audio. That is emulator time with tick resolution, not the phone's.

## MIDI

MIDI files (`.mid`, `.midi`, `.kar`, up to 256 KiB) and MIDI data (`AUDIOD_REQ_MIDI`, Java's
sounds) play the way the stock firmware plays them: the DSP's mask ROM synthesises, from the
stock instrument bank, records the ARM sends every 20 ms (D75;
[hw/dsp-midi.md](hw/dsp-midi.md) has the protocol). There is no PCM, resampler or EQ on this
path.

- **`lib/midi`**: the SMF reader (formats 0 and 1, tracks merged in time order, tempo changes,
  running status; a damaged track ends where the damage starts), the synth's record encoder
  (voices, programs, drums, pitch bend, modulation, sustain, volume and pan, the stock's level
  curve) and `midi_player`, which turns the song into one 256-word frame per 20 ms, with loops,
  seeking and the leading silence skipped. `midi_from_tones` converts MMAPI tone sequences.
- **`platform/dsp/midi.c`** owns the synth: the stock start sequence and output graph of the
  board's DSP personality, the wave download, a ring of four frames answered on the DSP's
  request interrupt, the five voices-off frames and the stock stop at the end. PCM and MIDI
  share the DSP's audio path: one refuses to start (-EBUSY) while the other runs, and the
  player stops one before it starts the other. While layer 1 holds the DSP's XRAM
  (`dsp_xram_claim()`, a call's traffic channel) MIDI doesn't start and a playing track
  pauses (-EBUSY): the synth's buffer wasn't probed during a call.
- **The bank**: the image's own copy, bundled at build time from the owner's fullflash and
  hash-checked there (`tools/embedded_audio.py`, D124), in flash images and RAM payloads alike;
  the phone's flash is not read for it. Nothing looks for it at start: the first MIDI track starts the search on a thread of its own (`audiod-bank`, priority
  60: below the UI and audiod's other threads, above Java's VM) and waits for it, silent, as
  the current track; the request is answered at once, and a WAV or FLAC that was playing stops
  as for any new track. `dsp: MIDI bank at ... in N ms` (or `dsp: no MIDI bank (-2), searched
  in N ms`) logs the search. The result is kept for the session. Without a bank, that first
  track fails with the search (`AUDIOD_EVT_ERROR`, `AUDIOD_AT_OPEN`, -ENOENT, then STOPPED),
  and every later MIDI request fails at once with -ENOENT.
- **The player**: a MIDI track is a track like the others for the bus (state, position,
  duration, `format` `TAGS_FMT_MIDI`, seek, pause, volume steps through the DSP and the PMIC),
  but has no gapless next track (`OPEN` slot 1 answers -ENOTSUP around one). Its level
  (`AUDIOD_REQ_MIDI_LEVEL`) is the synth's master volume, under the media volume. An output
  error pauses the track and is reported `AUDIOD_AT_OUTPUT`.
- **Tags and the library**: `lib/tags` reads a MIDI file's title (the first track's name) and
  duration; mediad lists MIDI files with the music, and Files opens them in the player.
- **Tests**: `test/host/lib/test_midi.c` (the SMF reader, the encoder's records against the
  stock's traced ones, the scheduler, tone sequences), `test_audiod`'s MIDI track over the fake
  output, and `test/emu/midi_test.py` in the emulator (a MIDI file in the player and
  `test/java/midi.jar`, captures checked).

**SGOLD (S65/S66): the 0602's synth with the Siemens bank** (D118). The 0602 DSP has a
wavetable synth of its own, with its own records ([hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md),
"Stock MIDI"). The bank (a 0xD0E-word table and 0x1575 words of waves, the same in every SGOLD
stock) is bundled at build time with the S66's other resources (`tools/sgold/audio.py`, from
`FW89_AUDIO_S66` or `FW89_FULLFLASH_S66`; `tools/re/stock_midi_sgold.py --check` confirms the
bytes across the dumps), in the RAM-boot payload too: nothing is read from the phone's flash
(mediad lists MIDI files on a RAM boot again; FLAC and Ogg stay out). `out_sgold.c` then has the `midi_*` ops: the player plays MIDI as on SGOLD2,
`lib/midi`'s encoder writing the 0602's records (`MIDI_BANK_0602`: 40 voices, the stock's
zone search, pitch and bend arithmetic, no pan), `platform/dsp/sgold_midi.c` the stock's
32 kHz set-up, the wave download, frames on the request interrupt and the five voices-off
frames. The speaker route has no volume steps, so the level is command 28's gain
(`midi_gain`). The CPU waits at 52 MHz while it plays, as for PCM. In the emulator FW89's
records for "Siemens mobile.mid" are the stock's, record for record.

Beeps and tones while the synth plays are notes of the synth's: `midi_player_tones()` plays
a beep's parts (or a tone) on a 17th channel (`MIDI_TONE_CHANNEL`, the Ocarina), each part
the nearest key bent to its frequency, from the next 5 ms slot. This holds on SGOLD2 too,
which dropped them before.

**No FM synth.** An S65/S66 image or RAM payload cannot be built without the bank: `tools/fw89.py`
fails without `FW89_FULLFLASH_S66` (or `FW89_AUDIO_S66`), and `sgold_midi.c` does not compile without
it (D118). The ARM FM synth that played MIDI before is removed; a player output without the
`midi_*` ops has no MIDI (opening MIDI data fails with `-ENOTSUP`, a MIDI file finds no
decoder).

ARM busy time for "Siemens mobile.mid" in the emulator (S66, from the CGU trace of the idle
waits; 10 s windows while it plays): see the table in D118.

Tests: `test/emu/sgold_audio.py` plays a generated MIDI file after the WAV and MP3 tracks and
checks its tone in the capture (on the DSP synth when the image carries the bank);
`test/emu/sgold_java_midi.py` runs `test/java/midi.jar` on the S66 (or S65); host: `test_midi`'s
0602 encoder and tone tests, `test_audiod`'s `test_player_midi` (a beep over the synth) and
`test_player_midi_arm`.

## Size

EL71 release image, from the link map: audiod 18.7 KB, SpeexDSP 7.8 KB, DSP output and
accessory detection 0.6 KB, and the decoders it links for the first time 413 KB (T5.1's table).
So about 440 KB of flash, and 0.6 KB of static RAM; everything else is heap while a track is
open.

## Tests

- **Host** (`test/host/audio`, ctest `audiod.unit`, `audiod.render` and `audiod.seq`):
  - `test_audiod.c`: the rate table, resampler lengths, pitch and latency, EQ response against
    design, volume map, beeps, the cache with read-ahead, and the player offline: basic play,
    seek, gapless, rate changes, events. It also runs the player in real time with a fake
    output: pause and resume, beeps and ducking, and 1.2 s and 4 s read stalls. The service
    over the bus covers settings persistence and accessory changes with pause on unplug.
  - `audiod_render IN OUT.wav [--eq P] [--gains ...] [--seek MS] [--volume N]`: the host
    pipeline (same player, decoders, resampler and EQ, offline), which gives the emulator
    test its references.
  - `test_audiod_render.py`: output rates and pitch for nine source rates, every EQ preset,
    sample-exact seek, the volume curve and an MP3.
  - `audiod_seq OUT.wav COMMAND...` and `test_audiod_seq.py`: queues of MP3, M4A and FLAC tracks
    on direct output, with the C models of the DSP's decoders: gapless playback, a next track changed or cancelled
    while the decoder is already in it, with pauses and seeks, sample for sample; a beep after
    the end; a wireless output that comes or goes.
- **ARM:** `test/arm/audio/dspbench.py` (the CPU table above).
- **Emulator** (`test/emu/audiod_test.py`, check.sh's emulator tier): see its docstring.
  Results on 2026-12-06:

| Check | EL71 | S75 |
|---|---|---|
| Pipeline match, 32 kHz headset graph (WAV, MP3, AAC, Vorbis, FLAC, AMR-NB, AMR-WB) | 0.994-1.000 per channel | WAV: 0.959 raw, 0.99996 through the graph's fitted response |
| 44.1 / 48 kHz headset graphs (info) | 0.952 / 0.954 raw, 0.9995 / 0.9997 through the graphs' fitted responses | |
| EQ bass vs flat, 40-80 Hz | +5.86 dB | |
| Seek to 60 s | lands at 60000.0 ms | |
| Pitch 22.05 / 48 kHz | 1000.00 / 1500.00 Hz | |
| Headset plug, unplug | output moves, unplug pauses | not detectable (gap) |
| 3-minute VBR MP3 at 44.1 kHz, 199 UI key presses | 0 underruns (audiod and DSP) | |

The capture is compared with the host render after converting the render the way QEMU's mixer
converts the capture (linear interpolation, `audio/rate_template.h`), at the best of eight
interpolation phases.

## Emulator observations

- The stock graphs are not transparent. The EL71's loudspeaker graphs boost highs by up to
  25 dB and cut lows. On 200-4000 Hz noise they reach 0.94-0.96, and less at higher levels
  (they are not linear). Its headset graphs at 44.1 and 48 kHz reach 0.95, and 0.9995 or more
  through their fitted responses, so they are linear filters, not flat ones. The headset graph at
  32 kHz stereo is flat (0.9995-1.0000), so the pipeline match is done there.
- The S75's graph is a band-pass (flat to about 1 dB over 0.7-2 kHz, about -9 dB at 200-400 Hz
  and 3-4 kHz) with a fade-in of about 2 s. On noise inside its passband, the capture is the host
  render through a linear filter: 0.99996 through a 64-tap response fitted on the other half of
  the capture.
- QEMU's WAV capture leaves out the time the DSP is stopped: tracks follow each other with only
  the stop and start dip between them.
- [emu-gaps/2026-12-06-ac-tx-reads-low-under-usart.md](emu-gaps/README.md#fixed-upstream):
  the accessory lines that follow AC_TX read 0. The EL71's stereo headset is still recognised;
  the S75's is not (its code reads like a charger's).

## SGOLD's speaker

The S66 family's speaker path is 16 kHz mono and the ARM decodes everything. On a CX70
(2026-12-22) an 18.3 s MP3 (44.1 kHz stereo, 96 kbit/s) took 34.5 s to play. Counted with qemu-arm
and its cache plugin (16 KiB I, 8 KiB D) over 10 s of a 128 kbit/s MP3:

| Chain | Instructions |
|---|---|
| pvmp3, mix, SpeexDSP quality 4 | 547 M |
| the same without the resampler | 144 M |
| Helix, mono and 12 subbands (`dec_set_mono()`), `audiod_resampler_init_mono()` | 125 M, output writes included |

SpeexDSP interpolates between filter phases for 441:160, four products a tap. The mono resampler
has a table with every phase: 16 taps when the decoder has already dropped what 16 kHz can't
carry, else 80 at 44.1 kHz (-0.5 dB at 7 kHz, below -57 dB from 9 kHz; from 48 kHz -50 dB at 10 kHz). The new chain's output
correlates 0.998 with the old one's. On the CX70 it still crackled: the decoder overloaded
for 2 to 5 s after each start. Helix's MP3 state (24 KB) therefore moved to the internal SRAM
(src/helix.c); not yet heard on hardware. The log line at each stop counts empty buffers.
