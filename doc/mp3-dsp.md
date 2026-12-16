# MP3 synthesis on the TeakLite DSP

## What runs where

FW89's `mp3-dsp` backend runs the polyphase synthesis **window** on the DSP.
This stage produces PCM from 32-point cosine transforms and the filter's
history. It runs on EL71, E71, S75 and S68 when `audio.dsp_decoders` is on.
[Video feeds](video-audio-dsp.md) normally use the DSP for interpolation
and keep synthesis on the ARM. The stock DSP still plays the audio. The [DSP investigation](research/dsp.md)
found no verified stock MP3 decoder entry point.

[dec_mp3.c](../services/audiod/decoder/src/dec_mp3.c) and PacketVideo's pvmp3
run on the ARM. They handle frame sync, gapless trimming, seeks, the bit
reservoir, Huffman decoding, requantization, stereo, reordering, alias
reduction, IMDCT and the 32-point cosine transform (DCT). The ARM receives
interleaved PCM for audiod's resampling, EQ and volume control. Select
`pvmp3` to run the window on the ARM too. That is also the default on
boards without the required DSP memory and when DSP decoders are disabled.

The [earlier ARM profile](spikes/T5.1d-next.md) attributed 6.5 million of
14.2 million instructions per second of 44.1 kHz stereo playback to the DCT
**and** window together. The fraction moved so far is smaller. A handset
measurement of ARM busy time including transfers and interrupts is still needed.

## One channel granule

1. [pvmp3's synthesis loop](../third_party/codecs/pvmp3/src/pvmp3_poly_phase_synthesis.cpp)
   computes 18 blocks of 32 DCT values. The optional stream callback also
   sees 15 previous blocks, newest first in memory. The ARM keeps this history.
2. [The driver](../platform/dsp/mp3.c) uploads the 2,112 16-bit words in
   five writes. It puts 17 even rows first and then 16 odd rows. Command 55
   takes two triples, one for each consecutive slot. Each triple specifies
   two DCT row addresses and an output address. The interrupt on line 2 can
   submit the next pair after checking the acknowledgement and modem claims.
   After six commands the decoder thread reads 384 samples into the correct
   PCM channel. Three commands produce the remaining 192 samples.
3. [The kernel](../dsp/mp3/window.asm) sums 16 taps per sample. It reads a
   DCT value from XRAM and a coefficient from YRAM in parallel. The even
   and odd DCT row pointers advance by one row per pair of taps. Each tap
   uses four 16-bit multiplies to take the signed high half of a 32-bit
   DCT value times a Q30 coefficient. Start the sum at 32, shift right by six
   and saturate to signed 16-bit PCM. [The tap table](../platform/dsp/mp3_window.h)
   expands pvmp3's symmetries once per load. The DSP reads each coefficient
   as two signed halves. Add bit 15 of the low half to the high half on upload
   to preserve the exact value. The DCT low half stays unsigned.
4. If any slice fails, pvmp3 recomputes **all 576 samples** for that channel
   on the ARM, overwriting partial output. It advances the same history once
   either way. A transport error disables further attempts until DSP restart.
   A temporary GSM claim permits retry with the next granule.

Once output starts, the player asks the decoder for low latency whenever
the PCM ring is less than half full. The MP3 backend then runs the next
chunk on the ARM and tries the DSP again when the buffer recovers. Initial
prefill still uses the DSP. These chunks bypass the driver entirely. Its fallback
counter covers only granules submitted to the driver. The standalone
`fw89 decode` command has no playback deadline and attempts every granule.

## Memory and ownership

| DSP words | Use |
| --- | --- |
| P:1EB1–1EF0 | 64 program words after the video interpolation kernel |
| P:1FE8–1FE9 | command 55 branch, installed last |
| D:0A00–123F | 33 DCT blocks of 32 signed 32-bit values |
| D:1300–133F | two DCT column offsets per output phase |
| D:F600–F9FF | 512 Q30 coefficients split into signed 16-bit halves |
| D:D380–D55F | 480 staging words, reused for output |

The code loads on first use after each DSP boot. FLAC and MP3 share the
codec lock, completion semaphore, staging area and XRAM. Using FLAC, a voice
channel claiming XRAM or a DSP restart invalidates the tap cache. The driver
checks the XRAM epoch at each transfer and on completion and acquires the
staging words separately for each upload and group. A pending packet channel
claim stops the group at the next command boundary
([memory map](hw/dsp-memory-map.md), facts 26–28 and 32).

Regenerate [the image](../platform/dsp/dsp_mp3_code.h) with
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
  test with nine commands per granule ([measurements](spikes/mp3-window.md)).
- On a debug image, run `fw89 decode FILE --backend mp3-dsp --time` and
  `fw89 decode FILE --backend pvmp3 --time`. Omit `--time` for a PCM hash.
  For MP3 the fields `dsp_frames` and `dsp_refused` count channel granules.
  `dsp_us` includes staging and waiting, `dsp_run_us` covers the window
  commands and `max_slice_us` is the longest group including wakeup.
  Each decode resets the counters. During normal playback compare two
  `fw89 dsp-info` readings for MP3 granules, fallbacks, errors, slices and
  elapsed microseconds. PCM counters alone only prove delivery.

The [EL71 and E71 measurements](spikes/mp3-window.md) include playback
captures, shared-memory reuse with FLAC, the three-minute UI test and a
memory-timed comparison of the interrupt, polling and rolling variants.
The DSP backend took longer to decode than the ARM in the emulator.

Before drawing conclusions about handset performance, compare busy time at
the same clock and output route, listen for repeated samples and check
underruns during long playback, calls and packet traffic. The next candidate
is moving the DCT if the hardware budget supports the extra code.

## Compact boards

S75 and S68 share the s75-0801 DSP personality. The MP3 window and
[AAC pre-rotation](aac-dsp.md) are enabled there. FLAC still runs on ARM. The [memory probes](hw/dsp-memory-map.md)
in facts 29 and 32 cover the MP3 workspace. The codec lock, completion IRQ,
packet-channel guard, power-cycle reload and automatic fallback apply to both
screen sizes.

With the original single-slot kernel, memory timing enabled and GSM off,
the S75 and S68 emulators produced
the reference PCM hashes for stereo 44.1 kHz and mono 16 kHz, with 160 and
30 channel granules respectively. The speaker test measured 997 Hz and zero
gaps, with purity 0.9965 on S75 and 0.9967 on S68. S75's stereo timing run
took 1210 ms with the DSP and 280 ms on ARM. These figures include transfers
and command waits. They are emulator results, not hardware speedups.

With the paired kernel, both compact emulators again matched the two
reference hashes. Each stereo decode ran 1,440 commands for 160 granules.
S75 took 520 ms with DSP synthesis and 230 ms on ARM. S68 took 540 ms
and 240 ms respectively. The captures measured 997 Hz with no gaps and
minimum 20 ms purity of 0.9964 on S75 and 0.9965 on S68. As above, this
used memory timing and GSM off.
