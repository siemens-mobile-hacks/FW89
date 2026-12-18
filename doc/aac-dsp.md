# AAC transforms on the TeakLite DSP

[Video feeds](video-audio-dsp.md) normally use the DSP for interpolation
and keep AAC transforms on the ARM. Debug builds can force DSP transforms.

## Scope

FW89's `aac-dsp` backend handles ADTS, ADIF and the AAC feeds supplied by video.
`m4a-dsp` handles the same codec in an MP4/M4A container. Both use
[PacketVideo](../services/audiod/decoder/src/dec_aac.c) on the ARM and
FW89's own TeakLite commands. The [stock EL71 trace](hw/dsp-aac-el71.md)
shows ARM PacketVideo decoding and DSP playback of decoded PCM. No stock
AAC decoder is required on the DSP.

| Selection | AAC work on the DSP |
|---|---|
| Automatic files | ARM decoding, DSP filter for 2× interpolation after prefill |
| Explicit `aac-dsp` and `m4a-dsp` playback | Pre-rotation for long and short inverse transforms |
| Automatic video | Interpolation at eligible rates, ARM decoding |
| Debug `audio.dsp_decoders = 2` | Offline decode uses both rotations and FFT arithmetic. Live files and video use pre-rotation only |
| Debug `audio.dsp_decoders = 0` | PCM output with ARM decoding |

Set the debug option in `/data/fw89var/fw89-test.cfg` before boot. Naming the DSP
backend alone does not force the extra transfers. The ARM always parses
the stream, decodes Huffman data, applies inverse quantization, stereo
tools and TNS, normalizes coefficients, and handles windowing, overlap-add,
SBR and parametric stereo. All-zero spectra need no DSP commands. During
playback audiod can bypass the transforms to replenish the PCM buffer.

## Exact fixed-point arithmetic

[The optional per-stream hook](../third_party/codecs/pvaac/src/imdct_fxp.cpp)
is available in both output paths. For pair `i` the ARM normalizes the
coefficients at indices `2*i` and `2*N-1-2*i` for `N` complex pairs into signed 32-bit values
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

[Command 56](../dsp/aac/rotate.asm) serves both rotations. For post-rotation
the ARM gathers FFT pairs in the order required by PacketVideo, interleaving
the two long halves or reversing the three radix-four digits for short blocks.
It reverses the sign of the second result **before** shifting and narrowing
to 16 bits. A long block has 512 pairs and a short block has 64.

## FFT command 58

[The radix-four kernel](../dsp/aac/fft.asm) at P:1A5E and
[the radix-two kernel](../dsp/aac/split.asm) at P:1D20 share a route at
P:1FEE. Both programs load before the branch. They share program memory
with MP3 DCT and FLAC, so switching back to an evicted program requires
a reload under the codec lock. See [memory probes](hw/dsp-memory-map.md),
facts 21, 22, 33 and 34. The phone has 36-bit accumulators. Twiddles
in shared memory require explicit loads into y0 because dual-memory
multiplies read their second bank from YRAM.

| Selector | Work in one command | Calls |
|---|---|---|
| 0 | Three radix-four stages of a 64-point FFT | One per short block or four per 256-point half |
| 1 | First 16 butterflies of a 256-point FFT, including one with unit coefficients | One per half |
| 2 | Next 16 weighted butterflies | Three per half |
| 3 | Up to 40 weighted butterflies of the initial 512-point split | Four per branch |

In a long block, the ARM computes the two unweighted split pairs, packs
the four legs of each first-stage group, restores digit order, and computes
peak masks. The DSP splits the other 254 pairs and runs two 256-point FFTs.
This takes 24 commands, plus up to seven per rotation. A short block
needs at most three commands. Short FFT exponents outside 2 through 8
use the original ARM loop. The short FFT doubles each weighted result after
multiplication. The long FFT doubles the operands before multiplication
and must preserve 32-bit wraparound.

## Commands and fallback

- Command 56’s 54 program words occupy P:1E50–1E85, immediately before the video interpolation kernel.
  The driver writes the two-word branch at P:1FEA–1FEB last. It reloads
  lazily after DSP startup or wake. S75 and S68 share the compact personality
  ([memory map](hw/dsp-memory-map.md), facts 29 and 30).
- [The driver](../platform/dsp/aac.c) uses the codec lock, power hold,
  configuration pipe and completion interrupt 2 shared with FLAC and MP3.
  Each command borrows D:D380–D55F from the staging allocator and returns it
  before the next command. It uses no persistent XRAM.
- Command 56’s two parameters are the number of pairs and the address of the first
  twiddle. Up to 80 pairs of 32-bit inputs precede the packed twiddles.
  Both results are zero when both inputs are zero. The ARM writes those
  results straight to scratch and packs the other pairs with their own
  twiddles. The DSP replaces each packed pair in place with its two 32-bit
  outputs. An 80-entry index (160 bytes) restores the original ordering.
  A channel with 512 nonzero pairs needs six full slices and one of 32
  pairs. Each nonzero short block fits in a single command. Its 128
  coefficient words are separate from the scratch output, so even a
  partial write can be discarded on an error. Pre-rotation alone in that worst long-block case
  at 44.1 kHz stereo moves about 441,000 16-bit
  words and issues 603 commands per second.
- A failed rotation, split or FFT leaves its input untouched. PacketVideo
  repeats that operation on ARM, discarding partial scratch output. A staging conflict or a busy
  traffic channel permits retry on the next transform. A transport error
  disables offload until DSP restart. Once playback starts, audiod can
  bypass offload while it restores half a ring of PCM. Those blocks never
  enter the driver. The same safeguard protects [MP3](mp3-dsp.md).
- On debug builds, `audio.dsp_decoders = 0` in `/data/fw89var/fw89-test.cfg` selects
  the ARM decoders. `fw89 decode FILE --backend pvaac` explicitly selects
  ARM for ADTS and ADIF.

## Verification

Run `python3 dsp/aac/gen.py --check` to verify the committed image against
the assembly. The [host test](../test/host/audio/test_decoders.py) compares
every PCM sample against PacketVideo through an independent
[64-bit model](../test/host/audio/aacmodel.c), including seeks and forced
failure after a rotation slice, halfway through the split or after the first FFT stage. The Teakra interpreter matched 25,920
randomized 32-bit results against direct products. A full slice ran 3,368
interpreter instructions.

With the board's fullflash environment variable set, run
`python3 test/emu/aac_dsp_test.py --board el71`. The test compares stereo
ADTS and mono M4A hashes with the ARM decoder, checks silence and bursts,
checks rotation, FFT and command counts, switches between AAC, MP3 and
FLAC (AAC and MP3 on compact phones),
checks the speaker capture, and times the ARM and DSP backends. GSM is off
for the hash comparison.

For manual profiling use `fw89 decode FILE --backend aac-dsp --time` or
`--backend m4a-dsp`. Omit `--time` for a PCM SHA-256. Each decode resets
the synthesis counters. `dsp_frames` counts successful channel rotations.
`ffts` on the `fw89 dsp-info` line counts a split or a complete 64- or
256-point FFT as one operation. `slices` counts individual commands.
`dsp_us` includes preparation and completion waits. `dsp_run_us` measures
the command round trips. During playback take differences between two
`fw89 dsp-info` readings of the `aac` line. The general PCM counters only
measure output delivery.

## Choosing the live path

The memory-timed EL71 emulator played 10 s of 997 Hz AAC with GSM off.
The table gives whole-phone ARM running milliseconds from `fw89 cpu-info`
around playback. Each DSP variant ran alongside an ARM comparison with
the backend order reversed between pairs. These are individual runs.

| Source | ARM | DSP pre-rotation | ARM repeat | Experimental live FFT and both rotations |
|---|---:|---:|---:|---:|
| 44.1 kHz stereo | 3,892 | 5,244 | 3,590 | 9,584 |
| 16 kHz mono | 3,059 | 3,243 | 3,019 | 4,702 |

All four boards matched the reference PCM for offline FFTs and rotations.
The live extended path distorted 44.1 kHz speaker output on EL71, S75 and
S68 despite zero reported PCM underruns. Returning to the dispatcher after
each radix-four stage still left discontinuities. The player now limits
explicit DSP playback to pre-rotation. The emulator test requires no
increase in the FFT counter while playing. The diagnostic `fw89 decode`
can exercise the complete FFT path without a live speaker deadline.

Automatic file playback instead uses the [DSP filter](video-audio-dsp.md)
when output is twice the source rate. The PCM output path stays on the
stock DSP for every mode.

## Earlier pre-rotation measurements, 2026-12-16

The EL71 and E71 debug builds passed the emulator test with memory timing
enabled. Both matched ARM PCM for 44.1 kHz stereo ADTS (170 transforms,
1,026 commands), 16 kHz mono M4A, silence (zero commands) and bursts
(22 transforms, 148 commands). Both speaker captures measured 997 Hz
with no gaps. The lowest 20 ms sine purities were 0.9957 and 0.9963.
The host suite also exercised ADIF, PNS, seeks and long tracks. These
measurements cover AAC-LC. HE-AAC and physical phones remain unverified.

EL71 standalone decode below used `fw89 decode --time` with memory timing
enabled and GSM off. Both inputs were 44.1 kHz stereo ADTS, FFmpeg native
AAC at 128 kbit/s with PNS disabled. The music clip was a 12-second excerpt
transcoded from the audiod underrun fixture (chords and noise bursts).
The second pass follows the first without rebooting.

| Input | Long transforms | Commands before / packed | Seconds before / packed | ARM only |
| --- | ---: | ---: | ---: | ---: |
| Music, first pass | 910 | 6,370 / 4,259 | 5.55 / 4.70 | 2.76–2.77 |
| Music, second pass | 910 | 6,370 / 4,259 | 5.35 / 4.47 | — |
| 997 Hz, 8 s | 690 | 4,830 / 4,150 | 3.90 / 3.66 | 1.79–1.80 |

Packing saved 33% of the music commands and 16% of second-pass decode
time. **ARM alone was still faster.** On the second pass the packed
driver took 1.75 s, including 1.11 s in command round trips. Moving
more work per transfer would be needed for a speedup over ARM.

During actual 8-second tone playback the DSP handled 566 channel
transforms with GSM off. Audiod routed the other 124 directly to ARM
to maintain its reserve. With the radio active, 343 transforms reached
completion on DSP, 223 fell back to ARM in the driver and 124 bypassed
it. Both tests recorded zero driver errors, PCM underruns or speaker
gaps on either backend. With GSM off, a mid-playback whole-phone load
sample was 74% with DSP and 55% on ARM alone. These are individual
samples, not sustained utilization measurements.

## Native-rate video and ARM fallback

The ARM926 version uses signed word-by-halfword instructions in the
fixed-point multiply helpers. Each complex product is truncated before
the two terms are added. The post-rotation of an ordinary long window
leaves two independent 512-sample halves. The overlap-add stage consumes
each half once in both directions and applies the original sign change
and 16-bit conversion. This avoids expanding the mirror images in memory.
Long-start, long-stop and short blocks still use the expanded layout.
These changes apply with either pre-rotation backend.

In an EL71 memory-timed emulator comparison, the median of three
`fw89 decode FILE --backend pvaac --time` runs on a 10 s stereo 44.1 kHz
tone fell from 2.09 to 1.69 s. An 8 s stereo 48 kHz pink-noise clip fell
from 1.86 to 1.52 s. A single forced DSP run on each clip took 3.66 and
4.08 s before and 3.81 and 3.80 s afterwards. Transfers and scheduling
still limit that path. Under qemu-arm the 12 generated AAC-LC, ADIF and
M4A fixtures matched the preceding ARM decoder byte for byte, including
seeks in the three long files. The optional HE-AAC fixtures were unavailable.
