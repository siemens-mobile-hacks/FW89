# How much ARM time does playback leave for other apps?

Use an EL71 or S75 debug build with `dsp-bench`. Every comparison uses
normal playback at the source rate. First check for underruns, a short
play or audible defects. Then compare how many JPEG pictures the phone
can decode each second alongside the sound. For video, check displayed
frames as well. A faster offline decoder alone does not establish that
another app can do more work.

## On the handset

1. Copy the supplied test card's `Audio/dsp` and `Videos/dsp` folders
   to the same locations on the memory card. Include `Videos/dsp/work.jpg`.
   The media takes about 7 MB. Keep another 1 MB free for reports. To
   generate the files on a PC with FFmpeg and libmp3lame, run
   `python3 tools/dsp_profile_media.py --out tmp/card`. This refuses to
   replace existing fixtures unless invoked with `--force`.
2. Use normal audio settings. Remove any `audio.dsp_decoders` override
   for the test boot. Leave the slider open, stop other playback and
   wait for the SIM, network and media scan to settle. Choose a comfortable
   low volume before starting. The 997 Hz test tone repeats. Keep the
   output device, volume, CPU cap, power source and radio conditions
   fixed for a comparison. Avoid calls and key presses during a run.
3. Close video and any game using audio. In Terminal enter `audio status`.
   If it shows `state=paused` or `state=playing`, enter `audio stop` and
   check `audio status` again. Wait for `state=stopped`. A paused track can
   block the benchmark even when the speaker is silent.
4. In Terminal enter `dsp-bench quick`. On the serial console use
   `fw89 dsp-bench quick`. No PC is needed during playback. The first
   seconds are quiet. The video opens in the ordinary player. Wait for
   all five video plays to finish. Return to Terminal and look for
   `dsp-bench: done /card/dsp001.txt rc=0`. Every run uses a new number.
   The last line in the file must be `done rc=0`. This confirms that
   the suite finished. Check the individual measurements separately.
5. Run `dsp-bench all` for the full comparison. The shorter commands
   below can be run separately. Let the phone finish writing, then
   copy the numbered text files from the root of the card. Keep the
   raw files, including failures. Note the model, speaker or headset,
   power source, network conditions and any audible glitches or picture
   defects, with the approximate time. A second full run after reboot
   is useful if results are close.
6. On the PC run `python3 tools/dsp_profile_report.py dsp001.txt dsp002.txt`.
   The analyzer accepts multiple reports and keeps different phones
   and sessions separate. A positive gain favors the right-hand mode.
   A nonzero exit status flags an invalid, incomplete or failed comparison.

| Command | Cases | Approximate duration |
|---|---:|---:|
| `dsp-bench quick` | 12 | 1½ minutes |
| `dsp-bench audio` | 38 | 2–3 minutes |
| `dsp-bench video` | 38 | 8 minutes |
| `dsp-bench all` | 74 | 10–12 minutes |

There is no automatic startup or persistent setting change. A missing
fixture or playback failure stops the suite. Earlier cases are flushed
between plays. A partial file can still be inspected manually.

## If the benchmark refuses to start

On build 2d421490 the message `stop playback and check DSP registration`
covers audio bus errors, a failed status request, a playing or paused
track, and a missing AAC or MP3 DSP backend. It appears before the command
checks the card. Use the following in Terminal, one line at a time. Prefix
each line with `fw89 ` on the serial console.

```text
audio status
audio stop
audio status
dsp-bench quick
```

Expect `audio: stop 0`, then `state=stopped` and `dsp-bench: start quick`.
If blocked again, capture the command replies, `dsp-info` and the boot log
lines for `fw89_main: dsp` and `audiod: dsp decoders`. The decoder line
should list `mp3-dsp` and, since D114, `aac-dsp`. A later idle `PW_DOWN refused`
followed by clock gating does not itself trigger this check. Shell replies
may be missing from dmesg, so save them separately.

## Helix comparison

Run `dsp-bench helix` in Terminal with the same card to compare PacketVideo
(auto) and Helix at the same output rate and with the same automatic FIR
policy. The separate `helix-audio` and `helix-video` commands cover the same
plays. The existing `all` and `quick` commands keep the DSP comparisons.
Use the analyzer shipped with the Helix build. The raw `codec` record
includes successful Helix frame decodes and errors. The analyzer rejects
missing Helix activity, unexpected DSP codec activity and decode errors.

| Command | Cases including idle controls | Approximate duration |
|---|---:|---:|
| `dsp-bench helix-audio` | 34 | 2 minutes |
| `dsp-bench helix-video` | 18 | 3½ minutes |
| `dsp-bench helix` | 50 | 5½ minutes |

The [Siemens Helix fork](https://github.com/siemens-mobile-hacks/codec-helix/tree/1147bfa2fb7ec83609a947b1c42f180212f9517a)
is pinned as a submodule. Initialize it with
`git submodule update --init third_party/codec-helix` before building.
SGOLD2 debug and release images link its ARMv5TE kernels and AAC Huffman lookup
table. The optional lower-precision AAC and MP3 coefficients are off.
Ordinary SGOLD2 playback now prefers Helix for MP3 and single-block
AAC-LC, including M4A and the video player's ADTS feed. PacketVideo
still probes AAC for implicit SBR and handles HE-AAC, ADIF and MPEG-2.5 MP3.
Within `dsp-bench`, `auto` and `arm` explicitly select PacketVideo to
preserve the original controls and PCM references. The Helix suites
exercise MP3 and ADTS AAC-LC only.

The audio order is auto, Helix, Helix, auto for each load. Video uses
one auto and one Helix play per load, in that order. No DSP trace or
offline PCM equality check runs in these suites. The two independent
decoders can round differently. The emulator check tests duration, gaps,
dominant frequency and minimum 20 ms tone purity on the output capture.
A tone alone cannot establish fidelity on music. To repeat on the
emulator, use `--suite helix-audio` and `--suite helix-video` with
`test/emu/dsp_bench_test.py`.

### Memory-timed emulator measurements

Both EL71 and S75 ran the two separate suites on debug firmware from
the working tree based on `6ebfa55` with the Helix changes committed as
`1539037a` and `28025f30`. Each cell gives auto → Helix. Busy time is
milliseconds per second of playback without the worker. JPEG/s is
measured during the separate concurrent Pictures workload.

| File | EL71 busy | EL71 JPEG/s | S75 busy | S75 JPEG/s |
|---|---:|---:|---:|---:|
| AAC 16 kHz | 304 → 292 | 19.82 → 20.66 | 313 → 279 | 20.35 → 20.34 |
| MP3 16 kHz | 317 → 300 | 20.23 → 19.90 | 297 → 280 | 19.96 → 19.50 |
| AAC 44.1 kHz | 377 → 351 | 18.63 → 18.80 | 358 → 334 | 18.56 → 19.24 |
| MP3 44.1 kHz | 423 → 353 | 17.11 → 19.37 | 404 → 335 | 17.27 → 18.37 |

| Video sound | EL71 UI fps | EL71 UI fps with worker | S75 UI fps | S75 UI fps with worker |
|---|---:|---:|---:|---:|
| AAC 16 kHz | 24.54 → 24.44 | 24.73 → 24.02 | 21.46 → 22.12 | 21.23 → 21.73 |
| MP3 16 kHz | 24.44 → 23.85 | 23.91 → 24.10 | 19.64 → 20.48 | 18.75 → 20.21 |
| AAC 44.1 kHz | 22.92 → 23.13 | 22.99 → 23.30 | 13.99 → 16.89 | 14.42 → 17.05 |
| MP3 44.1 kHz | 18.12 → 23.32 | 17.87 → 23.24 | 9.72 → 15.99 | 9.39 → 16.23 |

All 96 plays completed without reported underruns or tone gaps. Minimum
purity was 0.99649. The 16 kHz AAC normal audio comparisons on both
boards and the corresponding S75 video comparison include FIR fallback.
Under heavy video load extra decoded frames can use the freed CPU. For
example, S75 MP3 44.1 kHz video with the worker gained 6.84 UI fps while
JPEG throughput fell from 0.75 to 0.60/s. Treat small changes cautiously,
especially the single video pairs. These measurements are emulator data.

## EL71 handset results, 16 December 2026

The handset reports `dsp001.txt` (quick, 12 cases) and `dsp002.txt`
(Helix, 50 cases) came from build `2d42149+`, governor enabled, volume 4.
Every case started and ended at 208 MHz. Both suites finished with rc=0.
Across 37 audio plays and 21 video plays the counters recorded zero
underruns, starvation events, decoder errors or DSP fallbacks. The other
four cases were idle controls. Both standalone Pictures runs delivered
20.95 JPEG/s. The logs establish completion and timing. They contain
no analog capture or listener assessment.

### Which decoder leaves more ARM time?

The Helix suite compares two ARM decoders at the same output rate.
The tables show PacketVideo → Helix. Audio values are medians of two
runs per mode per load. Busy time measures whole-phone CPU use without
the worker. JPEG throughput comes from separate concurrent plays.

| Audio | ARM busy ms/s | Concurrent JPEG/s | Change in JPEG/s |
|---|---:|---:|---:|
| AAC 16 kHz mono | 203.58 → 181.59 | 15.84 → 16.31 | +3.0% |
| MP3 16 kHz mono | 208.32 → 200.39 | 16.08 → 15.76 | −2.0% |
| AAC 44.1 kHz stereo | 350.94 → 314.31 | 13.05 → 13.73 | +5.2% |
| MP3 44.1 kHz stereo | 347.41 → 345.74 | 13.15 → 13.47 | +2.4% |

AAC stereo is the strongest candidate. Both Helix busy measurements
(309.62 and 319.01 ms/s) beat both PacketVideo measurements (346.84 and
355.04). Both Helix worker rates also exceeded both control rates. That
saves about 3.66 percentage points of total ARM capacity. For MP3 stereo
the busy measurements overlap and the worker gain is about one additional
JPEG per play. Confirm with longer music before changing defaults.

### Video remains CPU limited

Each cell in the first two columns of results is UI frames per second
for the same 320×240 MPEG-4 Part 2 source at 25 fps. Each comparison has
one play per mode, always PacketVideo first. The final column counts JPEGs
completed during each whole worker case, so a change of one is small.

| Video soundtrack | Without worker | With worker | JPEG count |
|---|---:|---:|---:|
| AAC 16 kHz | 13.27 → 15.51 | 12.92 → 15.38 | 6 → 7 |
| MP3 16 kHz | 12.51 → 14.85 | 12.44 → 13.00 | 6 → 6 |
| AAC 44.1 kHz | 9.88 → 11.06 | 9.89 → 9.54 | 2 → 2 |
| MP3 44.1 kHz | 10.24 → 9.89 | 9.73 → 9.48 | 2 → 3 |

Without the worker the ARM was 96.9–99.0% busy. Helix AAC 16 kHz raised
UI frames from 160 to 187, reduced late frames from 50 to 32 and reduced
dropped frames from 43 to 29. Even this fastest run delivered only 62%
of the source frame rate. For MP3 stereo the emulator predicted a gain
from 18.12 to 23.32 fps. The phone delivered four fewer UI frames with
Helix (123 → 119). Use handset measurements for decoder choices. These
clips do not exercise the separate S75 H.263 artifact report.

### DSP command costs on the phone

The quick run covers just 16 kHz mono AAC. Its audio comparison keeps
DSP FIR interpolation active on both sides and adds DSP pre-rotation.
The live DSP path recorded 31 rotations and the offline PCM hashes
matched. ARM busy time increased from 208.76 to 217.07 ms/s and worker
throughput fell from 16.79 to 16.37 JPEG/s. With one pair and variation
between runs, this gives no evidence of a capacity gain.

The quick video comparison instead keeps audio decoding on ARM and
moves FIR interpolation to the DSP. Busy time fell from 988.49 to
979.22 ms/s. UI throughput rose from 12.61 to 12.77 fps (152 → 154
frames) and the worker completed five JPEGs instead of three.

Both traces reported zero acknowledgement spins, slot retries, missed
chains, timeouts and DSP errors. The audio trace recorded 151 command
56 interrupts. The video trace recorded 7,971 command 57 interrupts
including 6,951 chained submissions. The 1,020 video FIR groups spent
1,365 ms in semaphore waits in aggregate. The longest delay from final
interrupt to caller resumption was 114.7 ms, compared with 1.2 ms for
audio-only FIR. This suggests measuring scheduling delays under video
load. A sleeping caller can leave the ARM available to other threads.
These elapsed times overlap and cannot be added to CPU busy time.

Run `dsp-bench all` on the same phone with unchanged settings to cover
MP3 DSP synthesis and the 44.1 kHz DSP paths. Neither is exercised by
the two reports above. Repeat `dsp-bench helix-video` to check the
single-pair video results.

### Full EL71 suite, dsp003.txt

Build `2d42149+`, volume 1, governor enabled, 208 MHz at both endpoints.
All 74 cases returned success, but only 72 passed the analyzer. There
were no reported underruns, starvation events, decoder errors or DSP
fallbacks. The report has no timestamps to align individual cases with
the [EL71 charging fault](powerd.md#el71-overvoltage-event-with-the-cable-attached).

Both AAC PCM checks matched. Adding the DSP transform used more ARM
time and slowed the concurrent Pictures worker at both rates. Values
are medians of two plays per mode and load.

| Audio | ARM busy ms/s, auto → DSP | Pictures JPEG/s, auto → DSP |
|---|---:|---:|
| AAC 16 kHz | 205.95 → 227.23 | 16.79 → 16.05 |
| AAC 44.1 kHz | 355.61 → 468.14 | 13.34 → 10.81 |

For 16 kHz video, moving FIR interpolation to the DSP increased median
UI throughput from 12.56 to 12.79 fps for AAC and 12.23 to 12.53 fps
for MP3. ARM busy time fell by 2.57 and 5.17 ms/s respectively.
Both modes kept audio decoding on ARM. For 44.1 kHz AAC video, enabling
DSP transforms used 986.70 versus 985.38 ms/s on auto.

**MP3 correctness remains open.** Rebuilding the ARM926 integer model
with the benchmark clips reproduced both reference pairs. Both phone
ARM hashes matched, but the phone DSP hashes differed from the model.

| Clip | Model SHA-256 prefix | Handset DSP SHA-256 prefix |
|---|---|---|
| m16 | `b5863b468d55cc25` | `c496fa23f39bf287` |
| m44 | `2150735ee49bc2a2` | `18eda43a0b55a142` |

Keep the MP3 synthesis results excluded. The known rounding differences
are already in the model. Comparing PCM by granule would locate the first
difference. In the m44 audio trace commands 55 and 59 spent 320.686 ms
in semaphore waits and zero time spinning across 3.130 s. Only setup
command 32 polled in the suite. Wait time measures elapsed time and
cannot be counted as ARM busy time.

## What is being compared?

All four videos share one MPEG-4 Part 2 stream at 320 × 240, 25 fps.
The audio files contain three seconds of tone and the videos twelve.
`a16` and `m16` are mono AAC and MP3 at 16 kHz. `a44` and `m44` are
stereo at 44.1 kHz. The PCM output device always uses the DSP.

| Workload | Control | Candidate | What changes |
|---|---|---|---|
| Audio files | auto | dsp | Allow the partial AAC or MP3 transform backend. Both use the same interpolation policy. |
| 16 kHz video | arm | auto | ARM versus automatic DSP FIR interpolation. Both decode audio on ARM. |
| 44.1 kHz video | auto | dsp | Allow DSP transforms at the native output rate. |

The live paths can refill on ARM. The MP3 DSP backend handles synthesis,
and the live AAC path can offload pre-rotation. A positive work count
confirms the corresponding operations ran. It does not mean the entire
codec ran on the DSP. The `fallback` fields count driver refusals.
A decoder may also choose ARM before calling the driver.

Two idle cases measure background CPU use and the JPEG worker alone.
For each clip, normal playback runs in control, candidate, candidate,
control order. That order repeats with the JPEG worker. Quick uses a
single pair per load for a16. The final candidate run collects detailed
DSP timing with the JPEG worker stopped. These trace runs are excluded
from throughput comparisons. On audio traces a separate offline decode
also compares ARM and DSP PCM SHA-256 and records the amount of DSP work.
A checksum match cannot detect glitches introduced later in the output
path. Listen to playback or capture the analog output to check those.

## Interpreting offline PCM hashes

For AAC both backends should produce identical PCM. MP3 synthesis has
a known rounding difference. For the supplied card, the analyzer accepts
the exact pair of SHA-256 digests from the ARM926 PacketVideo decoder and
the independent DSP integer model. It labels this `verified-mp3-rounding`.
On m16, 7,359 of 48,000 samples were one unit lower in signed 16-bit PCM.
On m44 it was 40,426 of 264,600 samples. All other samples matched.
The raw report preserves `equal=0`. A different encoder build can generate
different files. A new mismatched pair is excluded until verified.

To reproduce these references, build the model with the `prepare()`
function in `test/emu/mp3_dsp_test.py`, then run the following from FW89
with the generated files under `tmp/card`.

```sh
PYTHONPATH=test/emu python3 -c 'import mp3_dsp_test as m; m.prepare()'
for clip in m16 m44; do
    for backend in pvmp3 mp3-dsp; do
        qemu-arm -cpu arm926 build/mp3-model/pcmdec.elf -M 0 -b "$backend" \
            -o "tmp/$clip.$backend.pcm" "tmp/card/Audio/dsp/$clip.mp3"
        sha256sum "tmp/$clip.$backend.pcm"
    done
done
```

## Reading a report

- `cpu` gives wall, idle and busy microseconds for the whole phone and
  the running clock at each endpoint. For normal playback compare busy
  milliseconds per second. Busy time includes interrupts, scheduling,
  decoding and other tasks. The endpoints cannot rule out a clock change
  in the middle.
- `pictures` counts completed 160 × 120 JPEG decodes through the Pictures
  app's `fw89_picture_open_mem` API at priority 1. The source stays in
  RAM. The worker has no window and does not compete for SD card reads.
  It uses runnable ARM time so total CPU utilization with it enabled
  is expected to be high. Compare pictures/s and the percentage of its
  standalone rate. This measures the decoder workload, excluding UI
  composition. It cannot predict every game's performance.
- `pcm` records hardware underruns, audio service starvation, reserve,
  output frames, decoder and output time, and maximum cache wait. Some
  silence blocks are normal during startup or drain. Check `video ui`
  for frames actually presented. Compare late and skipped frames as
  well as audio continuity before treating extra JPEG throughput as a win.
- `dsp-prof` separates thread submissions, interrupt chains, missed
  chains, retries, acknowledgement spins, timeouts and errors. Commands
  55, 56, 57, 58 and 59 are MP3 window, AAC rotation, FIR, AAC FFT and
  MP3 DCT. Short setup transfers such as 32 can poll.
- `dsp-time` and `dsp-max` give totals and maxima in elapsed microseconds.
  Lock and slot time are within preparation. The semaphore includes time
  spent in other threads. Resume starts at the last IRQ2. Spin is time
  in acknowledgement checks when polling occurred. TX and RX measure
  shared-memory staging. These intervals can overlap and include
  preemption. Do not sum them into CPU consumption. See the
  [command timing investigation](video-audio-dsp.md#does-the-arm-spin-while-a-codec-command-runs).

## Emulator check

With the board's fullflash variable set, run
`python3 test/emu/dsp_bench_test.py --board el71 --no-build` after
building debug firmware. Substitute `s75` for S75. The default quick
check reads the actual card report and checks recorded tones for duration
and gaps. Use `--suite audio`, `video` or `all` for the longer experiments.
Memory timing is enabled. These checks validate the experiment. Physical
measurements still require the corresponding handset.
