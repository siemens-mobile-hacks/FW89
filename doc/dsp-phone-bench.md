# Measuring playback on a phone

`dsp-bench` measures how much ARM time audio and video playback leave for other apps on an EL71 or
S75, and which decoder leaves more. This describes how to run it, how to read a report, and the
handset results behind the choice of decoders.

Every comparison uses normal playback. First check for underruns, a short play or audible defects.
Then compare how many JPEG pictures the phone can decode each second alongside the sound, and for
video the displayed frames as well. A faster offline decoder alone doesn't show that another app can
do more work. The phone and the emulator can disagree (below): use handset measurements to choose
decoders.

## On the handset

The regular EL71 and S75 firmware includes the `fw89 dsp-bench` diagnostic command.

1. Generate the files on a PC with FFmpeg and libmp3lame:
   `python3 tools/dsp_profile_media.py --out tmp/card` (it refuses to replace existing files unless
   invoked with `--force`). Copy the `Audio/dsp` and `Videos/dsp` folders to the same locations on
   the memory card, including `Videos/dsp/work.jpg`. The media takes about 7 MB. Keep another 1 MB
   free for reports.
2. Use normal audio settings. For direct output on the phone's own speaker or headset put
   `audio.dsp_decoders = 4` in `/card/fw89-test.cfg`; without it the ARM decodes there. Remove the line
   after the test. Leave the
   slider open, stop other playback and wait for the SIM, network and media scan to settle. Choose a
   comfortable low volume before starting. The 997 Hz test tone repeats. Keep the output device,
   volume, CPU cap, power source and radio conditions fixed for a comparison. Avoid calls and key
   presses during a run.
3. Close video and any game using audio. In Terminal enter `audio status`. If it shows
   `state=paused` or `state=playing`, enter `audio stop` and check that `audio status` says
   `state=stopped`. A paused track blocks the benchmark even when the speaker is silent.
4. In Terminal enter `dsp-bench quick` (on the serial console every command here takes the prefix
   `fw89 `). No PC is needed during playback. The first seconds are quiet. The video opens in the
   ordinary player. Return to Terminal at the end and look for
   `dsp-bench: done /card/dsp001.txt rc=0`. Every run uses a new number. The last line in the file
   must be `done rc=0`, which confirms that the suite finished, not that every measurement is good.
5. Run `dsp-bench all` for the full comparison, or the shorter commands below separately. Let the
   phone finish writing, then copy the numbered text files from the root of the card. Keep the raw
   files, including failures. Note the model, speaker or headset, power source, network conditions
   and any audible glitches or picture defects, with the approximate time. A second full run after
   a reboot is useful if results are close.
6. On the PC run `python3 tools/dsp_profile_report.py dsp001.txt dsp002.txt`. The analyzer accepts
   multiple reports and keeps different phones and sessions separate. A positive gain favors the
   right-hand mode. A nonzero exit status flags an invalid, incomplete or failed comparison.

| Command | Compares | Cases | Approximate duration |
|---|---|---:|---:|
| `dsp-bench quick` | DSP, one clip | 12 | 1½ minutes |
| `dsp-bench audio` | DSP, audio files | 38 | 2–3 minutes |
| `dsp-bench video` | DSP, video | 38 | 8 minutes |
| `dsp-bench all` | both of the above | 74 | 10–12 minutes |
| `dsp-bench helix-audio` | PacketVideo and Helix | 34 | 2 minutes |
| `dsp-bench helix-video` | PacketVideo and Helix | 18 | 3½ minutes |
| `dsp-bench helix` | both of the above | 50 | 5½ minutes |

Nothing starts at boot and no setting changes. A missing fixture or playback failure stops the
suite. Earlier cases are flushed between plays, so a partial file can still be read by hand.

## If the benchmark refuses to start

| Message | What to do |
|---|---|
| `audio bus open failed`, `audio status failed` | audiod isn't answering: save the boot log |
| `audio paused, run audio stop first` (or `playing`) | `audio stop`, then `audio status` until it says `state=stopped` |
| `mp3-dsp or aac-dsp not registered, check dsp-info` | the boot log's `audiod: dsp decoders` line should list `mp3-dsp` and `aac-dsp`; save it with `dsp-info` and the `fw89_main: dsp` lines |
| `check /card/Videos/dsp/work.jpg` | the card's files are missing |

Shell replies may be missing from dmesg, so save them separately.

## What is being compared

All four videos share one MPEG-4 Part 2 stream at 320 × 240, 25 fps. The audio files contain three
seconds of tone and the videos twelve. `a16` and `m16` are mono AAC and MP3 at 16 kHz. `a44` and
`m44` are stereo at 44.1 kHz. The PCM output device always uses the DSP.

| Mode | Decoder |
|---|---|
| `arm` | PacketVideo, without FIR interpolation on the DSP |
| `auto` | PacketVideo, with FIR interpolation where it applies |
| `dsp` | `mp3-dsp` or `aac-dsp`: synthesis as DSP jobs, direct output for the audio files |
| `helix` | Helix alone, on the ARM |

`auto` and `arm` choose PacketVideo on purpose, so that reports stay comparable; ordinary playback
prefers the DSP jobs and then Helix.

| Workload | Control | Candidate | What changes |
|---|---|---|---|
| Audio files | auto | dsp | where the synthesis runs, and the PCM's way to the output |
| 16 kHz video | arm | auto | FIR interpolation on the ARM or the DSP |
| 44.1 kHz video | auto | dsp | where the synthesis runs (with readback) |
| Helix suites | auto | helix | the ARM decoder |

Two idle cases measure background CPU use and the JPEG worker alone. For each clip, normal playback
runs in control, candidate, candidate, control order, and that order repeats with the JPEG worker.
`quick` uses a single pair per load for a16, and the video plays of the Helix suites one play per
mode and load.

In the DSP suites a final candidate run collects detailed DSP timing with the JPEG worker stopped.
These trace runs are left out of the throughput comparisons. On audio traces a separate offline
decode also compares the DSP's PCM with the C model of the same jobs: they must be equal, sample for
sample. A match can't detect glitches introduced later in the output path. Listen to playback or
capture the analog output for those.

A positive work count confirms that the operations ran on the DSP. The `fallback` fields count
driver refusals; a decoder may also choose the ARM before calling the driver. The analyzer rejects
missing Helix activity, unexpected DSP codec activity and decode errors.

## Reading a report

- `cpu` gives wall, idle and busy microseconds for the whole phone and the running clock at each
  endpoint. For normal playback compare busy milliseconds per second. Busy time includes interrupts,
  scheduling, decoding and other tasks. The endpoints can't rule out a clock change in the middle.
- `pictures` counts completed 160 × 120 JPEG decodes through the Pictures app's
  `fw89_picture_open_mem` API at priority 1. The source stays in RAM. The worker has no window and
  doesn't compete for SD card reads. It uses runnable ARM time, so total CPU utilization with it
  enabled is expected to be high. Compare pictures/s and the percentage of its standalone rate. This
  measures the decoder workload without UI composition. It can't predict every game's performance.
- `pcm` records hardware underruns, audio service starvation, reserve, output frames, decoder and
  output time, and maximum cache wait. Some silence blocks are normal during startup or drain. With
  direct output (`direct=`) no blocks or frames pass through the ARM. Check `video ui` for frames
  actually presented. Compare late and skipped frames as well as audio continuity before treating
  extra JPEG throughput as a win.
- `dsp-prof` separates thread submissions, interrupt chains, missed chains, retries,
  acknowledgement spins, timeouts and errors, for the memory commands 32–35, FLAC's 53 and 54 and
  the FIR's 57. Jobs are not commands: they show in `codec`. Short setup transfers such as 32 can
  poll.
- `dsp-time` and `dsp-max` give totals and maxima in elapsed microseconds. Lock and slot time are
  within preparation. The semaphore includes time spent in other threads. Resume starts at the last
  IRQ2. Spin is time in acknowledgement checks when polling occurred. TX and RX measure
  shared-memory staging. These intervals can overlap and include preemption. Don't sum them into CPU
  consumption. See the
  [command timing investigation](video-audio-dsp.md#does-the-arm-spin-while-a-codec-command-runs).

## Results on an EL71

Reports from the owner's EL71 at 208 MHz, governor enabled. No case showed an underrun, starvation,
a decoder error or a DSP fallback. The reports contain no analog capture or listener assessment.
Not measured on a handset yet: MP3 and AAC synthesis as DSP jobs, and direct output.

### Which decoder leaves more ARM time?

PacketVideo → Helix at the same output rate. Values are medians of two runs per mode and load.
Busy time measures whole-phone CPU use without the worker. JPEG throughput comes from separate
concurrent plays; the worker alone reaches 20.95 JPEG/s.

| Audio | ARM busy ms/s | Concurrent JPEG/s | Change in JPEG/s |
|---|---:|---:|---:|
| AAC 16 kHz mono | 203.58 → 181.59 | 15.84 → 16.31 | +3.0% |
| MP3 16 kHz mono | 208.32 → 200.39 | 16.08 → 15.76 | −2.0% |
| AAC 44.1 kHz stereo | 350.94 → 314.31 | 13.05 → 13.73 | +5.2% |
| MP3 44.1 kHz stereo | 347.41 → 345.74 | 13.15 → 13.47 | +2.4% |

Stereo AAC gains clearly: both Helix runs beat both PacketVideo runs, in busy time and with the
worker. That saves about 3.66 percentage points of total ARM capacity. For stereo MP3 the busy
measurements overlap, and the worker gain is about one JPEG per play; longer music should be
measured before drawing conclusions about MP3.

### Video is CPU limited

UI frames per second for a 320×240 MPEG-4 Part 2 source at 25 fps, PacketVideo → Helix, one play per
mode. The last column counts JPEGs completed during each whole worker case, so a change of one is
small.

| Video soundtrack | Without worker | With worker | JPEG count |
|---|---:|---:|---:|
| AAC 16 kHz | 13.27 → 15.51 | 12.92 → 15.38 | 6 → 7 |
| MP3 16 kHz | 12.51 → 14.85 | 12.44 → 13.00 | 6 → 6 |
| AAC 44.1 kHz | 9.88 → 11.06 | 9.89 → 9.54 | 2 → 2 |
| MP3 44.1 kHz | 10.24 → 9.89 | 9.73 → 9.48 | 2 → 3 |

Without the worker the ARM was 96.9–99.0% busy, and even the fastest run delivered only 62% of the
source frame rate. The emulator predicted a gain from 18.12 to 23.32 fps for stereo MP3, where the
phone delivered four frames fewer with Helix.

### FIR interpolation on the DSP

Moving the interpolation of 16 kHz video sound to the DSP helps slightly (medians of two plays,
audio decoded on the ARM on both sides):

| Video soundtrack | UI fps, ARM → DSP FIR | ARM busy |
|---|---:|---:|
| AAC 16 kHz | 12.56 → 12.79 | −2.57 ms/s |
| MP3 16 kHz | 12.23 → 12.53 | −5.17 ms/s |

One trace recorded 7,971 command 57 interrupts, 6,951 of them chained, with no spins, retries,
missed chains, timeouts or errors. Under video load the longest delay from the final interrupt to
the caller's resumption was 114.7 ms, against 1.2 ms for audio alone; a sleeping caller leaves the
ARM to other threads.

## Emulator check

With the board's fullflash variable set, run `python3 test/emu/dsp_bench_test.py --board el71
--no-build` after building the firmware (`s75` for the S75). The default quick check reads the
actual card report and checks the recorded tones for duration and gaps. It runs without a cell, so
that no packet channel takes the DSP during a case. `--suite` takes the other suites' names; the
Helix suites also check the tone's frequency and purity. Memory timing is enabled. These checks
validate the experiment, not the phone's speed, and a tone can't establish fidelity on music.

Memory-timed emulator results, PacketVideo → Helix, for comparison with the handset's:

| File | EL71 busy ms/s | EL71 JPEG/s | S75 busy ms/s | S75 JPEG/s |
|---|---:|---:|---:|---:|
| AAC 16 kHz | 304 → 292 | 19.82 → 20.66 | 313 → 279 | 20.35 → 20.34 |
| MP3 16 kHz | 317 → 300 | 20.23 → 19.90 | 297 → 280 | 19.96 → 19.50 |
| AAC 44.1 kHz | 377 → 351 | 18.63 → 18.80 | 358 → 334 | 18.56 → 19.24 |
| MP3 44.1 kHz | 423 → 353 | 17.11 → 19.37 | 404 → 335 | 17.27 → 18.37 |
