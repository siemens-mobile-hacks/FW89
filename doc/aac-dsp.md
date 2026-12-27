# AAC-LC synthesis on the TeakLite DSP

For a Bluetooth SBC headset FW89 decodes AAC-LC as it does MP3: Helix unpacks the bitstream on the
ARM, and the DSP does the rest. Everywhere else the ARM decodes alone
([audiod.md](audiod.md#the-outputs-queue)). This covers what is AAC's own; the worker, direct output
and the driver are MP3's ([mp3-dsp.md](mp3-dsp.md)).

## What runs where

On EL71, E71, S75, S68 and C81 the `aac-dsp` backend (ADTS) and `m4a-dsp` (MP4) take AAC-LC, and work as
plain Helix where the sound doesn't stay on the DSP. [Helix](../third_party/codec-helix) runs on
the ARM for the bitstream only: the ICS info, scale factors, TNS and stereo side information, and
Huffman decoding. Each frame's channel element then goes to the DSP as one job. The DSP does
**dequantization, mid/side and intensity stereo, TNS, the IMDCT, windowing and the overlap**, and
returns 16-bit PCM or plays it itself.

HE-AAC (SBR, parametric stereo) and ADIF stay on PacketVideo's `pvaac` (D106): `helix_open()`
refuses them, and the registry goes on to the next backend. `helix-aac`, `helix-m4a` (Helix alone,
on the ARM) and `pvaac` can still be chosen by name ([audiod-decoders.md](audiod-decoders.md)).

[dec_aac.c](../services/audiod/decoder/src/dec_aac.c) does the framing, the MP4 edit lists
(gapless trimming) and seeking, as for `helix-aac`.
[aac_helix_dsp.c](../services/audiod/decoder/src/aac_helix_dsp.c) plugs into Helix's
`AACSetDsp()` hooks and builds the jobs. The PCM stays on the DSP and plays from there
([direct output](mp3-dsp.md#direct-output)) or comes back to the ARM (`audio.dsp_decoders` 2 and 3).
Video soundtracks never play directly.

## One job

The format is in [aac_synth.h](../services/audiod/decoder/include/audiod/aac_synth.h). A 12-word
header holds the flags (reset, dequantize, stereo), and for each channel:
- the window word: sequence, shape, previous shape;
- the value or coefficient count, the segment count, the patch count and the TNS words;
- the stereo band count.

The data follows the header.

- **Quantized path.** Helix's `dequantize()` hook offers every channel element without PNS: its
  scale factor bands in window groups, its stereo bands and its TNS filters with their LPC
  coefficients. Pulses are already in the quantized values. Each band becomes a 3-word segment: its
  first coefficient and window count, its length, and the gain sf − 100. Each value becomes one
  word, sign and magnitude.
  - A magnitude above 351 is sent as a patch with its value, computed on the ARM
    (`aac_synth_big()`, an integer cube root).
  - A band whose gain is below −76 gives zeros and is left out; its patches stay.
  - The DSP dequantizes as 2^(gain/4) × q^(4/3): a q^(4/3) table in Q19, a Q14 fraction
    for gain mod 4 and a shift.
  - Then come mid/side and intensity stereo, as Helix's `StereoProcess()` orders them: the
    intensity factor 2^(−sf/4) as Q14 and a shift, with the sign. Then TNS: Helix's
    `FilterRegion()` with Q15 coefficients and a shift.
- **Coefficient path.** An element with PNS (codebook 13), a stereo element downmixed to mono, or
  one whose values could overflow is dequantized, stereo-processed and TNS-filtered by Helix on
  the ARM. `transform()` then passes the coefficients: an exponent for each 16 and 16-bit
  mantissas.

[aac_synth.c](../services/audiod/decoder/src/aac_synth.c) is the C model, and its operations and
their order are the DSP program's ([synth.asm](../dsp/aac/synth.asm)). The DSP's PCM equals it word
for word (Teakra, random and real jobs; the emulator, real streams).

The IMDCT is a DCT-IV of 1024 or 8 × 128 coefficients. It runs as a pre-twiddle by
exp(−iπ(k + 1/4)/M), a complex radix-2 FFT of M/2 and a post-twiddle by exp(−iπk/M). The
transform's input is shifted by a fixed exponent per block length (−1 long, +2 short), so full
scale leaves the FFT at 2^27. That gives 16 times headroom for the overlap's aliasing and coding
noise. A peak-based block exponent instead costs up to 21 LSB against Helix.

The windows are the sine and KBD windows of the standard, in Q15; they are computed by
[aac_tables.py](../dsp/aac/aac_tables.py). Each window sequence (long, start, eight short, stop)
is a template of runs: which half of which window, read forwards or backwards, added to a carry
for the overlapping short windows. One loop goes through them in chunks of 64.
The product t = y·w of a run is PCM with 11 fractional bits. Each run adds its rounding term
into t, or for the overlapping short windows into the carry that collects them, so the output
is one shift:
- The output for frames 0–1023 is PCM = sat16((t + 1024 + 4096·overlap) >> 11).
- The output for frames 1024–2047 is the next overlap, sat16((t + 2048) >> 12): 16 bits at half
  scale, one bit of headroom.

Against FFmpeg the model measures 78.5–79.0 dB on the LC fixtures (Helix 86.6–90.4 dB,
PacketVideo lower), at most 5 LSB. Against Helix it is within 6 LSB (PNS included);
`test_bounded_error` allows 8.
16-bit twiddles and windows cost most of it; the half-scale overlap costs 1.6 dB. The DSP's 36-bit
accumulators and its memory leave no room for wider ones.

## Fallback and ownership

As for MP3 ([mp3-dsp.md](mp3-dsp.md) "Fallback and ownership"):
- The DSP keeps each channel's 1024-sample overlap between jobs. A cookie ties it to one stream.
- A job that can't run (a traffic channel or the packet channel holds the DSP's words, a timeout,
  an error) is synthesized by `aac_synth_run()` on the ARM.
- A frame whose readiness probe fails, the 16 frames after it, and the 16 after a refused job go
  through Helix's own synthesis (`AACSetDsp()` without operations).
- Each switch hands the overlap over; without it half a frame is nearly silent (32 ms at 16 kHz).
  Helix's overlap and the model's differ only in scale. The DSP's isn't read back: a frame's overlap
  depends on that frame alone, so the ARM keeps the last job and runs it again. A job the DSP ran
  from a fresh overlap (after a switch, or because another stream used the DSP) gets the missing one
  added to its PCM on the ARM: the overlap enters the DSP's output shift as a whole number of PCM
  steps, so the result is the DSP's own unless it clips.
- A command refused with its ID still in word 0 waits for the real reply and is sent again, as
  in mp3-dsp.md "Rejected commands".

## Direct output

Each frame plays in two halves of at most 512 frames, so that a half fits the FIFO beside a block.
- The first half is the job: the worker runs it and appends frames [head, 512) of its PCM.
- The second half is the worker's APPEND mode (PENDING = 0x4133): it appends frames
  [512, 1024) of the same PCM, without a job.

Gapless trimming and seeks set head and the frame counts, as for MP3 granules. A frame that fails
plays silence. Everything else, the FIFO, the gain, leaving direct output and a busy DSP, is
MP3's ([mp3-dsp.md](mp3-dsp.md#direct-output)), with the same gap of about 31 ms when a packet
channel starts.

## Memory

| DSP words | Use |
| --- | --- |
| P:1A5E–1E60 | the job program, in the codec overlay shared with FLAC and MP3 (EQ, FIR or SBC code follows from 1E64) |
| P:1EB1–1FBF | MP3's worker, which runs AAC's jobs too |
| D:0A00–11FF | overlap, two channels of 1024 16-bit values |
| D:1200–19FF | channel 0's coefficients, 1024 32-bit values |
| D:1A00–2381 | sine and KBD short windows, q^(4/3), fractions, window templates, transform parameters |
| D:3100–38FF | channel 1's coefficients |
| D:3900–39FF | the carry of the short windows' overlap |
| D:3A00–3ABF | magnitudes 256–351, shared with MP3 |
| D:6300–66FF | the KBD long window |
| D:6700–673F | job variables |
| D:6820–7127 | the job, then its PCM (two channels of 1024, interleaved) |
| D:7020–711F | the window's products, inside the job's area |
| D:2400–2A3F, D:7140–737F | direct output's FIFO, as MP3's |

The ranges are in [dsp-memory-map.md](hw/dsp-memory-map.md) fact 39.
- The tables at D:1A00–23FF lie in FLAC's XRAM, so a FLAC frame makes the next AAC job reload them.
- The tables also overlap MP3's state and tables: the driver ([synth.c](../platform/dsp/synth.c))
  remembers whose tables the DSP holds and reloads them when the codec changes.
- A traffic channel's writes (fact 26: D:12F4–1963 in parts, 29AB–2A5F, 3A6B–3AC8) fall on
  channel 0's coefficients, which each job rewrites, on direct output's FIFO and on the q^(4/3)
  table for magnitudes 256–351 (D:3A00–3ABF); the overlap is clear of them. After an XRAM epoch
  change the driver restarts the state and reloads the tables.
- The packet mode's writes (fact 38) fall on channel 1's coefficients and the job, and its
  staging claim keeps jobs off the DSP meanwhile.

[gen.py](../dsp/aac/gen.py) assembles the job program and writes
[dsp_aac_code.h](../platform/dsp/dsp_aac_code.h) and the C model's
[tables](../services/audiod/decoder/src/aac_synth_tables.h).

## Tests

- `dsp.aac_teakra` (host, after `dsp/tools/build-teakra.sh`) runs random jobs and the jobs of a
  real stream through the DSP program in Teakra and compares the PCM with the C model. The
  random jobs cover both paths, all window sequences and shapes, patches, TNS, M/S and intensity
  stereo, and mono. The worker's append and APPEND modes are checked too.
- [Host decoder tests](../test/host/audio/test_decoders.py):
  - `AacDspAccuracy` holds aac-dsp to every decoder's checks against FFmpeg (75 dB).
  - `AacDsp` checks the bounded error against Helix, also across refused jobs (the hand-overs),
    seeks, direct output (`pcmdec
    -A 0 -X`: the halves play exactly the PCM the decoder gives otherwise), and a feed.
  - `pcmdec -A N -J FILE` writes the jobs for the Teakra test.
- [The emulator test](../test/emu/aac_dsp_test.py) decodes AAC-LC files on the phone and requires
  the PCM of the same Helix build and model under qemu-arm. It also checks the automatic choices,
  a played tone through direct output, the overlay switches between FLAC, MP3 and AAC, and
  decoding while the built-in cell's packet channel runs. With `--handover` a tone plays while the
  first packet channels take the DSP and give it back: no 4 ms may leave the tone's level by 1 dB.

## Measurements

ARM load while playing a 20 s stereo stream through audiod (EL71 emulator, debug image, GSM off;
`cpu-info` running time over 12 s, one run each, about ±1 point). The emulator's ARM takes 2–3 times
the phone's time, so only the ratios carry over:

| File | m4a-dsp, flat EQ (direct output) | m4a-dsp, readback, EQ on the ARM | helix-m4a |
|---|---:|---:|---:|
| 48 kbit/s, 22.05 kHz | 5 % | 14 % | 10 % |
| 64 kbit/s, 44.1 kHz | 6 % | 13 % | 10 % |
| 128 kbit/s, 44.1 kHz | 8 % | 15 % | 11 % |
| 256 kbit/s, 44.1 kHz | 10 % | 17 % | 12 % |

A video soundtrack (`video_bench.py` m4v-qvga-aac.mp4, 96 kbit/s stereo, 10 s) keeps the ARM busy
for 8254 ms with the DSP jobs and 7753 ms with `audio.dsp_decoders = 0` (another pair: 8212 and
8130 ms). So the jobs save nothing under video in the emulator: the readback and the waits cost what
the synthesis saves. Nothing here has been measured on a phone; measure before changing the choice
for video ([dsp-phone-bench.md](dsp-phone-bench.md)).
