# MP3 synthesis on the TeakLite DSP

For a Bluetooth SBC headset FW89 decodes MP3 in two halves: Helix unpacks the bitstream on the ARM,
and the DSP does the rest and gives the result to its SBC analysis. For the phone's own speaker and
headset, and for video, the ARM decodes alone (D182, [audiod.md](audiod.md#the-outputs-queue)). This
describes the job format, direct output (which AAC and FLAC share), the fallbacks, the DSP memory and
how to test it.

## What runs where

On EL71, E71, S75, S68 and C81 the `mp3-dsp` backend takes MPEG-1 and MPEG-2 layer III, and works as
`helix-mp3` where the sound doesn't stay on the DSP. [Helix](../third_party/codec-helix) runs on the ARM for the bitstream: side
information, scale factors and Huffman decoding. Each granule then goes to the DSP as one job.
The DSP does **dequantization, mid/side stereo, alias reduction, the IMDCT with overlap-add,
frequency inversion, the 32-point DCT and the polyphase window**, and returns 16-bit PCM.
MPEG-2.5 stays on PacketVideo's `pvmp3`, because Helix needs a 12-bit sync word (D106).
`helix-mp3` (Helix alone, on the ARM) and `pvmp3` can still be chosen by name
([audiod-decoders.md](audiod-decoders.md)).

The approach is that of the
[cx75_helix_decoder](https://github.com/siemens-mobile-hacks/patches-src/tree/main/cx75_helix_decoder)
patch, which on a real CX75 cut the ARM load of 128 kbit/s MP3 from 25.8 % to 8.0 % and of 320
kbit/s from 28.2 % to 10.7 %. That patch has no licence, so FW89 copies none of its code.

[dec_mp3.c](../services/audiod/decoder/src/dec_mp3.c) does the framing, gapless trimming and
seeking as for the other backends. [mp3_helix_dsp.c](../services/audiod/decoder/src/mp3_helix_dsp.c)
plugs into Helix's `MP3SetDsp()` hooks and builds the jobs. Then the PCM takes one of two ways:

- [Direct output](#direct-output): it stays on the DSP and plays from there.
- Readback: it comes back to the ARM, so audiod's resampling, EQ and beeps work as for every other
  format. Only test modes 2 and 3 use it. In the emulator it saved video no ARM time (video_bench's
  Xvid AVI with MP3: 7,620 ms, against 7,420–7,610 ms with Helix alone).

## Why jobs and not commands

A command handler runs inside the DSP's command interrupt, which must stay short
([dsp-boot.md](hw/dsp-boot.md) fact 16). Splitting the DCT and the window into such commands takes
2,400 of them for a second of 44.1 kHz stereo and costs more ARM time than it saves.

A job instead runs **from the stream's idle loop with interrupts enabled**
([dsp-boot.md](hw/dsp-boot.md) fact 26). Each pass of the loop calls FW89's worker at P:1EB1 through
a hook over P:00C4–00C6, which is written only over the stock words. The worker returns at once
unless the job word PENDING (D:6742) holds a magic value, 0x4D33 for a job. Otherwise it runs the
job program, clears the word, counts the job in DONE (D:6743) and raises INT_TOMCU2. PCM, command
and modem interrupts preempt the job as they preempt the idle loop, so a job may take milliseconds.
One granule takes one job and about ten transfers: the job in staging-sized chunks, the job word,
its readback, and the PCM. During the job the ARM thread sleeps on the codec semaphore (100 ms
timeout).

## One job

The format is in [mp3_synth.h](../services/audiod/decoder/include/audiod/mp3_synth.h): flags
(reset, dequantize, mid/side, stereo), then the block type, value count and segment count of each
channel, then the data.

- **Quantized path.** Helix's `dequantize()` hook passes the Huffman values with their
  segments, each one a run with one gain (`DequantChannel()`'s steps). When every magnitude is at
  most 351 and no segment could reach 2^28, the job carries 4-word segments (length, first output
  index with a stride-3 flag for short blocks, a Q14 fraction of the gain and a shift) and one word
  per value. The DSP dequantizes with a |q|^(4/3) table in Q19 and applies mid/side.
- **Coefficient path.** Otherwise, and for intensity stereo, Helix dequantizes on the ARM and
  `synthesize()` passes the coefficients, clamped to ±2^28, as 32-bit word pairs.

The job program ([synth.asm](../dsp/mp3/synth.asm)) then runs alias reduction, the 18- and 6-point
IMDCTs for long, start, stop, short and mixed blocks, the overlap, frequency inversion, a folded
32-point DCT into a doubled ring of filter rows, and the 16-tap window. The window taps are
pvmp3's `pqmfSynthWin` over √2 (already in third_party, Apache-2.0); every other table is computed
by [tables.py](../dsp/mp3/tables.py). Products of a 32-bit value by a Q15 coefficient are
(c·low)>>16 + c·high. Sums stay below 2^35, so TeakLite's 36-bit accumulators, Teakra's 40 and
the C model agree, and PCM is (sum + 32) >> 6, clamped.

[mp3_synth.c](../services/audiod/decoder/src/mp3_synth.c) is the C model: the same operations in
the same order. The DSP's PCM equals it word for word (Teakra, random jobs; the emulator, real
streams). Against a floating-point decoder it measures 80–90 dB on test clips, and Helix itself
measures 78–101 dB.

## Fallback and ownership

[synth.c](../platform/dsp/synth.c) drives the jobs of MP3 and AAC: the worker, whose tables the DSP
holds, whose state it holds, refusals and retries.

- **State.** The DSP keeps each channel's overlap and filter rows between jobs. A cookie ties that
  state to one stream: another stream, a seek, a new overlay or a traffic channel restart it with
  the job's reset flag.
- **A job that can't run** (a traffic channel holds the XRAM, a timeout, an error): Helix's own
  synthesis runs the rest of that frame from the jobs, whose coefficients are Helix's
  (`mp3_synth_coefs()`).
- **Before each frame** the decoder asks the driver whether a job would run now (`dsp_mp3_granule()`
  without a job). If not, that frame and the 16 after it (0.4 s at 44.1 kHz) go through Helix alone
  (`MP3SetDsp()` without operations), and so does every frame for 16 frames after a refused job.
  Then the next frame asks again. The C model can't replace Helix there: a packet channel refuses
  jobs for seconds, and the model takes 14 ms per stereo granule in the EL71 emulator against the
  granule's 13.1 ms at 44.1 kHz.
- **Each switch hands the state over.** A granule's PCM depends on the two granules before it: the
  overlap reaches one back, the polyphase window 15 of its 18 slots further. A synthesis that began
  from zero would fade in over them, 26 ms of near silence at 44.1 kHz. So Helix, taking over, first
  runs the last two jobs, which the decoder keeps, and drops their PCM. When the DSP takes jobs
  again, or had its state restarted between two jobs, it gets the first two granules as usual, but
  their PCM is Helix's: the DSP then has the state for the third. What plays stays within 2 LSB of
  Helix alone. A refused granule costs the ARM three of Helix's, the DSP's return two.
- **Errors** other than a refused command (below) turn that codec's DSP path off until the DSP
  restarts. After two timeouts without a successful job in between, across DSP restarts, the codec
  stays on the ARM until the phone reboots (`dsp: MP3 on ARM until reboot`): one recovery is tried,
  and repeated interruptions of PCM playback are bounded.

## Direct output

Used with a Bluetooth SBC headset, whose encoder takes the DSP's sound. The phone's own speaker and
headset use it only with `audio.dsp_decoders = 4` or `2`, for tests: the FIFO holds 25 ms, too little for
a phone that is busy, and it saved no CPU there (["The output's queue"](audiod.md#the-outputs-queue)).

audiod plays a seekable MP3 at 16, 22.05, 24, 32, 44.1 or 48 kHz without its PCM ever reaching the
ARM: **no resampling, EQ, volume scaling or block copies there**. The conditions are an EQ that is
flat or that the DSP can run ([below](#direct-equalizer)), no beep pending and a DSP free for jobs.

- **The DSP's side.** After a job, the worker appends the granule's kept frames to a FIFO of 2,176
  words, starting where gapless trimming or a seek says (job words FROM and COUNT). A job marked
  SILENCE appends zeros instead; a frame that failed or changed channel count plays that way. For
  each block request the ARM writes how many FIFO words to take (shared 0x561) and counts a request
  (0x560). The worker, in the idle loop, copies them into the PCM buffer D:D6DB: stereo as it is,
  mono to both channels. It applies the gain, pads to 640 words with zeros, writes the request count
  back (0x562) and raises INT_TOMCU3. The ARM's line-3 interrupt sets flag 8, as the PCM path's
  refill does ([dsp-audio-el71.md](hw/dsp-audio-el71.md) fact 8).
- **Gain.** Shared 0x563 holds the target, Q14 with 0x4000 as unity, so full volume is exact.
  For each block the worker takes 1/512 of the distance to the target, truncated, as its step and
  moves the gain by it each frame. A block of 320 frames covers 5/8 of the way, without
  overshooting. Once the distance is under 512 (3 %) the gain jumps to the target. Even mute to
  full settles within five blocks, 36 ms at 44.1 kHz, without a click. audiod sends the same digital
  gain it would apply on the ARM, and the PMIC step as before. The stock has no DSP gain for media:
  DSET_SCAL isn't in the media graphs and its volume is the PMIC alone
  ([dsp-audio-el71.md](hw/dsp-audio-el71.md) facts 38–39, 54).
- **The ARM's side.** [pcm.c](../platform/dsp/pcm.c) tracks the FIFO's level: jobs add their
  frames, answers take them away. A request that finds less than a block while a job is in flight
  waits for that job. Otherwise it takes what there is and the rest of the block is silence,
  counted as an underrun or, while draining, as the tail. The decoder sends each granule with the
  frames to keep (`dec_set_direct()`). audiod's player queues the jobs beside its ring, counting
  frames without copying them, and its output thread hands them to the DSP in order.
- **Leaving it.** An unsupported EQ, a beep (not the key click, which is the PMIC's), a busy DSP
  (below) or a DSP error moves the playing track to the ARM path: a seek to the current position
  in the other mode, to the frame. The up to 127 frames the DSP holds for a headset's next SBC frame
  are taken back and played by the ARM (`dsp_pcm_bt_left()`). Its SBC analysis starts from the 72
  frames before them ([hw/bluetooth.md](hw/bluetooth.md#dsp-path-for-headset-playback)). Tracks
  opened later go direct again if the conditions hold; after an error,
  only once a track is opened by hand. During the last seconds of a track the decoder is already
  on the next one. A busy DSP or an error then takes it back to the track that plays, and the next
  one starts over; an EQ waits for the next track, and a beep is dropped. If the track can't go on,
  playback pauses with an error. A FLAC frame can fail after part of it was queued: the ARM goes on
  after that part. A Bluetooth headset that goes away doesn't move the track to the ARM: playback
  pauses ([bluetooth.md](bluetooth.md#audio)).
- **Rates.** At 16 to 24 kHz the stock's own profiles run the I2S at 32 kHz and the DSP converts
  ([dsp-audio-el71.md](hw/dsp-audio-el71.md) facts 52–53); FW89 sends those blocks at the file's
  rate. 8, 11.025 and 12 kHz (MPEG-2.5, pvmp3) stay on the ARM path: the emulator's capture of
  those rates is incomplete, so they aren't verified.
- **Sharing.** MP3, AAC and FLAC switch programs on demand. FLAC uses a smaller input window for
  direct playback to preserve both FIFO segments. Its predictor overlaps the upper dequantization
  table, so both synthesis codecs reload their tables after FLAC. A concurrent FLAC readback uses
  the ARM.

### While the DSP is busy with GSM

A packet channel (GPRS) holds the staging words the jobs go through
([dsp-memory-map.md](hw/dsp-memory-map.md) fact 28) and writes into the coefficients, the job and
the FIFO (fact 38), for as long as its session lasts; a traffic channel holds the XRAM (fact 26). A
job refused then moves the track to the ARM path as an EQ does, not as an error, and tracks opened
meanwhile take it too. At the same rate the stream doesn't stop (`dsp_pcm_direct_end()`): the FIFO
plays out, and the block request that empties it takes its last words and the rest of the block from
the ARM's first block. The gap is only the seek's decoding beyond what the FIFO holds (1088 stereo
frames, 25 ms at 44.1 kHz).

Over Bluetooth the output starts again after the seek. The headset has up to 250 ms of sound
([audiod.md](audiod.md)) and plays on meanwhile; if that isn't enough, the log's `gaps=` counts it.
`playback_test.py --output sbc --handover --gsm on` follows a tone through a GPRS attach: the headset
gets every sample once, at one level.

**Known limitation** of direct output on the phone's own outputs, which is off by default (mode 4): a
gap of about 31 ms when a packet channel starts (10 ms in the emulator's 32 kHz pipeline test). It fails the audiod test's correlation check when a PDCH
falls there. Two fixes are possible and not done: an early notice from layer 1 that a packet channel
is about to start, so that the ARM decoder runs before the switch; or running the jobs still queued
through the C model during the handover.

Other staging words don't let direct output run through a PDCH. With MIDI's words (0x5DB–0x6DA) or
shared words no stock mode writes (0x95B on, fact 37) the left channel gets bursts of noise around
12 kHz every 180 ms, because the packet mode writes into the job and the FIFO themselves (fact 38).
Moving those ranges needs about 5,200 words outside what the packet mode, a traffic channel and the
stock's audio write, and fact 25's free XRAM doesn't hold that.

### Rejected commands

About one transfer command in 30,000–48,000 comes back with the ID still in word 0 and the flag
already clear (`last=32:0020` in `fw89 dsp-info`): the DSP hasn't dispatched it yet, and the
interrupt request still will. Why the flag clears first is not known. The driver
([manager.c](../platform/dsp/manager.c)) then waits for the real reply (`late=`) instead of sending
anything over the pending command. A command still refused is sent again, a write only if the DSP's
words don't hold it yet and the job word only if the job isn't armed (`retries=`). A granule refused
even then is handled as any job that can't run ([above](#fallback-and-ownership)): the ARM
synthesizes the rest of that frame and the next 16. In direct output it ends direct output, and
playback goes on through the ring.

### Late answers

The worker answers from the idle loop, so heavy stock DSP work can delay an answer past the next
block request. The stock player never writes the buffer while flag 8 is still set: such a request is
left unanswered ([dsp-audio-el71.md](hw/dsp-audio-el71.md) fact 55, the same on the S75 and S68).
[pcm.c](../platform/dsp/pcm.c) does the same on both paths, and a request that came while an answer
was pending is dropped when that answer sets flag 8, counted as `pending=` in `fw89 dsp-info`.
Answering it would overwrite a block the DSP hasn't taken: exactly one block (320 frames) is
skipped, for example when a layer 1 cell search delays an answer. `direct_max_us` shows the longest
answer.

### Direct equalizer

For local 320-frame stereo output the worker filters the PCM buffer after gain and padding
([eq.asm](../dsp/mp3/eq.asm), shared by MP3, AAC and FLAC).

- Each active band runs once per channel with Q13 taps, two input and two output samples and a
  carried quantization residue. `out_dsp.c` converts the taps from Q28, checks stability and
  preserves the DC gain. A flat preset skips all passes.
- Changing presets restarts the output with clear histories.
- The EQ overlay excludes FIR interpolation and Bluetooth SBC analysis. Bluetooth with EQ,
  unsupported coefficients and non-native output use the ARM's EQ.
- The host DSP test compares consecutive blocks against an integer model, saturation included.

## Memory

| DSP words | Use |
| --- | --- |
| P:00C4–00C6 | the hook: a branch to the worker, then `callr` over the idle loop's `nop` |
| P:1EB1–1FBF | the worker and direct output's copy, resident until the DSP restarts |
| P:1A5E–1D63 | the job program, in the codec overlay shared with FLAC and AAC's job program |
| P:1E64–1EB0 | one of the EQ, FIR and the two SBC programs |
| D:0A00–12FF | overlap, two channels of 576 32-bit values |
| D:1300–22FF | filter rows, two channels of 32 × 32 32-bit values (a doubled ring) |
| D:2300–23D4 | scratch and job variables |
| D:2400–2A3F, D:7140–737F | direct output's FIFO (one ring of 2,176 words) |
| D:3100–39FF | coefficients, two channels of 576 32-bit values |
| D:3A00–3ABF | \|q\|^(4/3) for magnitudes 256–351, shared with AAC |
| D:6300–673F | \|q\|^(4/3) for 0–255, DCT and window column tables |
| D:6740–674D | job words (FROM, COUNT, PENDING, DONE), ring positions, FIFO and gain state |
| D:6750–6781, D:F400–F43B | EQ history and coefficients |
| D:F400–F558 | SBC tables, history and parameters for a headset ([hw/bluetooth.md](hw/bluetooth.md#dsp-path-for-headset-playback)) |
| D:6820–7127 | the job, then its PCM |
| D:F580–F97F | window, IMDCT and alias tables (YRAM) |
| D:D380–D55F | 480 staging words (shared), as for FLAC |
| D:D560–D564 | direct output's request, frame count, answer, gain and EQ pass count, for a headset SBC parameter sets (shared 0x560–0x564) |

The ranges are in [dsp-memory-map.md](hw/dsp-memory-map.md) facts 25–38. A traffic channel writes
parts of D:0A00–2A5F and D:30E3–3AC9 (fact 26): the driver stands aside while one is claimed and
reloads tables and state after the XRAM epoch changes. The packet mode's staging claim is
honoured as for FLAC (fact 28); it also covers the packet mode's writes into D:33FB–35EA,
D:70B1–70CC and D:722E–737F (fact 38).

[gen.py](../dsp/mp3/gen.py) assembles the worker, the job program and the hook and writes
[dsp_mp3_code.h](../platform/dsp/dsp_mp3_code.h) and the C model's
[tables](../services/audiod/decoder/src/mp3_synth_tables.h). `--check` compares the committed
files; `--container FILE` also writes all records for the Teakra test.

## Tests

- `dsp.mp3_teakra` (host, with `dsp/tools/build-teakra.sh` run) runs 400 random jobs (all block
  types, mixed blocks, both paths, mid/side, extreme values) through the DSP program in Teakra
  and compares the PCM with the C model. Then it runs direct output, stereo and mono: random
  jobs and silence with random trims, full and partial requests, random gains. The blocks must
  equal the model's synthesis through the FIFO with the gain ramp, word for word.
- [Host decoder tests](../test/host/audio/test_decoders.py) `Mp3Dsp` decode every MP3 fixture
  with Helix and the model as the DSP ([mp3model.c](../test/host/audio/mp3model.c)): at least
  80 dB against FFmpeg (80.7–82.9 dB measured; pvmp3 83.5–87.5 dB). With refused jobs, seeks and
  another stream's jobs in between (`pcmdec -M`, `-L`) the PCM must stay within 2 LSB of Helix alone.
  `test_direct` (`pcmdec -X`): the frames each granule plays must be the PCM the decoder gives
  otherwise, after seeks too. `audiod.render`'s `test_direct` plays MP3s through audiod's player
  with the model as the DSP: word for word the ARM path's output at full volume and after a seek,
  the same level at volume 12, 22.05 kHz at 22.05 kHz, and an EQ, a beep or a busy DSP (`--unready`)
  during the play moving the rest to the ARM path from the output's position.
- [The emulator test](../test/emu/mp3_dsp_test.py) (`--board el71` with `FW89_FULLFLASH_EL71`)
  decodes 1 s 44.1 kHz stereo and 16 kHz mono tones on the phone and requires the PCM of the same
  Helix build and model under qemu-arm, with every granule done by the DSP; checks the automatic
  choices; times `pvmp3`, `helix-mp3` and `mp3-dsp`; and plays the stereo tone through audiod.
  That play must be direct output: no PCM block or readback through the ARM. A 22.05 kHz mono MP3
  must play at 22.05 kHz, clean. A tone at volume 20 then 12 must drop by the same amount with
  direct output as on the ARM path. The emulated graph doesn't give two files the same level: a WAV
  and an MP3 of the same tone come out 1.1 dB apart, so compare one file on both paths.
- `aac_dsp_test.py --handover mp3` ([aac-dsp.md](aac-dsp.md)) plays a tone with readback while the
  packet channel takes the DSP and gives it back: every 4 ms must be within 1 dB of the median.
- `fw89 dsp-info` shows pcm `direct=` (blocks answered from the FIFO), `direct_max_us=` (the
  longest answer) and `direct_gain=`, and mp3 `readback=` and `direct=` (jobs). `fw89 audio
  status` ends with `direct=1` while direct output plays, and `fw89 audio stats` with `direct=`
  (frames).
- On a debug image `fw89 decode FILE --backend mp3-dsp --time` gives `dsp_frames` (jobs),
  `dsp_refused`, `dsp_us` (time in the driver), `dsp_run_us` (time waiting for jobs, the ARM idle)
  and `max_slice_us` (the longest job). `fw89 dsp-info` shows the counters since the last reset.

## Measurements

All of this is from the emulator, not measured on hardware. How to measure on a phone:
[dsp-phone-bench.md](dsp-phone-bench.md).

Teakra counts about 120,000 DSP instructions for a mono granule and 238,000 for a stereo one,
about 9.1 million per second of 44.1 kHz stereo: 7 % of the DSP's 138.67 MHz.

EL71 emulator, 1 s 44.1 kHz stereo at 128 kbit/s decoded with readback, GSM off:

| Backend | `us` | Waiting for the DSP | ARM time |
| --- | ---: | ---: | ---: |
| pvmp3 | 100,000 | – | 100 ms |
| helix-mp3 | 80,000 | – | 80 ms |
| mp3-dsp | 190,000 | 137,500 | about 52 ms |

The ARM time of `mp3-dsp` is `us` minus the wait, which includes about 24 ms of transfers. The
emulator's DSP doesn't run at the hardware's speed, so the wall time says nothing about the phone.

ARM time while playing through audiod, EL71 emulator, GSM off, volume 12: `cpu-info`'s running
time over 12.8 s of a 20 s music-like MP3 (a chord with noise bursts), so it includes the idle
system's own work:

| Path | 44.1 kHz, 128 kbit/s | 22.05 kHz, 64 kbit/s |
| --- | ---: | ---: |
| direct output, flat EQ | 7.2 % | 4.6 % |
| readback, flat EQ (`audio.dsp_decoders = 3`) | 9.3 % | 9.3 % |
| Helix alone (`audio.dsp_decoders = 0`) | 12.8 % | 24.1 % |
| readback, EQ on the ARM | 14.2 % | 14.1 % |

These were measured without the emulator's memory timing, which makes a transfer to the DSP's shared
memory as cheap as one to the cache. With it (`PMB887X_MEMORY_TIMING=1`), output and decoder thread
together took 25 % with direct output, 36 % with readback and 25 % with Helix for a 320 kbit/s MP3, and
27, 34 and 24 % for AAC: direct output saves nothing on the phone's own outputs.

At 22.05 kHz the ARM paths also resample to 44.1 kHz; direct output doesn't. Direct output with the
EQ on the DSP was not measured. The DSP was busy for 1.96 s (44.1 kHz) and 0.99 s (22.05 kHz) of
each 12.8 s with direct output.
