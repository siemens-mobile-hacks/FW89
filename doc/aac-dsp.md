# AAC pre-rotation on the TeakLite DSP

## Scope

FW89's `aac-dsp` backend handles ADTS, ADIF and the AAC feeds supplied by video.
`m4a-dsp` handles the same codec in an MP4/M4A container. Both use
[PacketVideo](../services/audiod/decoder/src/dec_aac.c) on the ARM and
[FW89 command 56](../dsp/aac/rotate.asm) on the DSP. This is a **partial**
AAC decoder on the DSP. Stock firmware uses an ARM AAC decoder too
([stock investigation](hw/dsp-aac-el71.md)).

The DSP performs up to 512 complex pre-rotations for each nonzero long inverse
modified discrete cosine transform (IMDCT). The ARM still parses the stream,
decodes Huffman data, applies inverse quantization, stereo tools and TNS,
normalizes coefficients, computes the FFT, performs post-rotation, windowing
and overlap-add, and handles SBR and parametric stereo. Short transforms
and all-zero spectra stay on ARM. The stock DSP plays the final PCM.

## Exact fixed-point arithmetic

[The optional per-stream hook](../third_party/codecs/pvaac/src/imdct_fxp.cpp)
is available in both output paths. For pair `i` the ARM normalizes the
coefficients at indices `2*i` and `1023-2*i` into signed 32-bit values
`x` and `y`. It passes PacketVideo's packed Q15 sine `s` and cosine `c`
unchanged. The two 32-bit results are

```
real =  floor(y*c / 65536) + floor(-x*s / 65536)
imag = -floor(x*c / 65536) - floor( y*s / 65536)
```

Each product uses unsigned low and signed high halves. Negating the
low-half product before the arithmetic shift preserves the negative
term's rounding. The ARM reconstructs the same peak mask while copying
the completed result from the existing FFT scratch buffer. No change to
the transform exponent, FFT inputs or overlap state is needed.

## Commands and fallback

- The 54 program words occupy P:1E50–1E85, immediately after the MP3 code.
  The driver writes the two-word branch at P:1FEA–1FEB last. It reloads
  lazily after DSP startup or wake. S75 and S68 share the compact personality
  ([memory map](hw/dsp-memory-map.md), facts 29 and 30).
- [The driver](../platform/dsp/aac.c) uses the codec lock, power hold,
  configuration pipe and completion interrupt 2 shared with FLAC and MP3.
  Each command borrows D:D380–D55F from the staging allocator and returns it
  before the next command. It uses no persistent XRAM.
- The two parameters are the number of pairs and the address of the first
  twiddle. Up to 80 pairs of 32-bit inputs precede the packed twiddles.
  Both results are zero when both inputs are zero. The ARM writes those
  results straight to scratch and packs the other pairs with their own
  twiddles. The DSP replaces each packed pair in place with its two 32-bit
  outputs. An 80-entry index (160 bytes) restores the original ordering.
  A channel with 512 nonzero pairs needs six full slices and one of 32
  pairs. That worst case at 44.1 kHz stereo moves about 441,000 16-bit
  words and issues 603 commands per second.
- If a command fails, the original coefficients are untouched. PacketVideo
  computes the whole pre-rotation on ARM. A staging conflict or a busy
  traffic channel permits retry on the next transform. A transport error
  disables offload until DSP restart. Once playback starts, audiod can
  bypass offload while it restores half a ring of PCM. Those blocks never
  enter the driver. The same safeguard protects [MP3](mp3-dsp.md).
- On debug builds, `audio.dsp_decoders = 0` in `/data/fw89-test.cfg` selects
  the ARM decoders. `fw89 decode FILE --backend pvaac` explicitly selects
  ARM for ADTS and ADIF.

## Verification

Run `python3 dsp/aac/gen.py --check` to verify the committed image against
the assembly. The [host test](../test/host/audio/test_decoders.py) compares
every PCM sample against PacketVideo through an independent
[64-bit model](../test/host/audio/aacmodel.c), including seeks and forced
failure after the first slice. The Teakra interpreter matched 25,920
randomized 32-bit results against direct products. A full slice ran 3,368
interpreter instructions.

With the board's fullflash environment variable set, run
`python3 test/emu/aac_dsp_test.py --board el71`. The test compares stereo
ADTS and mono M4A hashes with the ARM decoder, checks silence and bursts,
compares completed slices against the independent count of nonzero pairs,
checks the speaker capture, and times the ARM and DSP backends. GSM is off
for the hash comparison.

For manual profiling use `fw89 decode FILE --backend aac-dsp --time` or
`--backend m4a-dsp`. Omit `--time` for a PCM SHA-256. Each decode resets
the synthesis counters. `dsp_frames` counts successful channel transforms.
`dsp_us` includes preparation and completion waits. `dsp_run_us` measures
the command round trips. During playback take differences between two
`fw89 dsp-info` readings of the `aac` line. The general PCM counters only
measure output delivery.
