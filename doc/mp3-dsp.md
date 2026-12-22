# MP3 synthesis on the TeakLite DSP

## What runs where

On EL71, E71, S75 and S68 the `mp3-dsp` backend is the automatic choice for MPEG-1 and MPEG-2
layer III (D108). [Helix](../third_party/codec-helix) runs on the ARM for the bitstream: side
information, scale factors and Huffman decoding. Each granule then goes to the DSP as one job.
The DSP does **dequantization, mid/side stereo, alias reduction, the IMDCT with overlap-add,
frequency inversion, the 32-point DCT and the polyphase window**, and returns 16-bit PCM. The
approach is that of the
[cx75_helix_decoder](https://github.com/siemens-mobile-hacks/patches-src/tree/main/cx75_helix_decoder)
patch for the CX75: the owner measured its ARM load on hardware at 8.0 % instead of 25.8 % for
128 kbit/s MP3. That patch has no licence, so FW89 reimplements the approach and copies none of
its code. MPEG-2.5 stays on PacketVideo's `pvmp3`, because Helix needs a 12-bit sync word (D106).
`helix-mp3` (Helix alone, on the ARM) and `pvmp3` can still be chosen by name. Setting
`audio.dsp_decoders=0` in a debug build turns FW89's DSP decoders off.

[dec_mp3.c](../services/audiod/decoder/src/dec_mp3.c) does the framing, gapless trimming and
seeking as for the other backends. [mp3_helix_dsp.c](../services/audiod/decoder/src/mp3_helix_dsp.c)
plugs into Helix's `MP3SetDsp()` hooks (codec-helix dcc932e) and builds the jobs. With a supported
EQ, the PCM stays on the DSP and plays from there, as in cx75_helix_decoder: see
[Direct output](#direct-output). Otherwise it comes back to the ARM, so audiod's resampling, EQ
and beeps work as for every other format.

Video soundtracks (audiod feeds) take the readback path, never direct output. The owner decided
on 2026-12-18 that they keep the DSP synthesis although it saves no ARM time today: video_bench's
Xvid AVI with MP3 took 7,620 ms with it and 7,420–7,610 ms with Helix alone (D108). AAC-LC in
video follows the same rule.

## Why jobs and not commands

The earlier design ran the DCT and the window as short commands (55 and 59), each within the
DSP's command interrupt, which must stay short ([dsp-boot.md](hw/dsp-boot.md) fact 16). A second
of 44.1 kHz stereo took 2,400 commands, and the ARM kept the rest of the synthesis. It cost more
ARM time than it saved, so it was never automatic.

A job instead runs **from the stream's idle loop with interrupts enabled**
([dsp-boot.md](hw/dsp-boot.md) fact 26). Each pass of the loop calls FW89's worker at P:1EB1. The
worker returns at once unless the job word D:6740 holds the magic value 0x4D33. Otherwise it runs
the job program, clears the word, counts the job in D:6741 and raises INT_TOMCU2. PCM, command and
modem interrupts preempt the job as they preempt the idle loop, so a job may take milliseconds.
One granule takes one job and about ten transfers: the job in staging-sized chunks, the job
word, its readback, and the PCM. During the job the ARM thread sleeps on the codec semaphore
(100 ms timeout).

## One job

The format is in [mp3_synth.h](../services/audiod/decoder/include/audiod/mp3_synth.h): flags
(reset, dequantize, mid/side, stereo), then the block type, value count and segment count of each
channel, then the data.

- **Quantized path.** Helix's `dequantize()` hook passes the Huffman values with their
  segments, each one a run with one gain (`DequantChannel()`'s steps). When every magnitude is at
  most 351 and no segment could reach 2^28, the job carries 4-word segments (length, first output
  index with a stride-3 flag for short blocks, a Q14 fraction of the gain and a shift) and one word
  per value. The DSP dequantizes with a 256-entry |q|^(4/3) table in Q19 and applies mid/side.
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

The DSP keeps each channel's overlap and filter rows between jobs. A cookie ties that state to
one stream: another stream, a seek, a new overlay or a traffic channel restart it with the job's
reset flag. When the driver can't run a job (a traffic channel holds the XRAM, a timeout, an
error), `mp3_synth_run()` synthesizes the rest of that frame on the ARM from its own state.
Before each frame the decoder asks the driver whether a job would run now (`dsp_mp3_granule()`
without a job); if not, that frame and the 16 after it (0.4 s at 44.1 kHz) go through Helix's
own synthesis (`MP3SetDsp()` without operations), and so does every frame for 16 frames after a
refused job. Then the next frame asks again. **Each switch restarts the synthesis state**: the
overlap and the window's history start from zero (Helix's too), a transient of about two
granules. Transport errors other than a refused command (below) turn the DSP path off until the
DSP restarts. Unlike the earlier
design there is no low-reserve bypass during playback. A packet channel (GPRS) refuses jobs for
seconds at a time (its staging claim, below), and the C model alone can't keep up at 44.1 kHz:
14 ms per stereo granule in the EL71 emulator against the granule's 13.1 ms, while Helix decodes
a whole second on the ARM in 80 ms (Measurements). With the C model for every refused granule,
a 3 s PDCH during a 44.1 kHz MP3 on this path gave 529 ms of underruns in the audiod emulator
test.

## Direct output

With a supported EQ and no beep pending, audiod plays a seekable MP3 at 16, 22.05, 24, 32, 44.1 or
48 kHz without its PCM ever reaching the ARM. **The ARM does no resampling, EQ, volume scaling or
block copies** (D108).

- **The DSP's side.** The job program is unchanged. After a job, the worker appends the granule's
  kept frames to a FIFO of 2,176 words, starting where gapless trimming or a seek says (job words
  FROM and COUNT). A job marked SILENCE appends zeros instead; a frame that failed or changed
  channel count plays that way. For each block request the ARM writes how many FIFO words to take
  (shared 0x561) and counts a request (0x560). The worker, in the idle loop, copies them into the
  PCM buffer D:D6DB: stereo as it is, mono to both channels. It applies the gain, pads to 640
  words with zeros, writes the request count back (0x562) and raises INT_TOMCU3. The ARM's line-3
  interrupt sets flag 8, as the PCM path's refill does
  ([dsp-audio-el71.md](hw/dsp-audio-el71.md) fact 8).
- **Gain.** Shared 0x563 holds the target, Q14 with 0x4000 as unity, so full volume is exact.
  For each block the worker takes 1/512 of the distance to the target, truncated, as its step and
  moves the gain by it each frame. A block of 320 frames covers 5/8 of the way, without
  overshooting. Once the distance is under 512 (3 %) the gain jumps to the target. Even mute to
  full settles within five blocks, 36 ms at 44.1 kHz, without a click. audiod sends the same digital gain it would apply on the ARM, and the PMIC step
  as before. The stock has no DSP gain for media: DSET_SCAL isn't in the media graphs and its
  volume is the PMIC alone ([dsp-audio-el71.md](hw/dsp-audio-el71.md) facts 38–39, 54).
- **The ARM's side.** [pcm.c](../platform/dsp/pcm.c) tracks the FIFO's level: jobs add their
  frames, answers take them away. A request that finds less than a block while a job is in flight
  waits for that job. Otherwise it takes what there is and the rest of the block is silence,
  counted as an underrun or, while draining, as the tail. The decoder sends each granule with the
  frames to keep (`dec_set_direct()`). audiod's player queues the jobs beside its ring, counting
  frames without copying them, and its output thread hands them to the DSP in order.
- **Leaving it.** An unsupported EQ, a beep (not the key click, which is the PMIC's), a busy DSP
  (below) or a DSP error moves the playing track to the ARM path: a seek to the current position
  in the other mode. Tracks opened later go direct again if the EQ is supported; after an error,
  only once a track is opened by hand. During the last seconds of a track, when the decoder is
  already on the next one, the switch waits for that track.
- **Rates.** At 16 to 24 kHz the stock's own profiles run the I2S at 32 kHz and the DSP converts
  ([dsp-audio-el71.md](hw/dsp-audio-el71.md) facts 52–53); FW89 sends those blocks at the file's
  rate. 8, 11.025 and 12 kHz (MPEG-2.5, pvmp3) stay on the ARM path: the emulator's capture of
  those rates is incomplete, so they aren't verified.
- **What cx75_helix_decoder does instead.** It plays the PCM from the DSP too, but it reclocks the
  I2S itself for its nine rates (DCONF_2S's second divider and the PMIC rate code) and leaves the
  volume to the stock's PMIC steps; its own volume job does nothing. FW89 uses the stock's
  profiles and adds the DSP gain, because audiod's volume curve needs a digital part between
  the PMIC's 1.5 dB steps.
- **While the DSP is busy with GSM.** A packet channel (GPRS) holds the staging words the jobs go
  through ([dsp-memory-map.md](hw/dsp-memory-map.md) fact 28) and writes into the coefficients,
  the job and the FIFO (fact 38), for as long as its session lasts;
  a traffic channel holds the XRAM (fact 26). A job refused then moves the track to the ARM path
  as an EQ does, not as an error, and tracks opened meanwhile take it too. At the same rate the
  stream doesn't stop (`dsp_pcm_direct_end()`): the FIFO plays out, the block request that
  empties it takes its last words and the rest of the block from the ARM's first block, so the
  gap is only the seek's decoding beyond what the FIFO holds (1088 stereo frames, 25 ms at
  44.1 kHz). The same applies to an EQ or a beep. With the DSP busy, the first frames after the
  seek go through Helix (Fallback, above): a PDCH during the audiod emulator test's 32 kHz
  pipeline MP3 left a 10 ms gap, against 40 ms while the first refused frame went to the C
  model. The stock has nothing to hand over here: it decodes MP3 on the ARM and only writes PCM
  blocks. The owner accepted the gap, about 31 ms, as a known limitation (2026-12-18, D108); it
  still fails the audiod test's correlation check when a PDCH falls there. Two fixes are
  possible and not done: an early notice from layer 1 that a packet channel is about to start,
  so that the ARM decoder runs before the switch, or running the jobs still queued through the
  C model during the handover. Two other alternatives were measured
  and dropped. The C model on the ARM takes 14 ms per stereo granule in the EL71 emulator, more
  than the 13.1 ms a granule lasts at 44.1 kHz. Staging the jobs in MIDI's words 0x5DB–0x6DA
  instead gave the left channel bursts of noise around 12 kHz every 180 ms during a PDCH, and
  so did shared words no stock mode writes (0x95B on, fact 37). The cause is fact 38: the packet
  mode writes into the job and the FIFO, so no choice of staging words lets direct output run
  through a PDCH. Moving those ranges needs about 5,200 words outside what the packet mode, a
  traffic channel and the stock's audio write, and fact 25's free XRAM doesn't hold that.
- **Sharing.** MP3, AAC and FLAC switch programs on demand. FLAC uses a smaller
  input window for direct playback to preserve both FIFO segments. Its predictor
  overlaps the upper dequantization table, so both synthesis codecs reload their
  tables after FLAC. A concurrent FLAC readback still uses the ARM.
- **Rejected commands.** About one transfer command in 30,000–48,000 came back with the ID
  still in word 0 and the flag already clear, in 3-minute plays (`last=32:0020` in `fw89
  dsp-info`): the DSP hadn't dispatched it yet, and our interrupt request still would. Why the
  flag cleared first is not found. The driver ([manager.c](../platform/dsp/manager.c)) then waits
  for the real reply (`late=`) instead of sending anything over the pending command. A command
  still refused is sent again, a write only if the DSP's words don't hold it yet and the job
  word only if the job isn't armed (`retries=`). A granule refused even then goes to the ARM
  path alone, and the next one goes to the DSP again; before, one refusal turned DSP MP3 off
  until the DSP restarted.
- **Late answers.** The worker answers from the idle loop, so heavy stock DSP work can delay an
  answer past the next block request. The stock player never writes the buffer while flag 8 is
  still set: such a request is left unanswered ([dsp-audio-el71.md](hw/dsp-audio-el71.md) fact
  55, the same on the S75 and S68). [pcm.c](../platform/dsp/pcm.c) does the same on both paths,
  and a request that came while an answer was pending is dropped when that answer sets flag 8,
  counted as `pending=` in `fw89 dsp-info`. Before, FW89 asked for that block right after the
  first answer, the second answer replaced the first in D:D6DB before the stock player took it,
  and the audiod emulator test's 32 kHz stereo pipeline MP3 skipped exactly one block (320 frames)
  when a layer-1 FCCH/SCH sweep fell into it. `direct_max_us` shows the longest answer.

## Memory

| DSP words | Use |
| --- | --- |
| P:00C4–00C6 | the hook: a branch to the worker, then `callr` over the idle loop's `nop` |
| P:1EB1–1FBF | the worker and direct output's copy, resident until the DSP restarts |
| P:1A5E–1D63 | the job program, in the codec overlay shared with FLAC and AAC's job program |
| D:0A00–12FF | overlap, two channels of 576 32-bit values |
| D:1300–22FF | filter rows, two channels of 32 × 32 32-bit values (a doubled ring) |
| D:2300–23D4 | scratch and job variables |
| D:3100–39FF | coefficients, two channels of 576 32-bit values |
| D:3A00–3ABF | magnitudes 256–351, shared with AAC |
| P:1E64–1EAF | mutually exclusive EQ, FIR and SBC programs |
| D:6750–6781, D:F400–F43B | EQ history and coefficients |
| D:6300–673F | |q|^(4/3), DCT and window column tables |
| D:2400–2A3F, D:7140–737F | direct output's FIFO (one ring of 2,176 words) |
| D:6740–674D | job words (FROM, COUNT, PENDING, done count), ring positions, FIFO and gain state |
| D:6820–7127 | the job, then its PCM |
| D:F580–F97F | window, IMDCT, alias and gain tables (YRAM) |
| D:D380–D55F | 480 staging words (shared), as for FLAC |
| D:D560–D564 | direct output's request, frame count, answer, gain and EQ pass count (shared 0x560–0x564) |

The ranges are in [dsp-memory-map.md](hw/dsp-memory-map.md) facts 25–38. A traffic channel writes
parts of D:0A00–2A5F and D:30E3–3AC9 (fact 26): the driver stands aside while one is claimed and
reloads tables and state after the XRAM epoch changes. The packet mode's staging claim is
honoured as for FLAC (fact 28); it also covers the packet mode's writes into D:33FB–35EA,
D:70B1–70CC and D:722E–737F (fact 38).

[gen.py](../dsp/mp3/gen.py) assembles the worker, the job program and the hook and writes
[dsp_mp3_code.h](../platform/dsp/dsp_mp3_code.h) and the C model's
[tables](../services/audiod/decoder/src/mp3_synth_tables.h). `--check` compares the committed
files; `--container FILE` also writes all records for the Teakra test.

## Reproducing the checks

- `dsp.mp3_teakra` (host, with `dsp/tools/build-teakra.sh` run) runs 400 random jobs (all block
  types, mixed blocks, both paths, mid/side, extreme values) through the DSP program in Teakra
  and compares the PCM with the C model. Then it runs direct output, stereo and mono: random
  jobs and silence with random trims, full and partial requests, random gains. The blocks must
  equal the model's synthesis through the FIFO with the gain ramp, word for word.
- [Host decoder tests](../test/host/audio/test_decoders.py) `Mp3Dsp` decode every MP3 fixture
  with Helix and the model as the DSP ([mp3model.c](../test/host/audio/mp3model.c)): at least
  80 dB against FFmpeg (80.7–82.9 dB measured; pvmp3 83.5–87.5 dB), refusals and seeks.
  `test_direct` (`pcmdec -X`): the frames each granule plays must be the PCM the decoder gives
  otherwise, after seeks too. `audiod.render`'s `test_direct` plays MP3s through audiod's player
  with the model as the DSP: word for word the ARM path's output at full volume and after a seek,
  the same level at volume 12, the ARM path with a non-flat EQ, 22.05 kHz at 22.05 kHz, and an
  EQ, a beep or a busy DSP (`--unready`) during the play moving the rest to the ARM path from
  the output's position.
- [The emulator test](../test/emu/mp3_dsp_test.py) (`--board el71` with `FW89_FULLFLASH_EL71`)
  decodes 1 s 44.1 kHz stereo and 16 kHz mono tones on the phone and requires the PCM of the same
  Helix build and model under qemu-arm, with every granule done by the DSP; checks the automatic
  choices; times `pvmp3`, `helix-mp3` and `mp3-dsp`; and plays the stereo tone through audiod.
  That play must be direct output: no PCM block or readback through the ARM. A 22.05 kHz mono MP3
  must play at 22.05 kHz, clean. A tone at volume 20 then 12 must drop by the same amount with
  direct output as on the ARM path (the same MP3 with an EQ of +1 dB at 6 kHz only). Level 12's
  digital part is −1.9 dB, so a gain the DSP ignored would fail it. The emulated graph doesn't
  give two files the same level: a WAV and an MP3 of the same tone came out 1.1 dB apart, so the
  test compares one file on both paths.
- `fw89 dsp-info` shows pcm `direct=` (blocks answered from the FIFO), `direct_max_us=` (the
  longest answer) and `direct_gain=`, and mp3 `readback=` and `direct=` (jobs). `fw89 audio
  status` ends with `direct=1` while direct output plays, and `fw89 audio stats` with `direct=`
  (frames). `audio.dsp_decoders = 3` in a debug build's `fw89-test.cfg` keeps direct output off.
- On a debug image `fw89 decode FILE --backend mp3-dsp --time` gives `dsp_frames` (jobs),
  `dsp_refused`, `dsp_us` (time in the driver), `dsp_run_us` (time waiting for jobs, the ARM idle)
  and `max_slice_us` (the longest job). `fw89 dsp-info` shows the counters since the last reset.

## Measurements

Teakra counts about 120,000 DSP instructions for a mono granule and 238,000 for a stereo one,
about 9.1 million per second of 44.1 kHz stereo: 7 % of the DSP's 138.67 MHz.

EL71 emulator, 1 s 44.1 kHz stereo at 128 kbit/s, GSM off (emulated time, not hardware timing):

| Backend | `us` | Waiting for the DSP | ARM time |
| --- | ---: | ---: | ---: |
| pvmp3 | 100,000 | – | 100 ms |
| helix-mp3 | 80,000 | – | 80 ms |
| mp3-dsp | 190,000 | 137,500 | about 52 ms |

The ARM time of `mp3-dsp` is `us` minus the wait, which includes about 24 ms of transfers. How
fast the emulator runs the DSP isn't how fast the hardware does, so the wall time says nothing
yet. Measure on hardware with `dsp-bench` and playback CPU load before changing anything else.

ARM time while playing through audiod, EL71 emulator, GSM off, volume 12: `cpu-info`'s running
time over 12.8 s of a 20 s music-like MP3 (a chord with noise bursts), so it includes the idle
system's own work:

| Path | 44.1 kHz, 128 kbit/s | 22.05 kHz, 64 kbit/s |
| --- | ---: | ---: |
| direct output (flat EQ) | 7.2 % | 4.6 % |
| DSP synthesis read back (`audio.dsp_decoders = 3`, before direct output) | 9.3 % | 9.3 % |
| Helix alone (`audio.dsp_decoders = 0`) | 12.8 % | 24.1 % |
| non-flat EQ: readback, EQ on the ARM | 14.2 % | 14.1 % |

At 22.05 kHz the ARM paths also resample to 44.1 kHz; direct output doesn't. The DSP was busy for
1.96 s (44.1 kHz) and 0.99 s (22.05 kHz) of each 12.8 s with direct output.

### Direct equalizer

For local 320-frame stereo output the worker filters the PCM buffer after
gain and padding. Each active band runs once per channel with Q13 taps,
two input and two output samples and carried quantization residue. The
driver checks stability and preserves DC gain during conversion from Q28.
Changing presets restarts the output with clear histories. A flat preset
skips all passes. The EQ overlay excludes FIR interpolation and Bluetooth
SBC analysis. Bluetooth with EQ, unsupported coefficients and non-native
output use the software pipeline. The filter is in dsp/mp3/eq.asm and is
shared by MP3, AAC and FLAC. The host DSP test compares consecutive blocks
against an integer model including saturation.
