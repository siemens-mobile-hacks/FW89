# MP3 synthesis window measurements, 2026-12-16

See [MP3 synthesis](../mp3-dsp.md) for the implementation. All results below
come from emulation. The phone tests used an EL71/E71 debug image relinked
with the changed drivers, decoder and player and the board-specific DSP
startup streams. Wall time includes scheduling and the emulator's host
clock. CPU percentages are single mid-play samples of the whole phone.

## Correctness

- The 47-word TeakLite handler matched the independent 64-bit product
  calculation on 20,736 decoded samples and 36,864 randomized full-scale
  samples in the Teakra interpreter. A 32-sample command ran about 8,550
  instructions.
- [mp3_dsp_test.py](../../test/emu/mp3_dsp_test.py) matched the ARM926 model's
  PCM hashes for 44.1 kHz stereo and 16 kHz mono on both EL71 and E71.
  It measured 997 Hz with no gaps on both. The lowest 20 ms sine purity
  was 0.9965 on EL71 and 0.9966 on E71.
- EL71 alternated MP3, FLAC, MP3, FLAC and MP3 through one DSP boot. Both
  codecs returned the same hashes on each pass with zero refusals.
- With normal emulator timing and GSM, the three-minute VBR playback
  test on EL71 processed 24,807 PCM blocks and 24,818 requests while the
  test navigated the UI. It recorded 27,165 channel granules on the DSP,
  403 ARM fallbacks, zero command errors and zero underruns. This run
  preceded the low-buffer safeguard.

## Cost

For one second of 997 Hz stereo, 44.1 kHz at 128 kbit/s, the normal-timing
EL71 and E71 runs of `fw89 decode --time` took about 410 ms with the DSP
window, around 120 ms on ARM. The following EL71 comparisons used
`--memory-timing --gsm-off` on pmb887x-emu and eight seconds of the same tone.
The raw decode used the entire file. Playback used audiod's buffer safeguard.

| Window | Raw decode | Time in driver | Window commands | Mid-play CPU load |
| --- | ---: | ---: | ---: | ---: |
| ARM | 2.21 s | — | — | 61.4% |
| DSP with completion IRQ | 9.41 s | 7.65 s | 6.01 s | 90.0% |
| DSP with rolling history prototype | 9.57 s | 7.78 s | 5.99 s | 90.7% |
| DSP with polling prototype | 5.58 s | 3.81 s | 2.40 s | 100% |

The driver timings include waiting. Raw DSP decode submitted 1,232 channel
granules, 22,176 commands. During playback the player sent 744 of those
granules to the DSP. It synthesized the rest locally when the PCM reserve
fell below half a ring. The two eight-second captures had no gaps and minimum
sine purity above 0.996. Without the safeguard the memory-timed DSP run
drained the ring. The two prototypes used the earlier 200 ms reserve.
That threshold sufficed for the tone, but on a 180-second track with
UI and GSM activity it gave 544 audiod underruns (3.58 seconds of silence).

## Three-minute UI and GSM test

The memory-timed EL71 run used
[audiod_test.py](../../test/emu/audiod_test.py)'s three-minute 44.1 kHz
stereo VBR music fixture, the regular emulated cell and its UI key sequence.
With a half-ring reserve after startup, 164 key presses reached four
different screens. The minimum reserve after filling was 724 ms.
Both audiod and the DSP PCM layer counted **zero underruns** over 24,807
blocks and 24,818 requests. The window driver completed 16,280 channel
granules, refused 468 temporarily and reported zero errors. A further
10,820 channel granules ran on the ARM without submitting a DSP command
as the player refilled the ring. Disabling DSP decoding in the same
scenario also gave zero underruns and zero DSP window completions.

The speaker driver still queues four blocks. On the EL71 video sync
fixture (H.264 and AAC, headset) both four and eight queued blocks yielded
150 frames displayed, zero dropped, and a maximum reported A/V offset
of 9 ms. The reported clock follows audiod's position. Four extra stereo
blocks could add another 29 ms of downstream audio at 44.1 kHz, and the
larger queue used about 5 KiB more RAM.

## Other prototypes

The rolling prototype held two 16-slot histories in DSP XRAM and compared
their ARM copies on each granule to catch seeks, channel changes and
fallback. It moved 1,152 input words per warm granule instead of 2,112 and
saved five transfers, but took 3,872 additional bytes of ARM RAM and about
640 more DSP instructions per command. There was no measurable speedup.
Polling occupied the ARM during each command. The interrupt-driven driver
leaves that time available to the UI and other tasks.

These results show a functioning partial DSP decoder and a substantial cost
per command. A useful next measurement is on-device time between signaling
the command, receiving its completion interrupt and resuming the decoder
thread. Shortening that interval may be more valuable than reducing the
number of words transferred. A larger command needs its own captured-audio
test, since two slots per command already caused repeated output on EL71.

## Grouped interrupt completion

Keeping one slot per DSP command while signalling the decoder thread
every nine slots took 5.95 s on the same eight-second stereo fixture
(EL71, memory timing enabled, 1,232 granules, 22,176 commands, no refusals).
The earlier per-slot wakeup took 9.41 s. In the new run the ARM took 2.27 s.
Playback sampled 72.2% CPU with DSP synthesis versus 59.0% on the ARM.
Both captures were within 2 ms of eight seconds at 997.002 Hz with no
gaps and minimum purity above 0.9964. The short stereo and mono model hashes
still matched. The emulator still favors ARM synthesis for video.

## Interleaved output and direct DCT upload

A further EL71 comparison on the same eight-second tone reduced decode
time from 5.91 to 5.59 s by splitting each 32-bit DCT input directly into
two 16-bit writes and reading each group into the appropriate interleaved
channel. Both runs had 1,232 successful granules and no refusals. Playback
still sampled 72.9% CPU in both runs. The new capture measured 997.002 Hz
with no gaps and minimum purity 0.9964. FIR interpolation also reads into
the interleaved destination and no longer requires its 768-byte ARM scratch
buffer. The interface to DSP shared RAM stays 16 bits wide.

## Group timeout under UI activity

An EL71 three-minute variable-bitrate run with the radio and scripted UI
activity finished without an audio underrun but reported a configuration
pipe timeout at 6,964 successful granules. One possible false timeout is
a decoder thread preempted for longer than 20 ms while the interrupt is
still submitting new commands. The manager now measures the outstanding
command from its own submission. The 20 ms limit stays unchanged and pipe
statistics still cover the full group.

With that change and direct transfers, the same memory-timed test completed
7,938,000 stereo frames across 189 key presses and five different screens.
There were 26,855 completed DSP granules, 441 temporary refusals, zero
command errors and no PCM or audiod underruns. The minimum reported ring
reserve was 1,033 ms.

## Paired reads from XRAM and YRAM

After interrupt grouping, a further rolling-history trial retained
3,872 bytes of history on the ARM to check for intervening seeks and
fallback. It reduced warm uploads to 1,152 words but the eight-second
EL71 decode took 5.75 s versus 5.71 s. The driver keeps the simpler
stateless upload.

Separating DCT rows by parity makes a constant 64-word step between
successive reads in the same column. A low-half access advances the
pointer once and the high-half multiply advances it by another 63.
Reading coefficients from YRAM at the same time reduced the Teakra
count from about 8,550 to 4,651 instructions per slot. Two slots in one
command took 9,304 on the first decoded block and 9,367 on the first
random block. All 20,736 decoded and 36,864 randomized outputs matched
the independent 64-bit calculation.

With memory timing enabled, the EL71 eight-second DSP decode took
5.56 s after moving the coefficients, 5.39 s after rearranging the rows,
then 4.61 s after pairing slots. The last run sampled 69.4% CPU with DSP
synthesis and 60.3% with ARM synthesis. The extra transfers and interrupts
still cost more CPU than ARM synthesis for video. Fifteen-second stereo
997 Hz tones at 32, 44.1 and 48 kHz on speaker and headset all finished
within 2 ms of their expected duration with no gaps, minimum 20 ms sine
purity of 0.9955 and no PCM underruns. The radio was on for those captures.

The paired kernel also matched the EL71 and E71 model hashes and produced
997 Hz with 0.9966 minimum purity and zero gaps on both. In two early
three-minute EL71 VBR tests with UI navigation and GSM, one configuration
command was rejected in one run and another timed out in the other.
Playback continued on ARM with no PCM or audiod underruns. The command
submission now keeps the timestamp, flag and interrupt pulse together with
interrupts masked. Two further runs completed 26,888 and 26,912 DSP channel
granules respectively, with 416 and 392 temporary fallbacks, no DSP errors
and no underruns. Two instrumented control runs also passed. The original
command failures were intermittent and their cause remains unconfirmed.

## ARM input preparation

With the flat pvmp3 equalizer, the ARM can transpose two time slots and
perform their initial DCT split in one pass. This applies to both synthesis
backends. QEMU ARM926 reproduced every sample from the earlier ARM binary,
for each backend separately, on 18 mono and stereo pink-noise fixtures
with silent intervals from 8 to 48 kHz. The backends need separate
references. For example, on the 8 kHz mono input 856 of 6,000 samples
already differed by one unit between the ARM window and the DSP model.

On the eight-second EL71 stereo tone, memory timing enabled, ARM decode
fell from 2.23 to 1.97 seconds and DSP decode from 4.61 to 4.31 seconds.
Using a single-column split took 2.16 and 4.53 seconds. Changing just the
history copy to memcpy took 2.23 and 4.59 seconds. The two-column version
again passed the EL71 and E71 playback and model tests with no gaps.

Twelve-second stereo MP3 in a 160×120 MPEG-4 video displayed 178 frames
in both runs. At 320×240 with H.264 Main at 25 fps and 320 kbps stereo
MP3, both decodes had continuous audio but frame counts varied even on
the PCM control. These comparisons show no consistent video speedup.
