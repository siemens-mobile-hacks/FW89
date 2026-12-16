# MP3 decoding on the EL71 DSP

## What runs where today

FW89 plays MP3 through the DSP. The ARM decodes the compressed stream.
[dec_mp3.c](../services/audiod/decoder/src/dec_mp3.c) handles frame sync, seeking,
gapless trimming and damaged frames. It calls PacketVideo's `pvmp3_framedecoder`
once per frame. The ARM audio service processes the PCM, including resampling,
equalization and volume, and sends it to the DSP for playback.

[The DSP investigation](research/dsp.md) found no verified MP3 decoder entry
point in the stock DSP. The stock firmware also decodes MP3 on the ARM.
The command names in the chip manual alone do not establish MP3 support.

The EL71 emulator run of [audiod_test.py](../test/emu/audiod_test.py) on this
branch played a three-minute MP3 to completion with 24,807 PCM blocks, 24,818
requests and zero underruns. The test compares the DSP counters before and
after playback. These counters demonstrate PCM delivery. They cannot tell
which processor decoded the MP3.

## First candidate for offload

Move polyphase synthesis to the TeakLite DSP. This is the final calculation
that converts subband samples to PCM. It is a bounded first step toward DSP
decoding. A complete decoder would also need to handle the bit reservoir,
Huffman decoding, requantization, stereo processing, reordering, alias reduction
and the inverse modified discrete cosine transform (IMDCT), among other steps.
There is no demonstrated memory or timing budget for all of those stages.

The [earlier profile](spikes/T5.1d-next.md) measured 14.2 million ARM instructions
per second of 44.1 kHz stereo MP3 under qemu-arm. The 32-point cosine transform
and synthesis window used 6.5 million of those instructions (46%). That is the
work available to move. The net saving depends on transfer, command, interrupt
and scheduling costs. Each second of stereo audio would move roughly 265,000
16-bit words, counting 32-bit inputs and 16-bit outputs.

## What to measure first

[D55](decisions.md#d55-flac-on-the-dsp-t51d) calls for handset measurements
before the next DSP decoder. Start on an EL71 with a debug build. Use the
same audio, sample rate, output route and CPU clock for comparisons.

1. Record a baseline with `fw89 decode FILE --backend pvmp3 --time` and normal
   playback. Record ARM busy time separately from elapsed time. Capture
   `fw89 dsp-info` before and after playback.
2. Use the existing FLAC path to measure the command cost. Compare the same
   16-bit stereo FLAC with `--backend flac-dsp` and `--backend dr_flac` under
   `fw89 decode FILE --backend NAME --time`. Collect the slice counts and
   timings from `fw89 dsp-info`. Run without `--time` to compare PCM hashes.
3. Instrument shared-memory copies and command round trips separately. Vary
   transfer size to estimate the cost per word and fixed cost per command.
   Include interrupt handling and wakeups. Estimate the cost at the MP3 data
   rate above and verify the estimate against a prototype before enabling it.
   Emulator wall time cannot establish these handset costs.

## Implementation and acceptance

- Add a narrow hook at `pvmp3_poly_phase_synthesis` after the IMDCT in
  [pvmp3_framedecoder.cpp](../third_party/codecs/pvmp3/src/pvmp3_framedecoder.cpp).
  Keep the original ARM implementation available and record the vendor change
  in the codec provenance. Return PCM to audiod to preserve its processing.
- Validate a fixed-point C model first. Each step takes 32 subband samples
  and produces 32 PCM samples per channel. Preserve the precision of 32-bit
  samples multiplied by 16-bit coefficients, including rounding and clipping.
  Compare aligned output with FFmpeg at zero lag and require at least 80 dB
  signal-to-noise ratio, as in the [decoder tests](audiod-decoders.md).
- Assemble and size the DSP routine. The [generated FLAC image](../platform/dsp/dsp_flac_code.h)
  occupies 963 words starting at P:1A5E. P:1E21–1FBF leaves 415 words before
  the command table. The earlier synthesis estimate is 200–300 program words
  and about 6 K data words. Verify both against the actual assembled code,
  current routes and [memory map](hw/dsp-memory-map.md), especially facts 26–28.
- Use short commands. A running command delays PCM interrupts. Measure maximum
  slice duration and check for repeated output as well as underruns. Respect
  GSM voice and packet-data claims on XRAM and shared staging memory. The
  [FLAC implementation](../platform/dsp/flac.c) illustrates the sharing rules.
- Preserve per-channel filter history across commands. On contention, timeout
  or DSP reset, restore the matching ARM state or rebuild it by decoding from
  a safe pre-roll point. Test seeks, track changes, mono and stereo, variable
  bit rates, damaged frames, calls and packet data.
- Add separate counters for DSP synthesis blocks, ARM fallbacks and failures.
  Repeat the long playback test with offload enabled and disabled. Confirm
  correct audio, no new glitches and lower ARM busy time on the handset.
  Check the memory layout and timings independently on other boards.
