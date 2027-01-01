# audiod, the audio service

`services/audiod/` plays and records audio: it decodes files, video soundtracks and MIDI, reads
ahead, resamples, applies EQ, mixes beeps, applies the volume, chooses the loudspeaker or headset
and publishes the playback state on the bus. The decoders are in
[audiod-decoders.md](audiod-decoders.md), the DSP parts of MP3 and AAC in [mp3-dsp.md](mp3-dsp.md)
and [aac-dsp.md](aac-dsp.md).

## Pipeline

A file goes through the block cache, a decoder, the resampler and the PCM ring; the output thread
applies the EQ, mixes beeps, applies the gain and writes blocks to the DSP. There are three paths:

| Path | Used for | What the ARM does |
|---|---|---|
| Ring | everything that isn't one of the others | the whole chain above |
| Direct output ([mp3-dsp.md](mp3-dsp.md#direct-output)) | seekable MP3 and AAC-LC files for a Bluetooth SBC headset, at an output rate, with a flat EQ, and no beep pending | the bitstream only: no PCM reaches the ARM |
| Synth ("MIDI" below) | MIDI files and MIDI data | sends the synth's records |

A path `stock:N` (`AUDIOD_STOCK_TONE`) is the Nth of the stock's SRT tones, from the image's bundled
data; `AUDIOD_REQ_STATUS` tells how many there are (`stock_tones`). They and `.srt` files are decoded
by `lib/srt` ([hw/srt.md](hw/srt.md), "Files").

The core (`src/player.c`, `cache.c`, `pipeline.c`, `service.c`, `client.c`) is POSIX C over
`lib/bus`, `lib/settings` and the decoders, so the same code runs in the host tests and in the
firmware. `src/out_dsp.c` (SGOLD2) and `src/out_sgold.c` (SGOLD) connect it to the platform: the
DSP PCM path (`platform/dsp`), the PMIC volume steps and accessory detection.

## Bus API

Endpoint `BUS_EP_AUDIOD`; messages `struct audiod_msg` (`include/audiod/audiod.h`); helpers in
`client.c`. Every request replies with 0 or a negative errno.

| Request | Type | Arguments |
|---|---|---|
| `AUDIOD_REQ_PATH` | 0x0401 | one part of a path (paths are up to 512 bytes, sent in contiguous parts of up to 48 bytes from the same endpoint instance and consumed by `OPEN`) |
| `AUDIOD_REQ_OPEN` | 0x0402 | slot 0 (replace the track) or 1 (the next track, for gapless), play, start ms (slot 0) or expected current track ID (slot 1) |
| `AUDIOD_REQ_PLAY`, `PAUSE`, `STOP` | 0x0403-05 | play after the end of a track starts it again |
| `AUDIOD_REQ_SEEK` | 0x0406 | ms |
| `AUDIOD_REQ_VOLUME` | 0x0407 | level 0-20, or a step up or down (the volume keys); with `call` set, the calls' own level, 1 to the status's `call_levels` (5; 4 on SGOLD) |
| `AUDIOD_REQ_EQ` | 0x0408 | preset, or `custom` and five gains of ±12 dB |
| `AUDIOD_REQ_BEEP` | 0x0409 | key, confirm, error, warning |
| `AUDIOD_REQ_STATUS` | 0x040A | replies `struct audiod_status`; `AUDIOD_FLAG_BUSY` while OPEN and PLAY get -EBUSY (a call, a capture without the media mix, a ringtone that repeats for ever), `AUDIOD_FLAG_NO_MIDI` while the OPEN of a MIDI file does (any capture) |
| `AUDIOD_REQ_FOCUS` | 0x040B | player, beeps; `AUDIOD_FOCUS_CALL` is refused with -ENOTSUP |
| `AUDIOD_REQ_OPTIONS` | 0x040C | pause on headset unplug (default on) |
| `AUDIOD_REQ_TONE` | 0x040D | one tone: Hz, ms and a beep's level (`AUDIOD_TONE()`; Java's tones) |
| `AUDIOD_REQ_MIDI` | 0x040E | SMF bytes in the sender's memory (copied before the reply), plays (-1 for ever), level 0-100, play, start ms: the current track ("MIDI" below; Java's sounds) |
| `AUDIOD_REQ_MIDI_LEVEL` | 0x040F | the current MIDI track's level 0-100 |
| `AUDIOD_REQ_FEED` | 0x0410 | a feed (`audiod/feed.h`) in the sender's memory, start ms, play: the current track ("Feeds" below; the video player's sound). The reply carries the state, so the writer learns the feed's track number |
| `AUDIOD_REQ_CANCEL_NEXT` | 0x0411 | current track ID in value: discards its successor and plays the current track to its last frame. Obsolete IDs are ignored |
| `AUDIOD_REQ_SRT` | 0x0412 | one of the stock's SRT tones (`AUDIOD_SRT()`: its number in the stock's table from 1; the target, 1 DSP, 2 DSP and ringer, 3 ringer; 0 stops it), played by `lib/srt` ([hw/srt.md](hw/srt.md)), alone: over the player, the synth or a beep it answers -EBUSY, and a beep or a play stops the tone first |
| `AUDIOD_REQ_CAPTURE` | 0x0413 | the microphone into a `struct audiod_capture` (`audiod/capture.h`, by address in `capture.capture`; audiod takes a reference): see "Capture". -EBUSY in a call or during another capture, -ENOTSUP without a microphone path |
| `AUDIOD_REQ_CAPTURE_STOP` | 0x0414 | ends the capture identified by `capture.capture`; its reader gets -EPIPE after the blocks still queued. The answer waits for that capture's microphone to turn off (at most 500 ms) |
| `AUDIOD_REQ_CALL` | 0x0416 | the call's loudspeaker and microphone mute: 1, 0 or -1 (as it is); -ENOTCONN without a call. The reply's flags carry both |
| `AUDIOD_REQ_RING` | 0x0415 | on: a built-in tone or the file sent with `PATH` (`AUDIOD_RING_FILE`), its level 1-20, loops (-1 until stopped) and flags; off: whether what it paused goes on. See "Ringing" |

Events on `BUS_TOPIC_PLAYBACK`:

| Event | Type | Content |
|---|---|---|
| `AUDIOD_EVT_STATE` | 0x0440 | state, position, duration, format, rate, output, volume, EQ, next track; on every change and once a second while playing |
| `AUDIOD_EVT_TRACK` | 0x0441 | a track starts playing, with its format and rates |
| `AUDIOD_EVT_ERROR` | 0x0442 | error code, stage, source and track number |
| `AUDIOD_EVT_END` | 0x0443 | end of a track |
| `AUDIOD_EVT_CALL` | 0x0446 | the call's loudspeaker and mute, when either changed |
| `AUDIOD_EVT_VOLUME` | 0x0444 | the level a Bluetooth headset's own keys set (`remote` in `AUDIOD_REQ_VOLUME`); the UI shows it as it does for the phone's keys |
| `AUDIOD_EVT_SENDER` | 0x0447 | from the Bluetooth worker: the player of the phone that uses this one as its speaker plays (1), doesn't (0), or no longer gets the keys (-1); sent again when its song or position changes. See [bluetooth.md](bluetooth.md#the-senders-player) |

**Errors.** The UI gets every error as an event, but only a file opened for current playback shows
the file warning. A failed preload leaves the current song playing, and mediad can retry the next
song at the transition. Video feeds and Java's MIDI data have their own callers. The source travels
with each error, also when the UI receives it after playback has stopped. The video player's
`audio_stop` aborts its feed before it requests stop; a reader woken by the abort records the
cancelled read, and audiod skips the decoder I/O error that follows. A later stop can't hide an
earlier failure.

The debug line `audio: error ... source=... where=... track=...` omits filenames:

| Value | `source` | `where` |
|---|---|---|
| 1 | the current file (also a MIDI file) | open |
| 2 | a preload | decode |
| 3 | a video feed | output |
| 4 | in-memory MIDI | read |
| 5 | audio output | |

**Settings** (namespace `audio`): volume, the calls' volume (0: the phone's default), EQ preset, custom gains and pause on unplug. The
place in the current track is mediad's, with its queue ([doc/mediad.md](mediad.md)).

**Console:** `fw89 audio` (services/init/src/audio_cmd.c) drives all of it: `status`,
`stats [reset]`, `play|open|next PATH [MS]`, `resume` (play), `pause`, `stop`, `seek MS`, `vol N`,
`eq NAME [G1..G5]`, `beep ID`, `srt N [TARGET]|stop`, `unplug-pause 0|1`, and `lines` (the
accessory lines and what they are taken for).

**Calls** (D91). init gives audiod a call-state query. While a call is connected audiod stops
playback, clears pending media and refuses new audio requests. The output thread releases PCM or
MIDI before it opens the handset route, and closes that route before playback can start again.
Hold, release, radio off and shutdown release the route. The calls have their own volume, five levels
that are the script's steps 2, 5, 9, 13 and 16, as the stock's ([hw/audio-scripts.md](hw/audio-scripts.md)
fact 64); a change during a call is a volume request to the script. Until the user sets one it is level 3
on the EL71 and E71 and 4 on the S75, the levels traced on their stocks. The media volume is not
touched.

A call sounds from the headset that is plugged in, else from the earpiece, or from the loudspeaker
once the user chose it (`AUDIOD_REQ_CALL`; Up on the call screen). A headset plugged in during the
call takes it, from the loudspeaker too; pulled, the call goes to the earpiece. A music cable has no
microphone, so the call stays on the phone. The same request turns the microphone off and on. Both
choices can be made from the dialling on, last through a hold, and end with the call.
`AUDIOD_EVT_CALL` tells of a change audiod made itself. Every one of these is a route of the stock's
script with its gains and echo settings ([hw/audio-scripts.md](hw/audio-scripts.md) facts 48, 49, 60,
66 and 67), closed and opened again on a change as the stock does. The loudspeaker's gain is only
ever set in the loudspeaker's route. A Bluetooth headset gets no call: FW89 has no voice link.

A route that fails to open is opened once more after 300 ms; the log has "audiod: call route failed
-5, one more try" and then "opened at the second try" or "the call has no sound". After that it is
tried again only when the call's volume, output or mute changes.

**SGOLD** (`platform/dsp/sgold_call.c`). A call's sound comes from the phone's own routing script too, from
its own dump at build time ([hw/audio-scripts.md](hw/audio-scripts.md#a-call-on-sgold)). As the stocks do, a call
that moves to the loudspeaker or is muted changes over without an end in between, and there are four levels;
a new call starts at 3. A wired headset is refused (-ENOTSUP), and nothing else has the DSP during a call
(-EBUSY while a melody still stops; audiod's second try opens it). Each request logs its result with the PMIC's
registers read back: `audio: call route, earpiece, level 3: 0, PMIC 11 07=… readback=1`. A failure switches
everything off again.

`fw89 audio call on|off` makes audiod take the phone for in a call, `call SPEAKER [MUTED]` and
`call-vol N` change it (builds; test/emu/call_route_test.py, on SGOLD
test/emu/sgold_call_test.py).

To test on a phone, in a call: speech both ways on the earpiece; Up (loudspeaker; at level 1 first,
away from the ear) and whether the other side hears an echo; Down (the other side hears nothing);
a stereo and a mono headset plugged in and pulled out, with their microphones. On the S68 too, once
it may transmit.

## Feeds

A feed is sound another service writes for audiod to play as its current track: the video player's
(services/video, [video.md](video.md)), which demuxes a file once and must not open it twice. It is
a track whose reader is a byte ring instead of a file. The decoders, resampler, EQ, volume, focus,
routing and output are the same. [Phone as speaker](bluetooth.md#phone-as-speaker) writes a live
PCM feed. Its reader can use a single SBC frame's worth of PCM at a time.

- **The stream** is framed as the files audiod's decoders already read: ADTS for AAC, MPEG audio
  frames for MP3, `#!AMR\n` or `#!AMR-WB\n` storage frames, and a WAV header and s16 PCM for
  everything the player decodes itself (PCM, ADPCM, Opus, Vorbis, FLAC and AC-3, mixed to stereo).
  `dec_open_known` opens the decoder by the feed's format without probing.
- **The ring** (`src/feed.c`) is filled ahead by the writer; the decoder thread's reads block when
  it is empty. 16 KiB stay behind the furthest read (`AUDIOD_FEED_BACK`) for the decoders'
  look-back; the writer keeps at least 8 KiB queued (`AUDIOD_FEED_LOOKAHEAD`) or ends the feed.
  It is reference-counted: the writer and audiod's track each hold one, so either side may let go
  first.
- **Stops:** audiod aborts the feed before it waits for the decoder (a stop, a new track, a
  focus change), so a blocked read returns at once. Another app's track replaces a feed as any
  track; the writer then sees the feed aborted and the video plays on without sound.
- **No seeking inside a feed:** the writer seeks the file and starts a new feed (`SEEK` on a
  feed track is refused); `open_next` for gapless replaces it.
- **The clock:** the writer asks STATUS for its track's position every 200 ms and smooths it
  between the replies.
- **A DSP restart** (D123, [dsp-manager.md](dsp-manager.md#hang-recovery)) while a track starts
  makes the route request time out on the hung DSP. `out_dsp.c` then starts the output once more on
  the restarted DSP (`audiod: output start failed -110, again`). Without the retry the track would
  pause and the video play to its end without sound.
- **With GSM on**, a new track can start before layer 1 finishes restarting, and the radio can be
  switched on or off while music plays. Layer 1's IDLE command would stop the DSP's PCM requests, so
  the DSP driver leaves it out while a player is on, as the stock does
  ([hw/dsp-boot.md](hw/dsp-boot.md) fact 31).
- **Tests:** `test/emu/video_sound_test.py` (check.sh `video-sound`) plays a recorded AVI
  (IMA ADPCM) stopped mid-way, an MP4 (AAC), and the MP4 again after `fw89 dsp-hang` with GSM off,
  and checks the 1 kHz tone in the capture of each. `video-sound-gsm` keeps the radio on, checks for
  both restarts and measures the tone in the first and last three seconds of a longer MP4.

## Capture

The microphone, for any client (Voice recorder, the Camera's recordings, D140): 16-bit mono PCM at
**16 kHz**, the most the phones' converters give, or 8 kHz, in blocks of 20 ms (320 or 160 samples),
each with the time the phone saw it (`CLOCK_MONOTONIC`, µs). The routing script's sound recorder
request opens the microphone's path and the mask ROM's PCM recorder (VM_CMD) delivers 1280 samples
at a time, 80 or 160 ms, by interrupt (`platform/dsp/mic.c`,
[hw/dsp-audio-el71.md](hw/dsp-audio-el71.md#microphone) facts 58-65). Nothing filters the band or
gates quiet sound; the stock's graph limits loud sound. The ring takes out the converter's constant
offset (a high-pass at about 10 Hz).

- **Whose microphone.** A plugged headset's, mono or stereo, else the phone's own; a music cable has
  none. A headset plugged in or pulled during a capture moves it to the other microphone: the
  output thread closes the one path and opens the other, the reader sees a gap of about 80 ms in the
  times, which a recorder fills with silence, and the capture goes on (`audiod: capture moved 0`).
- **Ring.** The client creates the `struct audiod_capture` with room for as many blocks as it
  wants buffered (the SDK: `buffer_ms`), and reads blocks from it, blocking or not. A reader
  that falls behind loses the newest blocks: they are counted (`audiod_capture_dropped()`) and
  show as a jump in the times, so a recorder fills the gap with silence and stays in sync.
- **Times.** The driver knows when the interrupt came, so each 20 ms block has the time of its last
  sample, however late the output thread reads it. The ring still smooths them: it times a block by its place in the
  stream (the samples put so far, dropped ones too) on a clock set by the least lag of the last
  eight blocks' times (160 ms). Late reads leave no step in the times; only a lost block is a
  gap. A dropped block leaves exactly its length; samples the DSP or the driver lost show
  as a step once the blocks read before the loss have left the window; a microphone whose samples
  come slower than the timer's time shows as steps too (the emulator under host load,
  [emu-gaps/2026-12-19-mic-clock-under-load.md](emu-gaps/2026-12-19-mic-clock-under-load.md)).
- **Rules.** Capture has the audio path to itself, like a call: the request stops playback,
  and while it runs `PATH`, `OPEN`, `PLAY`, `BEEP`, `TONE`, `MIDI`, `FEED`, `SRT` and another
  `CAPTURE` answer -EBUSY, so no key click sounds either. A screen recording of the microphone and
  the phone's sound mixes in what the decoders give (`audiod_monitor_mix()`): `PATH`, `OPEN`, `PLAY`
  and `FEED` go on there, but the synth isn't in the mix, so the `OPEN` of a MIDI file answers
  -EBUSY and a MIDI track that is open stops as the capture starts. A connected call ends it: the reader
  gets -EINTR. A DSP restart or another microphone error ends it with that error.
  `audiod_client_call()` sends a one-use id in place of the capture's address on start and stop,
  as for a feed. A request handled after the client timed out answers -ECANCELED. The timed-out
  client ends its capture locally so audiod turns off its microphone if one was started.
- **Threads.** The INT_TOMCU3 handler copies a block (58 µs at most in the emulator) into the
  driver's ring of three, 240 ms at 16 kHz; it must clear the flag within one 10 ms frame. The
  output thread runs the capture (it owns the DSP's start and stop) and moves the blocks on.
- **At the switch-off** powerd's stop has the value `AUDIOD_STOP_ALL`: it ends a capture with -ESHUTDOWN and
  waits up to 1.5 s until its reader has let go, which it does once its file is safe (without `CAPTURE_STOP`:
  audiod is busy with the wait). An ordinary `STOP` leaves a capture alone.
- **A DSP that gives nothing** for 2 s (SGOLD) ends the capture with -EIO.
- **At its ends.** Up to 80 ms (160 ms at 8 kHz) that the DSP is still collecting are lost when a
  capture stops.
- **SDK.** `fw89_audio_capture_start/read/dropped/stop` (fw89/audio.h, sdk/guide.md).
- **Phones.** EL71, E71 and S68 (and the S75's DSP code, whose emulator has no microphone);
  the SGOLD phones, with their own microphone or a headset's. Their DSP gives PCM frames of 160 samples through a
  routine of FW89's own ([hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md), "FW89's PCM recorder"); where that fails,
  `out_sgold.c` decodes the mask ROM's 8 kHz AMR frames and resamples them, and the log says so.
- **Test.** `fw89 mic SECONDS [RATE] [stall] [mute] [/FILE]` prints the blocks' continuity and the driver's
  statistics (late and lost blocks, the time between them, the longest copy) and writes a WAV.
  `test/emu/mic_test.py` (check.sh `mic`) feeds 1 and 6 kHz: 500 of 500 blocks in 10 s with no
  step over 30 ms, both tones equally strong at 16 kHz, a play request refused meanwhile; then
  8 kHz; `test/emu/sgold_mic.py` (`sgold-mic`, and `sgold-mic-c65`, `-c6v` and `-cx75` for the other DSP streams) does it on an SGOLD phone and compares
  every access with the stock's script; a headset's recording (300 Hz, 1 and 6 kHz equally strong), a pull and a plug in the
  middle of one; `fw89 mic 4 stall` (a reader 300 ms behind a 4-block ring) must show its dropped
  blocks as a gap. Host: `test_capture`, `test_capture_offset` and `test_capture_timeout` in
  `test/host/audio/test_audiod.c`, `test_mic` in `test/host/platform/test_dsp.c`, `test_sgold_mic.c`. What needs a phone:
  [hw/dsp-audio-el71.md](hw/dsp-audio-el71.md#to-test-on-a-phone).

## Threads

| Thread | Priority (SCHED_FIFO) | Stack | Work |
|---|---:|---:|---|
| output | 180 | 4 KB | takes blocks from the PCM ring, EQ, beeps and gain, `dsp_pcm_write()` |
| reader | 170 | 8 KB | serves the decoder's reads from the block cache, then reads ahead, up to four blocks at once |
| Bluetooth | 165 (100) | 32 KB | the link's worker (services/bluetooth): sends the sound to a headset, 165 while it does |
| decode | 160 (80) | 16 KB | decoder, resampler; fills the PCM ring |
| service | 150 | 16 KB | the bus, settings, accessory polling; opens and seeks tracks (`dec_open()` and `dec_seek()` need the decoders' stack) |
| UI | 100 | | |
| bank | 60 | 4 KB | once, at the first MIDI track: gets the MIDI bank ("MIDI") |

All but the bank thread run above the UI, the output highest: the UI can't starve playback, and a
slow decoder can't starve the output while the ring has data. A stop, a seek, a new track or a call
waits for the chunk being decoded, not for a full ring: the decoder starts no chunk while a thread
waits for it (`wait_not_busy()`). Status queries don't wait.

**Background fill.** Once the ring holds 300 ms for a file (`FILL_MS`) or 600 ms for a video feed
(`FEED_FILL_MS`), the decoder decodes its chunks at 80, below the UI and mediad (90) and above
Java's VM (50). Otherwise the rest of the 2 s fill after a new track or a seek holds back the UI for
0.35-0.55 s in the emulator (about 0.4 s of ARM time for a 44.1 kHz MP3 on the phone), and the
screen shows the new song well after it is heard. Only the decoding drops: the lock is taken and
held at 160, since without priority inheritance (not configured) the output thread would wait on it
behind the UI, and the output thread raises a chunk still being decoded at 80 as soon as the ring
falls under its threshold.

A headset that lacks some of its sound (`ahead_ms` below 200) adds twice what it lacks to the threshold,
from the time it has had all of it once: up to 700 ms for a file. When its radio stands still, it uses up
what it has, and takes that much from the ring at once when the radio works again. Its encoder then leaves
the decoder little of the CPU, and a program that writes flash takes the rest. A start keeps the plain
threshold, so that the UI has its turn as early as ever.

**The Bluetooth thread** encodes and sends above the decoder. While it waits for the UART or the radio
the others run; if that was less than a fifth of the last 50 ms, it sleeps for a moment (10 to 20 ms,
`audio_turn()`). With its queue full, music is behind: it then sleeps only every 150 ms, and only after less
than a twentieth. Otherwise an AAC encoder with a busy UI below it has just what the music needs, and
after a gap in the radio the headset never gets its reserve back.

**Overload** (`services/audiod/src/overload.h`). A decoder that was busy for 75 % of 500 ms, has less than
200 ms in the ring and gained less than 30 ms, twice in a row, can't keep up. The next 500 ms then decode
below the UI, so that the UI and video aren't starved, and the 500 ms after that above it again. That goes
on until there is a gain.

- Only chunks that ran above the UI count as busy, without the time spent waiting for the card or a
  feed's next packet. Below the UI a chunk takes as long as the UI likes: if that counted, a page that
  takes 3.5 s to open would make the decoder look overloaded and keep it below the UI for as long as
  the UI has work.
- Time below the UI that began with sound to live on ends as soon as less than 120 ms are left, in the
  ring and in the headset: making room must not be what breaks the sound. Without any sound left it breaks
  anyway, and the UI gets the whole 500 ms.
- A chunk that isn't done when its 500 ms below the UI are over is lifted by the output thread.
- The output thread lifts such a chunk, and one begun at 80 with enough ready, in every round until it is
  done. Once isn't enough: the decoder drops itself after it has let go of the player's lock, and a lift
  that came just before that was lost. It then waited for the UI while the sound ran out.
- A write to a headset would wait for its radio, and nobody would lift a chunk meanwhile. While the headset's
  queue is full (`player_out_ops.full`) the output thread therefore stays in its own loop, for 1 s at most
  and only while the headset has sound left or the decoder has less than its threshold.
- While it decodes below the UI it holds no lock that the output thread waits for: neither the read-ahead's
  (its slowest read is an atomic) nor the DSP's (no 2× filter while direct output plays).
- A decoder that gains keeps up, however busy it looks: its time includes the threads above it, and a
  headset's AAC encoder takes half the CPU.
- The gain is of all the sound ahead: the ring, the output's queue and the headset's buffer. After the
  radio stood still the last two fill first, from the ring. A program that writes flash meanwhile would
  otherwise take the CPU they need, and the sound would stay broken for as long as it writes.

The reported decode time is elapsed time, waits included. See [video.md](video.md#speed) for the stress
test.

## Buffering

- **Read-ahead:** 32 blocks of 8 KB (256 KB). A read that continues the previous one is
  sequential; the reader then keeps up to 28 blocks ahead of it. That is 224 KB of compressed data:
  14 s of 128 kbit/s MP3, 5.6 s at 320 kbit/s, about 2 s of 44.1 kHz FLAC and 1.3 s of
  CD WAV. One read takes up to four blocks: the file system is locked for the whole of each transfer,
  so with single blocks the reader would wait for another program's large one after every 8 KB.
  Read-ahead follows the file being decoded; a next track's probe and first frames go through the cache
  when it is opened.
- **PCM ring:** 2 s at 48 kHz (96,000 stereo frames, 384 KB). Marks in the ring carry track
  boundaries and rate changes to the output side, so a gapless change of track switches its play
  info at the exact frame. The decoder writes a contiguous chunk straight into free ring space,
  which only it writes; the output thread sees the samples once the decoder has retaken the lock,
  checked the track and generation and moved the write cursor. A chunk crossing the wrap point goes
  through a scratch buffer. Native-rate mono expands backwards in place. Video feeds can also
  resample directly into that space on the DSP after the prefill
  ([video-audio-dsp.md](video-audio-dsp.md)).
- **Prefill:** playback starts once 200 ms are buffered. For wireless files, with at least a second
  of ring capacity, it is 500 ms (800 ms for AMR-WB, which shares the DSP with the encoder),
  or the whole of a shorter file. The decoder then reaches its
  background priority before the Bluetooth worker starts sending. Video feeds keep 200 ms.
- **Card errors:** the card driver tries a failed read three times. The reader then tries a block that
  the decoder waits for three times more, after 100, 200 and 400 ms, before the song ends with an error.
- **The output's queue:** 32 blocks (232 ms at 44.1 kHz stereo) lie ready for the DSP's interrupt,
  below.
- **Stalls:** the host test stalls the file reads in real time: 1.2 s gives no underrun, 4 s gives
  354 ms of silence. While the output's queue holds 25 ms, or a headset 30 ms (`ahead_ms`), a block
  waits for the decoder: late isn't heard. Below that it waits half a block at most, then the rest is
  silence and is counted.
- **A headset that has run dry** gets no silence and no single blocks: each would be followed by a gap of
  its own. Nothing is sent until 200 ms are decoded, or what there is after 500 ms, and the song goes on
  where it stopped. That is one gap, counted once in `short`. A video's sound is not held back: it goes by
  the pictures' clock.
- **Output errors:** a write error pauses playback and closes the output, since a failed PCM write
  can still hold the DSP route and make the next start fail with -EBUSY. A Bluetooth sink that goes
  away does the same, so music never moves from the headset to the loudspeaker by itself. After 50
  rounds of the output loop that play nothing, each round waits 2 ms: an error that repeats can't
  take the CPU from the UI. When the Bluetooth queue times out, its unencoded samples are discarded
  before another track can start; the system log gives the queued and submitted stereo frames, and
  reports a wait of 500 ms for the controller to return ACL credits.
- **A sink that comes back:** another codec needs a new connection. When the user asked for that
  (`fw89_bluetooth_start()` in place of the session that plays, `audiod/headset.h`), the music stays
  in the playing state with the output closed until the same headset is connected again, at most 20 s,
  and goes on where it was (`audiod: the headset is back after … ms`). Play, Pause and another track
  work meanwhile and don't open the loudspeaker. It pauses as above as soon as the Bluetooth service
  gives up or the user ends the link. A headset that comes back by itself starts nothing.
- **Memory:** about 1.2 MB of heap on SGOLD2 while playing: ring 384 KB, direct output's job queue
  384 KB, cache 256 KB, decoder up to 136 KB (AAC), stacks 44 KB, block buffers 32 KB and the
  resampler. The ring, the job queue, the cache and the stacks are allocated when audiod starts and
  stay. SGOLD has no job queue and a ring of 500 ms (96 KB); its RAM image has a ring of 32 KB and a
  cache of 64 KB.

### The output's queue

The DSP takes a block of 7.26 ms (44.1 kHz stereo) per interrupt and holds about 29 ms itself. What the
interrupt can hand over must cover every time the output thread can't run: another thread above it
(input, pager, power), a long section with the scheduler locked, a flash operation. The stock has 232 to
464 ms ready there ([hw/stock-playback.md](hw/stock-playback.md)).

- **Depth:** 32 blocks for a file, `dsp_pcm_config.depth`; 12 packets of 20 ms on the S65 and S66
  (`sgold_ima.c`); 8 frames of 20 ms for MIDI. A beep or tone without music, and a video's sound, keep
  4 blocks (4 packets on the S65 and S66, 80 ms), so that they come at once and the pictures' clock
  stays true.
- **Start:** the DSP starts with 4 blocks; the rest follows in a burst.
- **Take back:** a pause, a seek, another song, another volume or EQ and a beep are heard at once: the
  output takes back the blocks the interrupt hasn't handed over, all but two, and the player puts the
  ring's cursor back by as much. The ring keeps what was sent last for that
  (`player_out_ops.back_max`), and the EQ's state is kept per block.
- **Position:** what is still in the queue doesn't count as played.

The phone's own outputs don't use direct output ([mp3-dsp.md](mp3-dsp.md)): its FIFO on the DSP holds
25 ms, and each granule needs about ten transfers that the output thread waits for. It cost as much
CPU as decoding on the ARM (the table under "CPU").

### Playback under load

`test/emu/playback_test.py` plays noise that never repeats, follows the captured sound through the
reference and fails for silence put in, sound left out or played twice, whatever the phone counts.
A gap that a busy host made in the simulated headset's radio is told apart and printed as such.
With `--loads program`, each run of `fw89 rww program` must also confirm live NOR program
suspension and correct reads. `--source data` puts the tracks on that same drive, also on the
S68 which has no card slot. On the S75 and C81, `--spansion` selects the S29WS256N pair.
On SGOLD the check starts a fresh phone for each format
(`--part mp3-128` and `--part wav`). Both play from internal flash with GSM on. The SGOLD
speakers and the S75 use noise in the 800–1800 Hz band so the reference survives the speaker
filter. The `data` load uses an artificially slow flash.
`fw89 cpu-hold MS EVERY_MS COUNT` keeps the CPU at priority 205, above audiod, to stand for what a phone
does and the emulator doesn't.

Every minute (every 10 s when something was wrong) and at the end of a stretch the log has

`audiod: local ms=N played=N <queue|live|direct> gaps=N gap_ms=N short=N low=N ring=N read=N cpu=N% out=<speaker|headset> vol=N peak=N`

`gaps` counts blocks of silence the interrupt had to put in, `short` those the player did because the
ring was empty, `gap_ms` both together. `low` is the least that lay ready for the interrupt, `ring` the
least decoded sound, both in ms, and `read` the slowest read of the file. For a Bluetooth headset see
[hw/bluetooth.md](hw/bluetooth.md). A build adds `audiod: threads name=percent …`.

To test on a phone: 10 minutes of MP3 and of FLAC or WAV from the card, once through the loudspeaker and
once through a wired headset, with pages opened, the screen going dark and a call or message if a network
is there. Then a MIDI ring tone while a page opens. In every `audiod: local` line `gaps=0 short=0` means that
the phone delivered all of it; a fault heard all the same lies behind the DSP's queue. `low` near 0
means that the queue is still too short for this phone, `ring` near 0 with a high `read` that the card is
too slow. `dsp: MIDI was late for …` must not appear, nor `dsp: no sound for <ms> ms, …`: the DSP had to be
restarted, or its player set up again ([dsp-manager.md](dsp-manager.md#hang-recovery)).

To test on a phone, with a Bluetooth headset, over SBC and AAC: play an MP3 while files are copied to the
phone's memory, and cover the phone or walk out of range for some seconds, several times. Each time the
music must stop once and go on evenly, without stutter, and the log must not have `audiod: decoder
overloaded`.

## Output format, resampling and gapless

On the ring path audiod plays stereo at 32, 44.1 or 48 kHz, at the rate of the source's family.
(Direct output, now only for Bluetooth SBC and tests, also plays 16, 22.05 and 24 kHz as they are; the SGOLD phones play 16 kHz mono,
"SGOLD's speaker and headset" below.)

| Source | Output |
|---|---|
| 8, 16, 32 kHz | 32 kHz |
| 11.025, 22.05, 44.1, 88.2 kHz | 44.1 kHz |
| 12, 24, 48, 96 kHz | 48 kHz |
| others | the lowest output rate at or above, else 48 kHz |

Same-family rates resample by whole ratios; the output rate changes only between families
(the DSP's graph is restarted). Mono is duplicated to both channels.

**Resampler:** SpeexDSP's fixed-point resampler (BSD, `third_party/codecs/speexdsp`, symbols
prefixed `fw89_`) at quality 4; quality 3 would roughly halve its cost. Pitch is exact: host renders
are within 0.05 % at every rate, and the emulator measures 1000.00 and 1500.00 Hz for 22.05 and
48 kHz tones.

A Bluetooth sink can fix the output rate to 48 kHz for a 44.1 kHz track or the reverse. For these
ratios SpeexDSP builds a direct filter table at track open: 160 × 64 or 147 × 72 signed 16-bit
coefficients, 20,480 or 21,168 bytes per resampler. That avoids computing four dot products for each
output sample. AMR at 8 and 16 kHz going to 44.1 kHz uses the mono polyphase filter with 441
phases of 16 taps (14,112 bytes). It produces one channel before the stereo upmix. Other ratios
keep the usual table size selection. The host test covers speech pitch and chunk boundaries as
well as stereo pitch in both directions.

The SGOLD phones resample for a Bluetooth headset with a shorter filter
(`audiod_resampler_init_short()`): 32 taps, one table of every phase, both channels of a frame read in one
load. SpeexDSP's cost half of a 104 MHz CPU between 44.1 and 48 kHz and the music broke off; this one costs
a quarter. It is flat within 0.5 dB to 15 kHz and at least 35 dB down above the output's range.

A track is set up for a rate when it opens. If a sink connected or went away since, the rate is
wrong when the output starts: the player then sets the resampler up again and seeks to the
position it was at (`match_rate()`). A preloaded track is checked when it starts, which costs its
gapless start once. A stream that can't seek goes on from what is decoded next and loses what the
ring held, up to about 2 s.

**Gapless:** `open` slot 1 (mediad's "next") opens the next track while the current one plays.
The decoder continues into it without a gap; if the rate changes, the output drains and
restarts at the new rate at the mark. The host test checks that the frames of two 44.1 kHz WAVs
come out back to back, with no sample missing or added.

When the decoder reaches the next file first, audiod keeps the audible file's decoder in its slot
until the output reaches the mark. Changing the queue or repeat mode can then discard the
successor's samples at that boundary, also while paused. The current track keeps its position and
remains seekable: a seek takes the decoder back to it and rewinds the next file, which still follows
without a gap. If the next file can't be rewound, audiod closes it and ends the current track with
`next_started` 0, so the client opens the next one, as mediad does. Only a seek at the very change of
tracks answers -EBUSY. The slot 0 reply includes the opened track's status, and mediad uses that track ID
for preloads and cancellations. audiod declines a delayed preload with `-ECANCELED` if the track
changed or ended, which keeps a new video feed or another client's song intact. Slot 1 with ID zero
is unconditional; the console uses it.

## Volume

21 levels: 0 is mute, and 1-20 are spread evenly in dB over the span of PMIC steps 2-16
(`audio_route_gain()`: the gain code the stock script writes at each step, 1.5 dB each, D85).

| Output | Span | dB per level |
|---|---:|---:|
| EL71 and S68 headset, S75 and S68 loudspeaker | 42 dB | 2.2 |
| EL71 loudspeaker (3 dB steps up to step 10, 1.5 dB above) | 33 dB | 1.7 |
| S75 headset (1.5 dB for the first two steps, then 3 dB) | 40.5 dB | |
| SGOLD loudspeaker and headset (the stock's 4 or 14 steps at the top, below them digital, down to 1/256) | 48.2 dB | 2.5 |

For each level, audiod picks the quietest step at or above the target and makes up the rest with a
Q15 digital gain (0 to -3 dB on SGOLD2; on SGOLD up to the stock's 6 dB between two steps, and all of it below the quietest step, 15 to 18 dB under the loudest, 39 dB on the CX75 and M75). So the curve is even in dB, and the DSP's input keeps full
resolution at the top level. One level serves both outputs, and each output has its own step table,
both from the phone's script.

## EQ

Five bands of biquads from the RBJ cookbook:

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

They run in one of two places:

- **On the DSP** for direct output to the phone's own speaker or headset, which only tests use now
  ([mp3-dsp.md](mp3-dsp.md#direct-equalizer)).
- **On the ARM** for everything else. Coefficients are Q28; samples carry 8 extra bits inside each
  band and saturate. Bands at 0 dB are skipped, so flat costs nothing.

EQ runs before the volume gain on the ARM, and boosts can clip a full scale source (as in most
players). The mask ROM's own JTAB EQ isn't used: it isn't confirmed working.

Measured (ARM biquads): the host test (`test_audiod_render.py`) checks every preset against flat on
noise, within 1.5 dB of each band's gain and within 1 dB where it is 0. In the emulator, bass raises
40-80 Hz by +5.86 dB (preset 6 dB) and 900-1100 Hz by +0.45 dB.

## Call tones

The phone itself makes the sounds of a call that the network doesn't send: `call_changed()`
(`src/service.c`) follows `TELEPHONY_EVT_CALL`, and `src/call_tone.c` has the stock's tones and its
choice by the release cause ([hw/srt.md](hw/srt.md) facts C1 to C5).

| Tone | When |
|---|---|
| ringing | the other phone rings (ALERTING), unless the network sends the sound itself: the call's sound is on then (`inband`) |
| waiting | a second caller, until it is answered, refused or gone |
| busy | the call ends with cause 17 |
| congestion | causes 34, 41, 42, 44, 49 and 58 |
| dropped | a connected call ends with cause 41 or 47: the link was lost |
| failed | any other cause but 16, 22, 30, 31 and none |
| alarm | an alarm or a reminder comes due in a connected call (`AUDIOD_REQ_BEEP` with `AUDIOD_BEEP_CALL_ALARM`): 860 Hz, 210 ms, once |

The alarm's tone is refused (`-EBUSY`) without a connected call, while the other phone only rings, on hold, and
while a second caller's tone sounds.

Nothing sounds when the user hangs up, when an incoming call isn't answered, or after the network's
own announcement. The DSP's generator makes the tones, in the call's own route or, without one, in a
route opened for them, on the output the call had: the earpiece, the loudspeaker or the headset. At
the ear and in a call they are as loud as the stock's in a call, on the loudspeaker they have the
stock's level. They move with the call to another output. The next call, or anything that plays, ends
them. `fw89 audio call-state STATE [CAUSE]` publishes a call's state for tests.

SGOLD's are made by the same player (`src/tones.c`) and the phone's own routing script
(`platform/dsp/sgold_tone.c`); without a call they have the stock's level, 25 % for each of its four volume steps, on
every output. `test/emu/sgold_tones.py` (`sgold-tones`) compares the route and the notes with the script.

To test on a phone: `fw89 audio vol 8`, then `fw89 audio srt 1 1` on the console plays 1900 Hz on the loudspeaker until
`fw89 audio srt stop`; the log's `audio: tone on the …` line has the level and the PMIC's registers as read back.
Without a console, choose a stock tone as the ringtone: that plays as PCM and tests the table only.

## Beeps and focus

The key beep is the PMIC's own key-click generator (D103, [hw/pmic.md](hw/pmic.md) fact 44), which
sounds over anything that plays; the 1 kHz tone below replaces it only on an output without one. The
other beeps are generated at the output rate and mixed in at -12 dBFS peak, while the music is
ducked by 12 dB with 5 ms ramps.

| Beep | Tone |
|---|---|
| key, without the PMIC's click | 1 kHz 25 ms |
| confirm | 880 Hz 60 ms, then 1320 Hz 80 ms |
| error | 440 Hz 120 ms twice, 60 ms apart |
| warning | 660 Hz 150 ms |
| call lost (its radio link failed) | 425 Hz 200 ms three times, 200 ms apart (TS 22.001) |
| 5, an alarm in a call | a call tone, see [Call tones](#call-tones) |

`AUDIOD_REQ_BEEP`'s value is the beep in bits 0-7 and a level in bits 8-15: 1-15
(`AUDIOD_BEEP_LEVELS`) lowers the -12 dBFS peak by 2.5 dB per step below 15; 0 is the loudest.
Settings' key tones (`FW89_SYS_KEY_TONES`) are that level; the SDK sends no beep at key tones 0.
Beeps go through the media volume like the music. A beep with nothing playing starts the output at
the current track's output rate, or at 48 kHz without one (or the rate the output requires). The
player and beeps always share the output this way.

A tone (`AUDIOD_REQ_TONE`, Java's `playTone` and Nokia's `Sound`) is a beep of one part: a
sine of 1-16383 Hz (below half the output rate) for 1-4095 ms at a beep's level, packed by
`AUDIOD_TONE(freq, ms, level)`. It replaces the beep or tone that plays, so a melody's notes
follow each other.

Over the synth, beeps and tones are notes of the synth's: `midi_player_tones()` plays a beep's
parts (or a tone) on a 17th channel (`MIDI_TONE_CHANNEL`, the Ocarina), each part the nearest key
bent to its frequency, from the next 5 ms slot.

## Ringing

`AUDIOD_REQ_RING` (`audiod_client_ring`) plays a ringtone over whatever plays: a sound file, or one of
the built-in tones (`enum audiod_ring_tone`, made like the beeps), at a level of its own, a number of
times or until it is stopped. `ui/sdk/sounds.c` is its only user.

- **The music is paused, not replaced.** The ringtone has a small player of its own (500 ms of PCM),
  made for it and freed after it, so the paused player keeps its track, position, queue and preloaded
  next track, and mediad sees only a pause. Without memory for that player the built-in tone goes
  through the paused one, which gets its own volume and output back afterwards.
- **A file that is missing, can't be decoded** or, in a repeated ringtone, is over within 150 ms rings
  with the built-in tone of the same request.
- **After the ringing** the music goes on when the request that ends it says so
  (`AUDIOD_RING_RESUME`), or by itself after a ringtone with a number of rounds. A pause, a stop or a
  new track meanwhile cancels that, and so does a call that connects, the headset unplugged (with "pause
  on unplug") or the wireless headset gone. Until then `AUDIOD_REQ_STATUS` has `AUDIOD_FLAG_RINGING`,
  by which the video player tells this pause from others and goes on too.
- `AUDIOD_RING_RISING` starts at level 1 and reaches level 20 after 15.5 s, as the stock
  (A04B233E: 14 steps of 240 ticks); a lower level is reached sooner. `AUDIOD_RING_SPEAKER` uses the
  loudspeaker also with a headset in or a Bluetooth sink connected (`local()` of the output); the
  Bluetooth stream stays open meanwhile, for the music after it.
- **`-EBUSY`** in a call and while the microphone records: the caller vibrates instead. While a
  ringtone sounds until stopped, starting playback, a beep or a recording is refused the same way; a
  ringtone with a number of rounds ends for them.

## Routing

`accessory_detect()` (platform/accessory, from the stock accessory codes in
[hw/accessory.md](hw/accessory.md)) is polled every 250 ms while something plays, in a call and
during a capture. Otherwise the lines are read at start and when a request comes, up to three times
2 ms apart. Two equal readings in a row count. A headset moves the output to it; anything else moves
it to the loudspeaker. Going from the headset to anything else pauses playback when "pause on
unplug" is set, which is the default. The output restarts with the new route at the next block.
A mono headset gets the route the stock's script has for it, quieter and on its own outputs
([hw/audio-scripts.md](hw/audio-scripts.md) fact 65); the music cable and S75 Mobile Music Set (IMS-700) use the stereo
headset route. Neither has a microphone.

While a wired headset is followed, only its own lines count: the one that shows it is out, and its
button's ([hw/accessory.md](hw/accessory.md) facts 9 and 10). It is followed while something plays,
rings or a call is up and for ten minutes after that (also after the start), every 50 ms.

**What following costs:** the deep sleep is off for as long. It needs 8 GSM frames (36.9 ms) free
after a margin of two, which 50 ms never leave. The EL71 in the emulator, screen dark, radio off,
over 15 s: 95 % in deep sleep without a headset, none with one that is followed; the CPU then waits
at 6.5 MHz for 98 % of the time. What that draws on a phone isn't measured. After the ten minutes
the poll ends and the phone sleeps again with the headset in (96 %); the button does nothing until
something plays.

The stock has interrupts on both lines instead (hw/accessory.md facts 9 and 10: EL71 A0785F44, S75
A03767F4), through the capture units CAPCOM. FW89 has no driver for a capture on these lines, and
whether an edge ends the deep sleep is open: the stock allows it on the S75 only. So FW89 polls.

**The headset's button:** two equal samples 50 ms apart count, the stock's debounce. A line that is
low from the moment the headset comes is no button until it was high once. audiod publishes
`AUDIOD_EVT_BUTTON`: `AUDIOD_BUTTON_SHORT` when the button is let go within 700 ms, else
`AUDIOD_BUTTON_HOLD` while it is still down. The UI makes the actions of it
([ui/README.md](ui/README.md), "Conventions").

To test on a phone: with a wired headset that has a button, play music, press (pause), press (play),
hold (next track); let a call come in, press (answered), press (ended). Then lock the keypad and
repeat. Nothing happens while the headset lay idle for more than ten minutes, until the phone plays
or rings again.

**The route itself** (D85) is the phone's stock audio script, run by FW89's own interpreter
(`platform/audio/route_script.c`, written from [hw/audio-scripts.md](hw/audio-scripts.md)).
`platform/dsp/routing.c` turns the start, volume step and stop of the PCM player and the synth into
script requests; the script's PMIC writes go through `hal_pmic_script_write()`, so the PMIC has one
owner. A volume step's wait suspends the request instead of blocking the player.

- The build bundles one script per phone (D124). By default it uses each model's verified
  vendor index. For a supplied fullflash it finds the script at the board's `[audio] script`
  address or by the header's format words and checks the SHA-256 over the listed length
  ([hw/firmware-versions.md](hw/firmware-versions.md)).
  Changing a script on a phone with a patch (.vkp) leaves the bundled copy unchanged.
- `test/emu/audio_route_test.py` compares every PMIC write and DSP command with the stock's trace on
  the EL71, S75 and S68. The interpreter is cross-tested against `tools/audio_scripts.py` on
  synthetic scripts and about 600 scenario sequences per phone.
- **Open:** a routing description of FW89's own is meant to replace the script, which would then
  stay only as the test oracle.

## MIDI

MIDI files (`.mid`, `.midi`, `.kar`, up to 256 KiB) and MIDI data (`AUDIOD_REQ_MIDI`, Java's
sounds) play locally the way the stock firmware plays them: the DSP's mask ROM synthesises, from the
stock instrument bank, records the ARM sends every 20 ms
([hw/dsp-midi.md](hw/dsp-midi.md) has the protocol). There is no PCM, resampler or EQ on this
path.

- **`lib/midi`**: the SMF reader (formats 0 and 1, tracks merged in time order, tempo changes,
  running status; a damaged track ends where the damage starts), the synth's record encoder
  (voices, programs, drums, pitch bend, modulation, sustain, volume and pan, the stock's level
  curve; drum pans are FW89's own table) and `midi_player`, which turns the song into one 256-word
  frame per 20 ms, with loops, seeking and the leading silence skipped. At a loop the song's
  sounding notes end and a tone over it plays on. `midi_from_tones` converts MMAPI tone sequences.
- **`platform/dsp/midi.c`** owns the synth: the stock start sequence and output graph, the wave
  download, a ring of eight frames (160 ms) answered on the DSP's request interrupt, the five voices-off
  frames and the stock stop at the end. PCM and MIDI share the DSP's audio path: one refuses to
  start (-EBUSY) while the other runs, and the player stops one before it starts the other. So a
  game's sound replaces the music, and a game's new sound takes the synth from the one playing,
  whose player hears `STOPPED`.
- **Calls:** while layer 1 holds the DSP's XRAM (`dsp_xram_claim()`, a call's traffic channel) MIDI
  doesn't start and a playing track pauses (-EBUSY). The synth's buffer (D:4B6D-506C) is outside
  the areas the stock call code writes, but a call with MIDI was never traced. A ringtone before the
  traffic channel is not affected.
- **The bank** is Siemens data. The build takes it from the supplied backup
  or the model's vendor index and checks its hash (`tools/embedded_audio.py`, D124), in flash images and RAM
  payloads alike; the phone's flash is not read for it. The first MIDI track gets it on a thread of
  its own (`audiod-bank`) and waits for it, silent, as the current track; the request is answered at
  once. The result is kept for the session. In an image without a bank the first track fails with
  `AUDIOD_EVT_ERROR` (`AUDIOD_AT_OPEN`, -ENOENT, then STOPPED), and every later MIDI request fails
  at once with -ENOENT. So does the first request itself if the search ends while the track before it
  is being closed.
- **The player**: a MIDI track is a track like the others for the bus (state, position,
  duration, `format` `TAGS_FMT_MIDI`, seek, pause, volume steps through the DSP and the PMIC),
  but has no gapless next track (`OPEN` slot 1 answers -ENOTSUP around one). Its level
  (`AUDIOD_REQ_MIDI_LEVEL`) is the synth's master volume, under the media volume. An output
  error pauses the track and is reported `AUDIOD_AT_OUTPUT`.
- **Tags and the library**: `lib/tags` reads a MIDI file's title (the first track's name) and
  duration. The music library leaves MIDI files and `.srt` tones out: they are ringtones. Files
  opens them in the player, and in a folder's queue they play among the other files
  ([mediad.md](mediad.md#a-folder-as-the-queue)).
- **Tests**: `test/host/lib/test_midi.c` (the SMF reader, the encoder's records against the
  stock's traced ones, the scheduler, tone sequences), `test_audiod`'s MIDI track over the fake
  output, and `test/emu/midi_test.py` in the emulator (a MIDI file in the player and
  `test/java/midi.jar`, captures checked).

### Bluetooth MIDI

The DSP synth plays directly to the local route. With a Bluetooth sink, the output thread instead
renders the same player's voices on the ARM in 5 ms slots. It sends stereo PCM at the negotiated
44.1 or 48 kHz through the usual Bluetooth volume control and SBC or AAC encoder. The oscillators
and percussion approximate the instruments, so their timbres differ from the DSP's. The bank
still supplies zone selection and drum pans. Local-only ringing keeps the DSP route.

Connecting headphones during playback switches at a frame boundary. Losing the stream pauses the
track or waits for a requested reconnect, as for PCM. `bluetooth-midi` checks the pitch of a
MIDI note decoded from the headset's packets and exercises its playback controls.

### SGOLD (S65/S66)

The 0602 DSP has a wavetable synth of its own, with its own records
([hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md), "Stock MIDI"). `out_sgold.c` has the same `midi_*` ops
as SGOLD2, so the player behaves the same.

- **Encoder:** `lib/midi` writes the 0602's records (`MIDI_BANK_0602`: 40 voices, the stock's zone
  search, pitch and bend arithmetic, no pan). `platform/dsp/sgold_midi.c` follows the stock's
  32 kHz set-up, wave download, frames on the request interrupt and five voices-off frames. In the
  emulator FW89's records for "Siemens mobile.mid" are the stock's, all 756, each within one 5 ms
  slot; at the stock's gain the capture's level was within 0.1 dB and its spectrum the stock's.
- **Bank:** a 0xD0E-word table and 0x1575 words of waves, the same in every SGOLD stock checked
  (103 dumps). `tools/sgold/audio.py` bundles it with the S66's other resources from
  `FW89_AUDIO_S66` or `FW89_FULLFLASH_S66`; the build fails without one of them, also for RAM
  payloads. `tools/re/stock_midi_sgold.py --check` confirms the bytes across dumps.
- **Level:** the output's steps, as for PCM ("SGOLD's speaker and headset"), and command 28's gain (`midi_gain`)
  for what lies between and below them. The stock's synth and player use the same steps.
- **Clock:** the CPU waits at 52 MHz while it plays, as for PCM. ARM busy time in the emulator (the
  CGU trace of the idle waits, "Siemens mobile.mid", 10 s; the idle Files screen in brackets) is
  2.0 % (0.3 %) with a 104 MHz cap and 6.9 % (9.1 %) with a 26 MHz cap.
- **Open:** not measured on a phone. MIDI during a call is not handled specially: the 0602 path has
  no XRAM claim check.
- **Tests:** `test/emu/sgold_audio.py` plays a generated MIDI file after the WAV and MP3 tracks and
  checks its tone in the capture; `test/emu/sgold_java_midi.py` runs `test/java/midi.jar` on the S66
  (or S65); host: `test_midi`'s 0602 encoder and tone tests and `test_audiod`'s `test_player_midi`
  (a beep over the synth).

## SGOLD's speaker and headset

**Volume.** The amplifier's steps are the stock's for each phone and its loudest is audiod's top level
(`sgold_audio_steps()`; [hw/sgold-board-facts.md](hw/sgold-board-facts.md) facts 34-37). audiod's step 16
is the loudest, the ones before it the others; step 2 is 48.2 dB below the top. The board data also has
the DSP's level and, where the stock's equaliser isn't the S66's, a filter of FW89's own. The DSP gates
quiet input, so sound that is scaled down digitally loses its quiet passages; the amplifier's steps
don't touch them.

**The headset** has steps of its own, 4 or 14, from the phone's own routing script, which also makes every
route ([hw/sgold-board-facts.md](hw/sgold-board-facts.md#the-headset)). Song, MIDI, microphone, button and the
pause when it is pulled are as on SGOLD2. A ringtone, an alarm or a message tone fades in there
(`ringing()` of the output); the stock has that for the S66's start melody. `test/emu/sgold_headset.py`
compares each request with the script (`sgold-headset`, `-mono` and one for each other phone).

To test on a phone, with a wired headset, on any SGOLD phone: play an MP3 and a MIDI file on the loudspeaker,
plug the headset in, go through all volume levels, pull it out. Then record a voice through the headset. The
log's `audio: … headset, … volume` lines have the PMIC's registers as they were read back.

The S66 family's path is 16 kHz mono, and the ARM decodes everything. The usual chain is too
slow there: on a CX70 an 18.3 s MP3 (44.1 kHz stereo, 96 kbit/s) took 34.5 s to play with pvmp3 and
SpeexDSP. So the decoder mixes to mono and leaves out the upper subbands (`dec_set_mono()`), and
`audiod_resampler_init_mono()` has a filter table with every phase of 441:160, where SpeexDSP
interpolates between phases with four products a tap. The filter has 16 taps when the decoder has
already dropped what 16 kHz can't carry, else 80 at 44.1 kHz (-0.5 dB at 7 kHz, below -57 dB from
9 kHz; from 48 kHz -50 dB at 10 kHz).

Counted with qemu-arm and its cache plugin (16 KiB I, 8 KiB D) over 10 s of a 128 kbit/s MP3:

| Chain | Instructions |
|---|---|
| pvmp3, mix, SpeexDSP quality 4 | 547 M |
| the same without the resampler | 144 M |
| Helix, mono and 12 subbands, the mono resampler | 125 M, output writes included |

The mono chain's output correlates 0.998 with the general one's. On the CX70 it crackled for 2 to
5 s after each start, because the decoder overloaded; Helix's MP3 state is in the internal SRAM
for that reason (`decoder/src/helix.c`). The SRAM takes one decoder: a gapless queue's next track
opens in the SDRAM and moves once the track before is closed. That has not been heard on hardware. The log line at
each stop counts empty buffers.

## CPU

ARM926 instruction counts under qemu-arm (`test/arm/audio/dspbench.py`, -O2, ~MHz = Minstr ×
CPI 1.5 as in [audiod-decoders.md](audiod-decoders.md)) for the ring path. Add the decoder's figure
from there:

| Source | Output | Resampler Minstr/s | ~MHz | EQ, 5 bands active, + gain Minstr/s | ~MHz |
|---|---|---:|---:|---:|---:|
| 8 kHz mono | 32 kHz | 11.6 | 17 | 3.5 | 5 |
| 16 kHz mono | 32 kHz | 11.7 | 17 | 6.9 | 10 |
| 22.05 kHz mono | 44.1 kHz | 16.1 | 24 | 9.5 | 14 |
| 22.05 kHz stereo | 44.1 kHz | 31.8 | 48 | 9.5 | 14 |
| 32, 44.1, 48 kHz | same | 0 | 0 | 13.8, 19.1, 20.8 | 21, 29, 31 |
| 96 kHz stereo | 48 kHz | 66.2 | 99 | 41.5 | 62 |

The EQ column is measured on the output side, so for 96 kHz it includes the larger input
chunks' work: read it as an upper bound. The heaviest common case is HE-AAC v2 at 44.1 kHz (56 MHz)
plus a 5-band EQ (29 MHz). 96 kHz sources are beyond the ARM with EQ on.

Flash: audiod 18.7 KB and SpeexDSP 7.8 KB on the EL71, besides the decoders. Static RAM is 0.6 KB;
everything else is heap ("Buffering").

**While music plays** (EL71 at 208 MHz, 44.1 kHz stereo, 320 kbit/s MP3, 256 kbit/s AAC, 16-bit FLAC),
in % of the CPU, with the emulator's memory timing (`test/emu/bt_cpu_bench.py`):

| Output | File | Decoder | Output thread | Bluetooth | All three |
|---|---|---:|---:|---:|---:|
| the phone's own | MP3, AAC | 15 | 7 | | 22 |
| | FLAC | 16 | 7 | | 23 |
| | MP3, AAC, FLAC by direct output (mode 4) | 10, 13, 6 | 15, 14, 34 | | 25, 27, 40 |
| Bluetooth, SBC | MP3, AAC: synthesis and filter bank on the DSP | 10, 12 | 21 | 15, 17 | 46, 50 |
| | FLAC, on the ARM | 21 | 6 | 36 | 63 |
| Bluetooth, AAC | MP3, FLAC: encoded on the ARM | 15, 17 | 5 | 47 | 67, 69 |
| | AAC at up to the headset's bit rate, sent as it is | 1 | 1 | 6 | 8 |

- The direct output row is from before the code in RAM below.
- Over SBC the DSP does the arithmetic, but not the rest: the ARM hands it each granule in about ten small
  transfers and waits for each, reads the subbands back, packs the bits and sends 115 packets a second.
- For an AAC headset the encoder itself is a third of the CPU in this measurement. Its DSP
  contribution is described in [AMR and Bluetooth filters](audiod-decoders.md).
- **The code runs from RAM** (`SDRAM_TEXT` in `os/nuttx/boards/pmb887x/scripts/ld.script`), with the
  semaphores, mutexes and drivers it calls for each block: a call between flash and SDRAM goes through a
  table of addresses and misses the cache twice more. With only the player itself in RAM, those jumps were
  13 to 16 % of all time over SBC.

## Host reference

`audiod_render IN OUT.wav [--eq P] [--gains ...] [--seek MS] [--volume N]` (`test/host/audio`) is
the host pipeline: the same player, decoders, resampler and EQ, offline. It gives the emulator test
its references. The capture is compared with the render after converting the render the way QEMU's
mixer converts the capture (linear interpolation, `audio/rate_template.h`), at the best of eight
interpolation phases.

## Tests

- **Host** (`test/host/audio`, ctest `audiod.unit`, `audiod.render` and `audiod.seq`):
  - `test_audiod.c`: the rate table, resampler lengths, pitch and latency, EQ response against
    design, volume map, beeps, the cache with read-ahead, and the player offline (play, seek,
    gapless, rate changes, events, how long requests wait for the decoder) and in real time with a fake output (pause and resume, beeps and
    ducking, 1.2 s and 4 s read stalls, a headset that runs dry). The service over the bus covers settings persistence and
    accessory changes with pause on unplug, and the headset's button.
  - `test_audiod busy-ui` (`audiod.busy_ui`): a UI that always has work, alone and with a headset whose
    radio stands still.
  - `test_overload.c`: a model of the CPU shared by decoder, encoder, UI and flash writing, also after
    3 s without the radio.
  - `test_audiod_render.py`: output rates and pitch for nine source rates, every EQ preset,
    sample-exact seek, the volume curve and an MP3.
  - `audiod_seq OUT.wav COMMAND...` and `test_audiod_seq.py`: queues of MP3, M4A and FLAC tracks
    on direct output, with the C models of the DSP's decoders: gapless playback, a next track
    changed or cancelled while the decoder is already in it, with pauses and seeks, sample for
    sample; a beep after the end; a wireless output that comes or goes, also during playback; a DSP
    that fails at a track's end or inside a FLAC frame; AAC passthrough; another output and calls.
- **ARM:** `test/arm/audio/dspbench.py` (the CPU table above).
- **Emulator** (`test/emu/audiod_test.py`, check.sh's emulator tier; see its docstring):

| Check | EL71 | S75 |
|---|---|---|
| Pipeline match, 32 kHz headset graph (WAV, MP3, AAC, Vorbis, FLAC, AMR-NB, AMR-WB) | 0.994-1.000 per channel | WAV: 0.959 raw, 0.99996 through the graph's fitted response |
| 44.1 / 48 kHz headset graphs (info) | 0.952 / 0.954 raw, 0.9995 / 0.9997 through the graphs' fitted responses | |
| Seek to 60 s | lands at 60000.0 ms | |
| Headset plug, unplug | output moves, unplug pauses | not checked |
| 3-minute VBR MP3 at 44.1 kHz, 199 UI key presses | 0 underruns (audiod and DSP) | |

- **Emulator, under load** (`test/emu/playback_test.py`, "Playback under load"): check.sh's `playback`,
  `playback-nor`, `playback-nor-spansion`, `sgold-playback-nor`, `playback-radio`,
  `playback-controls`, `playback-sbc`, `playback-aac`, `playback-stop` and `playback-handover`.
- **Emulator, CPU** (`test/emu/bt_cpu_bench.py`): the threads' share for each codec, wired, over SBC
  and AAC, and with `--profile` the functions.

What to know when reading captures:

- The stock graphs are not transparent. The EL71's loudspeaker graphs boost highs by up to
  25 dB and cut lows. On 200-4000 Hz noise they reach 0.94-0.96, and less at higher levels
  (they are not linear). Its headset graphs at 44.1 and 48 kHz are linear filters, not flat ones.
  The headset graph at 32 kHz stereo is flat (0.9995-1.0000), so the pipeline match is done there.
- The S75's graph is a band-pass (flat to about 1 dB over 0.7-2 kHz, about -9 dB at 200-400 Hz
  and 3-4 kHz) with a fade-in of about 2 s. On noise inside its passband, the capture is the host
  render through a linear filter: 0.99996 through a 64-tap response fitted on the other half of
  the capture.
- QEMU's WAV capture leaves out the time the DSP is stopped: tracks follow each other with only
  the stop and start dip between them.
