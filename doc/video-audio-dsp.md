# Video audio on TeakLite

Video sends compressed AAC or MP3 packets, AMR frames or decoded PCM to an
audiod feed. In forced mode, compatible FLAC packets also go to audiod on
EL71 and E71. Automatic mode decodes FLAC with FFmpeg before the PCM feed.
On EL71, E71, S75 and S68, audiod now offers the 64-tap interpolation filter
to the DSP on these feeds. At 22.05 kHz and stereo this moves 5.64 million
multiply-accumulates per second off the ARM. This is separate from the stock
PCM graph that drives the speaker and headset.

## When it runs

The decoder fills the first 200 ms of PCM on the ARM. When the buffered
audio reaches that threshold it enables DSP filtering for the next decode
chunk. If the buffer dips below the threshold it temporarily resumes ARM
filtering. This gives the player a quicker start and keeps short refills
from waiting on several DSP commands.

The resampler keeps its existing quality, output rate, coefficients, channel
order and history. SpeexDSP calls the filter for complete groups of two to
six phases when the phase starts at zero. For example, 8 and 16 kHz go to
32 kHz, 11.025 and 22.05 kHz to 44.1 kHz, and 12 and 24 kHz to 48 kHz.
A fractional conversion uses the original filter. A 44.1 or 48 kHz source
at its native rate already bypasses resampling.

For compressed feeds audiod chooses the ARM AAC decoders because their
partial transforms add more ARM work for transfers and interrupts than
they save in arithmetic; [DSP AAC](aac-dsp.md) is chosen only by name.
MP3 uses [mp3-dsp](mp3-dsp.md), files and feeds alike (D108).
A debug image reads `audio.dsp_decoders` in `/data/fw89var/fw89-test.cfg` and
then `/card/fw89-test.cfg`. Reboot after changing the value.

| Value | Decoders and filter |
| --- | --- |
| 0 | Disable FW89 DSP codecs and interpolation |
| 1 or omitted | Automatic filter. ARM decoding for MP3, AAC and M4A files and feeds |
| 2 | Request DSP codecs for files and feeds with runtime fallback. Live AAC uses pre-rotation only |

## Implementation

[The kernel](../dsp/fir/upsample.asm) occupies P:1E86–1EAD. Command 57
branches to it via P:1FEC. The [driver](../platform/dsp/fir.c) uploads the
coefficients once to D:F400–F57F, then checks the table and the modem ownership
epoch before reuse ([DSP memory map](hw/dsp-memory-map.md), facts 22 and 31).
Dual-operand MAC instructions read coefficients from YRAM and PCM from shared
RAM. The kernel keeps the low signed 32 bits of the sum, adds 16384, shifts
right 15 and clips to the SpeexDSP range of −32767 to 32767.

A group produces at most 384 samples in D:D380–D55F. For N input samples
and P phases, input begins at offset (P−1)N, including 63 samples of history.
Output starts at zero. Each input is read for the last time before its word
can be overwritten. Each command handles at most 48 output samples, then
returns to the stock dispatcher. The line 2 interrupt can submit the next
command without waking the decoder thread. A 64-sample prototype distorted
a 440 Hz capture on EL71 despite apparently successful commands.

If the packet channel needs the staging area or a voice call claims XRAM,
the callback returns the number of complete inputs processed. SpeexDSP
resumes on the ARM at that input. The history and phase stay on the ARM
throughout. A transport error disables further DSP attempts until DSP restart.
The DSP command makes no change to the decoder or resampler state.

## Reproduction and limits

Use `python3 dsp/fir/gen.py --check` to compare the checked-in DSP words with
the pinned assembler. The Teakra interpreter matched 76,959 randomized
outputs in a development comparison. The host `audiod.unit` test compares
both channels sample by sample for full, partial and refused results.
On a debug build run `test/emu/video_test.py --board el71 --only fir`
with `PMB887X_MEMORY_TIMING=1`. Use `--only aac` to test forced AAC rotations
at 44.1 kHz. Both check the recorded tones. In `fw89 dsp-info`, FIR samples
count individual channel outputs and slices count successful commands in
completed groups. The fallback count includes temporary refusals.

In a development comparison on the EL71 emulator, each clip was a 12 s
160×120 MPEG-4 video at 15 fps with a 440 Hz mono signal or 440 and 660 Hz
stereo. The headset was connected, the radio enabled and memory timing on.
The table gives whole-phone busy milliseconds from resetting `fw89 cpu-info`
before open to sampling it after playback. The old default tried DSP
transforms on feeds. The filter prototype kept 16-bit transfers, with
automatic DSP filtering and ARM transforms. Runs vary with scheduling.

| Clip | Old default | ARM only | Automatic filter | DSP outputs |
| --- | ---: | ---: | ---: | ---: |
| AAC 16 kHz mono | 11,203 | 11,058 | 10,673 | 309,336 |
| AAC 22.05 kHz mono | 11,473 | 11,051 | 10,435 | 532,416 |
| AAC 22.05 kHz stereo | 12,838 | 12,176 | 11,389 | 1,064,832 |
| MP3 16 kHz mono | 11,767 | 10,499 | 10,080 | 387,008 |

The filter run had no gaps or PCM underruns. Every captured channel
measured within 0.002 Hz of its intended frequency and the worst 20 ms
sine purity was 0.9826. The stereo clip displayed 170 frames versus
176 with ARM filtering, so CPU savings do not guarantee more displayed
frames. In the automated 240×176 stereo test the EL71 interpolated 888,704
channel samples with zero errors and both tones present for 10.02 seconds.
These are emulator results. Physical phone timing and audio quality remain
unverified.


## Follow-up comparisons

At 240×176 the 200 ms reserve increased frames displayed on the 22.05 kHz
stereo clip from 169 to 172 and on a 12 kHz stereo clip from 172 to 175.
Whole-phone busy time changed by less than 32 ms in either 12 s run.
At 22.05 kHz the filter still ran on 1,040,432 of 1,064,832 channel
samples. Both clips had continuous tones and no PCM underruns.

A prototype also used 128 to 256 taps for twofold to fourfold downsampling.
Despite lower percentage CPU use, a 12 s mono 96 kHz AAC clip required
16,893 busy ms versus 12,996 with the ARM filter. Stereo stretched even
further. The committed driver only handles interpolation.

## Filter call size

The 64-tap integer interpolation paths buffer up to 768 input samples per
channel in Speex, up from 192. A 2× conversion can process four DSP groups
before moving the history, comparing the table and taking the codec lock
again. This costs 1,152 extra bytes per channel. A shorter request still
runs immediately. The individual DSP command limit stays at 48 outputs.

A second EL71 comparison used the same 12 s MPEG-4 clips, eight seconds
after the card mounted, with headset, radio and memory timing on. These
are whole-phone busy milliseconds. The final stereo replay had 1,040,432
DSP outputs in all three runs.

| AAC | 192 inputs | 384 inputs | 768 inputs |
| --- | ---: | ---: | ---: |
| 22.05 kHz stereo | 11,904 | 11,959 | 11,810 |
| 16 kHz mono | 10,055 | 9,876 | 9,836 |
| 12 kHz mono | 10,574 | 10,441 | 10,394 |
| 22.05 kHz stereo replay | 11,474 | 11,339 | 11,304 |

All captures were continuous. Keeping 63 samples in DSP RAM between groups
and transferring input from strided decoder buffers were separate trials.
Neither consistently beat the 768-input calls with the original DSP kernel.

## PCM feed reserve

A separate development run paired the FLAC upload change with video playback
from `0854a896`. FFmpeg decoded the FLAC track into the PCM feed. Its target
lead of 150 ms on fast video gives the FIR fewer opportunities to run with
the 200 ms reserve. Lower thresholds increased coverage but could cost frames.

The table gives whole-phone busy milliseconds and frames presented by the UI.
Each EL71 emulator clip contained nine seconds of 160×120 MPEG-4 at 30 fps
and stereo 440 and 660 Hz tones. Memory timing and radio were on.

| PCM rate | 200 ms | 125 ms | 75 ms |
| --- | ---: | ---: | ---: |
| 16 kHz | 9,109 / 214 | 8,862 / 208 | 8,954 / 212 |
| 22.05 kHz | 9,089 / 220 | 8,798 / 219 | 8,651 / 201 |
| 24 kHz | 9,251 / 216 | 8,958 / 200 | 8,899 / 211 |

At 22.05 kHz the DSP processed 138,992, 622,104 and 785,624 output samples
respectively. The 200 ms setting stays in use. The DSP PCM block counter
reported zero underruns throughout. Checking the WAV still matters. On the
first 16 kHz playback during network registration, one 20 ms window went
silent at the default reserve. Both other default-reserve stereo clips had
continuous tones.

## Low-rate PCM lead

Keeping audiod's 200 ms reserve and changing how far ahead video prepares
PCM addressed the 16 kHz gaps above. Fast, adaptively paced video now aims
for 300 ms of decoded PCM at rates up to 22.05 kHz. This includes samples
already in audiod's ring. The setting leaves packet feeds, seek handling
and the recovery policy for overloaded decoders unchanged.

On the EL71 emulator with memory timing, headset and radio enabled, the
same 160×120 MPEG-4 stereo clips were replayed with a 300 ms target.
At 16 kHz and 30 fps the second nine-second run increased FIR output from
106,288 to 559,648 samples, and presented frames from 229 to 259. Busy time
went from 8,462 to 8,514 ms. Both tones were continuous. At 22.05 kHz and
30 fps the UI presented 236 frames versus 227 while busy time fell from
8,815 to 8,694 ms. A separate 8 kHz run also eliminated the gaps but
used 146 ms more CPU time. At 24 kHz the original setting
already gave continuous audio. A longer lead sometimes cost 11–12 frames,
so this rate keeps the original target. These measurements used the
`079f7850` video and audio code with relinked debug firmware.

For compressed video feeds a separate 12-second comparison on the same
emulator confirmed the automatic policy. At 44.1 kHz stereo the AAC clip
used 10,203 busy ms on automatic and 12,014 with 950 DSP rotations. MP3 used
10,733 versus 11,842 with 1,088 DSP channel granules. At 16 kHz mono,
automatic filtering processed 297,136 AAC and 378,896 MP3 output samples
with no DSP transforms. All four clips had continuous tones in both modes.

## File playback with 2× interpolation

Automatic AAC, M4A and MP3 playback decodes on ARM and uses the DSP
for the interpolation filter when the PCM output rate is exactly twice
the source rate. The first 200 ms and refills below that reserve use
the ARM filter. Native-rate files skip interpolation. This leaves
the stock DSP PCM player in use for every file.

Whole-phone ARM busy milliseconds from `fw89 cpu-info` around a 10 s
997 Hz tone, speaker output, memory timing enabled and GSM off are below.
Each cell shows one ARM-filter run followed by the automatic result.
The decoder was the same in both runs. Timing varies with scheduling.

| File | EL71 (ms) | S75 (ms) |
|---|---:|---:|
| AAC 16 kHz mono | 3,085 → 2,785 | 3,122 → 2,831 |
| AAC 22.05 kHz stereo | 5,217 → 4,369 | 5,228 → 4,419 |
| M4A 24 kHz stereo | 5,367 → 4,483 | 5,399 → 4,520 |
| MP3 22.05 kHz stereo | 5,345 → 4,522 | 5,395 → 4,573 |

All 16 captures passed the tone and gap checks with no reported PCM
underruns. The lowest measured 20 ms sine purity was 0.99441. The compact
phone check skips the initial speaker fade. These are emulator results.

With the board's debug image built and its fullflash variable set, run
the [file benchmark](../test/emu/file_fir_test.py) twice. For example,

```sh
python3 test/emu/file_fir_test.py --board el71 --rate 22050 --codec mp3 --arm
python3 test/emu/file_fir_test.py --board el71 --rate 22050 --codec mp3
```

The test checks the decoder, DSP activity, underruns and the speaker
recording. Compare the two `cpu-info: running ms` lines. See also the
[MP3 synthesis](mp3-dsp.md) and [AAC FFT](aac-dsp.md) comparisons.

## Does the ARM spin while a codec command runs?

For commands 55–59, the EL71 traces below found zero iterations in both
the slot retry loop and the final acknowledgement loop. There is still
work on the ARM to stage data, submit a group, handle its interrupts and
resume the caller. A blocked audio thread lets the scheduler run video.
The duration of that block cannot be charged to the audio thread as CPU
time.

In [manager.c](../platform/dsp/manager.c), `pipe_send_ex` claims the pipe
and signals the DSP. For these commands it calls `hal_sem_timedwait`,
which blocks on a NuttX semaphore. On IRQ2, `dsp_codec_next` can submit
another command using the same staging area. The last interrupt posts
the semaphore. The caller checks the flag and reads the reply before
releasing the pipe. Slot contention can still trigger a 50 µs delay and
an early wake can still trigger polling. Short setup commands without a
semaphore do poll. For example, six command-32 transfers during one MP3
decode spent 59 µs in the final poll in total.

### Automatic video playback

EL71 debug, `af06b1a9`, memory timing enabled, radio emulation on.
Each MPEG-4 Part 2 clip ran for 12 s at 160 × 120, 15 fps with mono
16 kHz sound. These counts cover FIR interpolation (command 57).
The compressed audio decoder ran on ARM.

| Measurement | AAC | MP3 |
|---|---:|---:|
| Commands submitted by a thread | 800 | 1,020 |
| Additional commands submitted by IRQ2 | 5,451 | 6,951 |
| Total completions | 6,251 | 7,971 |
| Missed chains / slot retries / acknowledgement spins | 0 / 0 / 0 | 0 / 0 / 0 |
| Semaphore elapsed (ms) | 1,349 | 1,860 |
| ARM idle during waits (ms) | 385 | 514 |
| Final IRQ2 entry to thread return (ms) | 511 | 831 |
| Staging reads and writes (elapsed ms) | 173 | 255 |
| Frames presented / PCM underruns | 177 / 0 | 178 / 0 |

Times are sums over a play. The IRQ-to-return interval includes interrupt
handling and scheduling delay. It overlaps the semaphore interval. Idle
and callback timings can also overlap. Do not add these intervals
or infer which thread used the remaining busy time. The AAC run had 60
filter fallbacks, the MP3 run none.

### Forced offline decode

For a one-second 997 Hz stereo source at 44.1 kHz, disable GSM and set
`audio.dsp_decoders = 2` in the debug configuration. Run `fw89 decode FILE
--backend NAME --time` once to warm each DSP backend, then three more
times. Bracket the DSP runs with the corresponding ARM backend. Take CPU
snapshots immediately before opening the decoder and after the decode loop,
excluding console output. Subtract the change in summed idle wait across
clock levels from elapsed time. The table gives whole-phone busy time,
averaged over three warm DSP runs and two ARM controls, in a build with
only these snapshots. Extended AAC FFTs are specific to offline mode. The
MP3 row is the command design before D108.

| ARM / DSP backend | ARM busy (ms) | Forced busy (ms) | Forced elapsed (ms) | Thread submissions / IRQ chains |
|---|---:|---:|---:|---:|
| pvaac / aac-dsp | 191 | 1,466 | 1,538 | 3,229 / 0 |
| pvmp3 / mp3-dsp | 229 | 492 | 650 | 800 / 1,600 |

For a separate diagnostic run, count retries in `slot_wait`, entries to
the flag loop in `pipe_send_ex`, and IRQ2 submissions in `dsp_codec_next`.
Sample STM around the semaphore and shared-memory copies. Read CPU idle
counters around the semaphore and log totals after decoding. These probes
perturb timing. The warm AAC decode completed 1,185 rotation and 2,044 FFT
commands, and MP3 completed 960 DCT and 1,440 window commands. Neither
codec spun in the two loops. In one AAC run, staging the FFT data alone
took 44 ms of writes and 98 ms of reads.

For comparison, the detailed probes increased mean elapsed time by
15% for AAC and 4% for MP3 relative to the snapshot build.

The next target is fewer transfers and thread round trips per decoded
frame. Keep intermediate data and coefficients on the DSP across stages
where space permits, and preserve opportunities to service PCM. Check
the change against whole-phone busy time, displayed frames and captured
audio on the same workload. Emulator timings do not establish handset
costs.
