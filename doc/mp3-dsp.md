# MP3 synthesis on the TeakLite DSP

## What runs where

On EL71, E71, S75 and S68 the `mp3-dsp` backend sends the output of hybrid
synthesis to FW89's TeakLite code. **Frequency inversion, the 32-point DCT
and the polyphase synthesis window** run there. Automatic playback uses
ARM decoding with [DSP interpolation](video-audio-dsp.md) where it saves
ARM time. Select `mp3-dsp` by name or set `audio.dsp_decoders=2` in a
debug build to try DSP synthesis on files and video. Setting `0` disables
FW89 codec and filter commands. The stock DSP still
plays the audio. The [DSP investigation](research/dsp.md) found no verified
stock MP3 decoder entry point.

[dec_mp3.c](../services/audiod/decoder/src/dec_mp3.c) and PacketVideo's pvmp3
handle frame sync, gapless trimming, seeks, the bit reservoir, Huffman
decoding, requantization, stereo, reordering, alias reduction, IMDCT and
overlap-add on ARM. ARM receives interleaved PCM for audiod's resampling,
EQ and volume control. Select `pvmp3` for all-ARM decoding. The [earlier ARM
profile](spikes/T5.1d-next.md) attributed 6.5 million of 14.2 million
instructions per second of 44.1 kHz stereo playback to DCT and window
together. Transfers, interrupts and wakeups still cost ARM time.

## One channel granule

1. [pvmp3](../third_party/codecs/pvmp3/src/pvmp3_poly_phase_synthesis.cpp)
   supplies 32 subbands of 18 samples. With the normal flat equalizer the
   [driver](../platform/dsp/mp3.c) transposes directly into shared RAM,
   six slots at a time, newest first. Steady state transfers 1,152 input
   words per channel granule. The old window-only implementation uploaded
   2,112 words, including 15 slots of transformed history.
2. [Command 59](../dsp/mp3/dct.asm) handles three slots per call. It saves
   the old DCT row before replacing it, negates odd subbands at odd times,
   splits the 32 values into two 16-point transforms and merges them. The
   input address identifies the time parity. Each term reloads as a signed
   32-bit word. Even the largest shifted difference, (2³² − 1) × 8,
   fits a 36-bit accumulator. The six inner split factors use Q27.
   [gen.py](../dsp/mp3/gen.py) reproduces the ARM decoder's float-rounded
   scales and packs signed halves with a carry on a negative low word.
3. Command 55 takes the two DCT row addresses and one output address per
   slot. The 17 even and 16 odd rows are contiguous within their groups.
   IRQ2 can submit the next command after checking acknowledgement and
   modem claims. Six two-slot commands produce 384 PCM samples, then three
   more produce 192. The full granule therefore takes 15 DSP commands in
   five groups, excluding program and coefficient loads.
4. [The kernel](../dsp/mp3/window.asm) sums 16 taps per sample. It reads a
   DCT value from XRAM and a coefficient from YRAM in parallel. The even
   and odd DCT row pointers advance by one row per pair of taps. Each tap
   uses four 16-bit multiplies to take the signed high half of a 32-bit
   DCT value times a Q30 coefficient. Start the sum at 32, shift right by six
   and saturate to signed 16-bit PCM. [The tap table](../platform/dsp/mp3_window.h)
   expands pvmp3's symmetries once per load. The DSP reads each coefficient
   as two signed halves. Add bit 15 of the low half to the high half on upload
   to preserve the exact value. The DCT low half stays unsigned.
   Folding signs into the coefficients can change the result by one PCM
   unit compared with the original ARM window.
5. A successful granule publishes a ticket for one of two DSP history
   banks. ARM retains the raw granule. If a ticket was evicted or a command
   fails, ARM reconstructs the previous 15 DCT rows, corrects the current
   granule's signs and overwrites **all 576 samples**. After ARM playback,
   the next DSP granule uploads 15 transformed rows once. Seeking clears
   the ticket and history. Temporary modem claims allow a retry. Transport
   errors disable the DSP path until restart.

Once output starts, the player asks the decoder for low latency whenever
the PCM ring is less than half full. The MP3 backend then runs the next
chunk on the ARM and tries the DSP again when the buffer recovers. Initial
prefill still uses the DSP. These chunks bypass the driver entirely. Its fallback
counter covers only granules submitted to the driver. The standalone
`fw89 decode` command has no playback deadline and attempts every granule.

## Memory and ownership

| DSP words | Use |
| --- | --- |
| P:1A5E–1CF0 | 659 words for command 59 in the codec overlay |
| P:1EB1–1EF0 | 64 program words after the video interpolation kernel |
| P:1FE8–1FE9 | command 55 branch, installed last |
| P:1FF0–1FF1 | command 59 branch |
| D:0A00–123F | first bank of 33 DCT rows |
| D:1240–12FF | DCT butterfly, merge and input scratch |
| D:1300–133F | two DCT column offsets per output phase |
| D:1340–1B7F | second bank of 33 DCT rows |
| D:F580–F5DF | 48 DCT scales |
| D:F600–F9FF | 512 Q30 coefficients split into signed 16-bit halves |
| D:D380–D55F | 480 staging words, reused for output |

The DCT program reloads on first use and after another codec replaces the
overlay. The window stays resident until DSP restart. Codecs share the
codec lock, completion semaphore, staging area and XRAM. Loading FLAC, a
voice channel claiming XRAM or a DSP restart invalidates MP3 history and
coefficients. The driver
checks the XRAM epoch at each transfer and on completion and acquires the
staging words separately for each upload and group. A pending packet channel
claim stops the group at the next command boundary
([memory map](hw/dsp-memory-map.md), facts 21, 26–29 and 32–34).

Regenerate the [window](../platform/dsp/dsp_mp3_code.h) and
[DCT](../platform/dsp/dsp_mp3_dct.h) images with
`python3 dsp/mp3/gen.py`. Use `--check` to verify it against the assembly.

## Reproducing the checks

- [Host decoder tests](../test/host/audio/test_decoders.py) exercise a
  [64-bit reference](../test/host/audio/mp3model.c), including partial
  refusals and seeks. The 14 short fixtures measured 82.49–86.19 dB SNR
  against FFmpeg at zero lag (80 dB required).
- [The emulator test](../test/emu/mp3_dsp_test.py) runs with
  `python3 test/emu/mp3_dsp_test.py --board el71` and the corresponding
  `FW89_FULLFLASH_EL71`. It compares PCM SHA-256 with that reference under
  qemu-arm because the ARM assembly DCT rounds differently from host C++.
  The 44.1 kHz stereo and 16 kHz mono streams require 160 and 30 channel
  granules respectively, with no refusals. GSM is off for this comparison.
  The test then plays the stereo tone through audiod and checks the capture.
  The original EL71 kernel at two slots per command gave correct hashes and zero PCM underruns,
  yet audible phase jumps reduced the worst 20 ms sine purity to 0.002.
  One slot restored it to 0.9968. The shorter paired-load kernel now
  finishes two slots in about 9,300 DSP instructions and passes the same
  test with nine window commands per granule ([measurements](spikes/mp3-window.md)).
- On a debug image, run `fw89 decode FILE --backend mp3-dsp --time` and
  `fw89 decode FILE --backend pvmp3 --time`. Omit `--time` for a PCM hash.
  For MP3 the fields `dsp_frames` and `dsp_refused` count channel granules.
  `dsp_us` includes staging and waiting, `dsp_run_us` covers the DCT and window
  commands and `max_slice_us` is the longest group including wakeup.
  Each decode resets the counters. During normal playback compare two
  `fw89 dsp-info` readings for MP3 granules, fallbacks, errors, slices and
  elapsed microseconds. PCM counters alone only prove delivery.

## Measurements and remaining work

The [earlier window-only tests](spikes/mp3-window.md) cover the original
EL71 and E71 kernels. On the combined kernel, each one-second 44.1 kHz
stereo test requires 2,400 commands and the 16 kHz mono test requires 450.
The following debug emulator runs used memory timing, GSM off and a warm
timing pass. Each board matched both reference PCM hashes and played the
997 Hz speaker test without gaps. Times include command waits.

| Board | ARM stereo ms | DSP stereo ms | Minimum 20 ms purity |
| --- | ---: | ---: | ---: |
| EL71 | 230 | 640 | 0.9966 |
| E71 | 220 | 640 | 0.9964 |
| S75 | 230 | 640 | 0.9964 |
| S68 | 240 | 650 | 0.9965 |

An EL71 run alternating the host fixtures `mp3_vbr_48k_st.mp3`,
`flac_16_44k_st.flac`, `mp3_mpeg25_8k_mo.mp3`, the same FLAC and the first
MP3 again produced identical hashes on repeats and zero refusals. Both
MP3 files matched the reference. The compact boards keep FLAC on ARM.

On EL71, transposing straight into the input window brought the stereo
time down from 730 to 640 ms. A separate randomized comparison with
`pvmp3_dct_16_gcc.s` under qemu-arm matched all 262,144 outputs over
8,192 rows, including both inversion parities. Teakra counted up to
3,032 instructions for one row with history. The firmware emulator
checks the narrower 36-bit accumulator implementation.

Real-time EL71 file playback with the speaker, memory timing on and
GSM off used a 10 s tone with 250 ms of silence on each side. Two runs
per backend in ARM, DSP, DSP, ARM order gave the following whole-phone
busy times from `fw89 cpu-info`. Both paths had zero underruns. The
lowest 20 ms sine purity across the eight captures was 0.99646.

| MP3 | ARM synthesis and filtering (ms) | DSP synthesis and ARM filtering (ms) |
|---|---:|---:|
| 44.1 kHz stereo | 4,226 / 4,144 | 5,823 / 5,836 |
| 16 kHz mono | 3,286 / 3,102 | 3,437 / 3,481 |

The 16 kHz file needs interpolation to 32 kHz. Moving just the filter to
the DSP reduced ARM busy time to 2,800 / 2,810 ms. For a 22.05 kHz stereo
file, ARM filtering took 5,375 / 5,404 ms and DSP filtering took
4,473 / 4,460 ms. The minimum buffered audio stayed above one second.

A separate EL71 headset test used 12-second 160×120 MPEG-4 clips at
15 fps with memory timing enabled. The figures are total ARM running
milliseconds from `fw89 cpu-info` around playback. The automatic path can
use DSP interpolation on the 16 kHz feed. The forced paths still switch
to ARM on low reserve or a modem claim, so the number of completed DSP
granules varies. Both final clips had continuous tones and zero PCM
underruns.

| Audio | Automatic | Forced window only | Forced DCT and window before direct transpose | Final forced | Final DSP granules |
| --- | ---: | ---: | ---: | ---: | ---: |
| 16 kHz mono | 9,434 | 9,842 | 10,323 | 9,867 | 219 |
| 44.1 kHz stereo | 10,733 | 11,842 | 11,753 | 11,552 | 912 |

This is why automatic video retains ARM synthesis. Validate CPU time,
repeated samples and long playback on hardware, including calls and packet
traffic, before changing that policy.

### What it would take to move hybrid synthesis

[Layer III hybrid synthesis](../third_party/codecs/pvmp3/src/pvmp3_imdct_synth.cpp)
uses long, start, stop, short and mixed blocks. A DSP implementation needs
both the 18- and 6-point transforms with PacketVideo's fixed-point
rounding, window tables, overlap-add and draining of unused subbands.
The overlap alone costs 32 × 18 × 2 words per channel, or 2,304 stereo
words. The two DCT banks and scratch already occupy D:0A00–1B7F. Only
351 program words remain between the DCT and P:1E50 in the shared
overlay. Extending into another range would require confirming its
availability during PCM and modem activity on all four boards.

A useful next design needs a way to keep overlap resident while retaining
enough ARM state to recover from a mid-granule refusal. Copying the overlap
back and forth, or replacing a program on every granule, risks losing
more time than the transform saves. Benchmark with short-block transients,
seeks, mixed blocks and forced mid-stream recovery, alongside the steady
tones above. The bitstream parser and spectral stages would still remain.
