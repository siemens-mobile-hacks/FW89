# The DSP's interpolation filter for sound

How the TeakLite DSP takes over part of the ARM's resampling when a video or music file's rate is
below the output's: when it runs, the DSP code, what it saves and how to test it. This is separate
from the stock PCM graph that drives the speaker and headset.

audiod resamples with SpeexDSP. On the EL71, E71, S75, S68 and C81 it offers SpeexDSP's 64-tap filter to
the DSP, for videos' feeds and for MP3, AAC and M4A files. At 22.05 kHz stereo that is 5.64 million
multiply-accumulates a second. MP3 and AAC-LC decoding on the DSP are other jobs
([mp3-dsp.md](mp3-dsp.md), [aac-dsp.md](aac-dsp.md)).

**All savings here are emulator measurements.** Timing and sound quality on a phone are unverified.
A phone's log shows filter commands timing out
([emu-gaps](emu-gaps/2026-12-20-dsp-jobs-time-out-on-handset.md)).

## When it runs

- **Ratio:** only interpolation by 2 to 6 phases, starting at phase zero: 8 and 16 kHz to 32 kHz,
  11.025 and 22.05 kHz to 44.1 kHz, 12 and 24 kHz to 48 kHz. Files use it only at exactly twice
  their rate. Other ratios stay on the ARM; a source at 44.1 or 48 kHz isn't resampled. Downsampling
  on the DSP was slower than on the ARM.
- **Reserve:** only while at least 200 ms of PCM is buffered, checked before each decoded chunk.
  Below that the ARM filters, so that starts and short refills don't wait for DSP commands.
- **Fallback:** if the packet channel needs the shared memory or a call claims it, the callback
  returns how many inputs it finished and SpeexDSP goes on from there on the ARM. History and phase
  always stay on the ARM. The ARM also filters while the DSP's equaliser is active. The Bluetooth
  SBC analysis shares command 57 and the coefficient memory, so changing between them loads the code
  again. A transport error turns the filter off until the DSP restarts.

A debug image reads `audio.dsp_decoders` in `/data/fw89var/fw89-test.cfg`, then
`/card/fw89-test.cfg`, at start:

| Value | Decoders and filter |
| --- | --- |
| 0 | no FW89 DSP codecs, no filter |
| 1 or omitted | automatic: the filter, and MP3, AAC-LC and FLAC files directly from the DSP to a Bluetooth SBC headset; the ARM decodes for the phone's own outputs |
| 2 | the DSP decoders everywhere, FLAC video soundtracks too |
| 3 | as 2, without direct output |
| 4 | as 1, with direct output to the phone's own outputs too |

## Implementation

- **Code:** [upsample.asm](../dsp/fir/upsample.asm) at P:1E86–1EAD; command 57 reaches it through
  P:1FEC. The [driver](../platform/dsp/fir.c) uploads the coefficients once to D:F400–F57F, then
  checks the table and the modem's ownership epoch before reuse ([DSP memory
  map](hw/dsp-memory-map.md), facts 22 and 31).
- **Arithmetic:** the low signed 32 bits of the sum, plus 16384, shifted right by 15 and clipped to
  −32767 to 32767, as SpeexDSP. The history, order and quality don't change.
- **Groups:** at most 384 outputs in D:D380–D55F. For N inputs and P phases the input starts at
  offset (P − 1)N, with 63 samples of history, and the output at zero; each input is read for the
  last time before its word is overwritten.
- **At most 48 outputs a command.** 64 distorted a recorded 440 Hz tone on the EL71 although every
  command reported success. The line 2 interrupt submits the next command without waking the
  decoder's thread.
- **SpeexDSP's input buffer** is 768 samples a channel (1,152 bytes more than its own 192), so that
  one call can process four groups.

## Saved time

ARM busy ms for a 10 s, 997 Hz file, ARM filter → automatic:

| File | EL71 | S75 |
|---|---:|---:|
| AAC 16 kHz mono | 3,085 → 2,785 | 3,122 → 2,831 |
| AAC 22.05 kHz stereo | 5,217 → 4,369 | 5,228 → 4,419 |
| M4A 24 kHz stereo | 5,367 → 4,483 | 5,399 → 4,520 |
| MP3 22.05 kHz stereo | 5,345 → 4,522 | 5,395 → 4,573 |

In 12 s videos with sound at 16 or 22.05 kHz it saved 385 to 787 ms. That doesn't always become more
pictures.

## Low-rate PCM lead

The filter needs 200 ms of reserve, but the player prepares only 150 ms of PCM ahead of fast video.
So at rates up to 22.05 kHz it aims for 300 ms, counting what audiod's ring already holds. On the
EL71 at 16 kHz this raised the filter's share fivefold and removed silent gaps.

**24 kHz comparison:** at 24 kHz the sound had no gaps with 150 ms, and a longer lead sometimes cost
11 or 12 pictures, so 24 kHz keeps 150 ms.

Lowering the 200 ms reserve instead let the DSP do more but could cost pictures.

## Does the ARM spin while a codec command runs?

No, for commands 55 to 59. `pipe_send_ex` ([manager.c](../platform/dsp/manager.c)) signals the DSP
and blocks on a semaphore (`hal_sem_timedwait`); the DSP's interrupt submits the next command, and
the last one posts the semaphore. In 12 s of AAC and of MP3 video on the EL71 there were no slot
retries and no acknowledgement loops.

The ARM still stages the data, submits groups and serves the interrupts. The time a thread is
blocked isn't CPU time. Contention for the pipe can add a 50 µs delay, an early wake-up can lead to
polling, and short set-up commands without a semaphore do poll.

A codec moved to the DSP gains only if it needs few transfers and round trips per frame: staging the
data can cost more than the arithmetic saves.

## Tests

- `python3 dsp/fir/gen.py --check` compares the checked-in words with the assembler's.
- Host: `audiod.unit` compares both channels sample by sample for full, partial and refused groups.
- Emulator, with `PMB887X_MEMORY_TIMING=1`: `test/emu/video_test.py --board el71 --only fir` (and
  `--only aac` for a 44.1 kHz stereo track) checks the recorded tones. For files run
  [file_fir_test.py](../test/emu/file_fir_test.py) with and without `--arm` and compare `cpu-info:
  running ms`:

  ```sh
  python3 test/emu/file_fir_test.py --board el71 --rate 22050 --codec mp3 --arm
  python3 test/emu/file_fir_test.py --board el71 --rate 22050 --codec mp3
  ```

- `fw89 dsp-info`: FIR samples are outputs per channel, slices are commands in completed groups, and
  fallbacks include temporary refusals. Listen to or check the recording as well: the underrun
  counter alone missed a silent gap.
