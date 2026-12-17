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
plugs into Helix's `MP3SetDsp()` hooks (codec-helix dcc932e) and builds the jobs. The PCM comes
back to the ARM, so audiod's resampling, EQ and volume work as for every other format. This
differs from cx75_helix_decoder, which leaves the PCM on the DSP and plays it from there.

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
  most 255 and no segment could reach 2^28, the job carries 4-word segments (length, first output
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
error), `mp3_synth_run()` synthesizes the granule on the ARM from its own state. The next
granule tries the DSP again. **Each switch restarts the synthesis
state**: the overlap and the window's history start from zero, a transient of about two granules.
Calls and errors are rare enough for that. Transport errors turn the DSP path off until the DSP
restarts. Unlike the earlier design there is no low-reserve bypass during playback.

## Memory

| DSP words | Use |
| --- | --- |
| P:00C4–00C6 | the hook: a branch to the worker, then `callr` over the idle loop's `nop` |
| P:1EB1–1ECC | the worker, resident until the DSP restarts |
| P:1A5E–1D5C | the job program, in the codec overlay shared with FLAC and AAC |
| D:0A00–12FF | overlap, two channels of 576 32-bit values |
| D:1300–22FF | filter rows, two channels of 32 × 32 32-bit values (a doubled ring) |
| D:2300–23D4 | scratch and job variables |
| D:3100–39FF | coefficients, two channels of 576 32-bit values |
| D:6300–673F | |q|^(4/3), DCT and window column tables |
| D:6740–6743 | job word, job count, ring positions |
| D:6820–7127 | the job, then its PCM |
| D:F580–F97F | window, IMDCT, alias and gain tables (YRAM) |
| D:D380–D55F | 480 staging words (shared), as for FLAC |

The ranges are in [dsp-memory-map.md](hw/dsp-memory-map.md) facts 25–35. A traffic channel writes
parts of D:0A00–2A5F and D:30E3–3AC9 (fact 26): the driver stands aside while one is claimed and
reloads tables and state after the XRAM epoch changes. The packet mode's staging claim is
honoured as for FLAC (fact 28).

[gen.py](../dsp/mp3/gen.py) assembles the worker, the job program and the hook and writes
[dsp_mp3_code.h](../platform/dsp/dsp_mp3_code.h) and the C model's
[tables](../services/audiod/decoder/src/mp3_synth_tables.h). `--check` compares the committed
files; `--container FILE` also writes all records for the Teakra test.

## Reproducing the checks

- `dsp.mp3_teakra` (host, with `dsp/tools/build-teakra.sh` run) runs 400 random jobs (all block
  types, mixed blocks, both paths, mid/side, extreme values) through the DSP program in Teakra
  and compares the PCM with the C model.
- [Host decoder tests](../test/host/audio/test_decoders.py) `Mp3Dsp` decode every MP3 fixture
  with Helix and the model as the DSP ([mp3model.c](../test/host/audio/mp3model.c)): at least
  80 dB against FFmpeg (80.7–82.9 dB measured; pvmp3 83.5–87.5 dB), refusals and seeks.
- [The emulator test](../test/emu/mp3_dsp_test.py) (`--board el71` with `FW89_FULLFLASH_EL71`)
  decodes 1 s 44.1 kHz stereo and 16 kHz mono tones on the phone and requires the PCM of the same
  Helix build and model under qemu-arm, with every granule done by the DSP; checks the automatic
  choices; times `pvmp3`, `helix-mp3` and `mp3-dsp`; and plays the stereo tone through audiod.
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
