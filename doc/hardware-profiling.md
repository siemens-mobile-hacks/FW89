# Profiling playback on a real EL71

## What the phone already tells us

The November 16 EL71 release log contains two very different playback failures.
These are separate plays, not a controlled comparison between builds.

| Source | Active seconds | Decoded/s | Taken by UI/s | Dropped after decoding | Packets skipped |
|---|---:|---:|---:|---:|---:|
| H.264 320×240 at 25 fps | 52.99 | 0.89 | 0.42 | 25 of 47 | 1,112 |
| H.264 320×180 at 15 fps | 31.47 | 9.18 | 7.82 | 42 of 289 | 183 |
| H.263 320×240 at 15 fps | 14.20 | 6.48 | 6.34 | 1 of 92 | 121 |
| H.263 132×176 at 25 fps | 18.47 | 23.50 | 9.42 | 258 of 434 | 24 |

In the last row the engine published 176 pictures and the UI took 174.
Investigate why frames arrived late before tuning UI handoff. In the first
row measure how much time went into finding the next usable picture, reading
the card, feeding audio and decoding. Dividing 52.99 seconds by 47 would
charge all that time to the decoder. A skipped packet need not be one frame.
UI uptake does not prove that the display transfer finished or pixels were correct.

Do not identify clips by dimensions alone. The log covers both the test
card and other material. The [earlier display measurements](spikes/S-display-path.md)
also give a reason to distrust absolute emulator timings. One CPU conversion
took 14.8 ms on EL71 and 4.9 ms in the emulator. That was an ARGB benchmark,
not a correction factor for video.

## Available today

On release firmware, play a clip, stop it or let it finish, then copy
`/data/fw89var/logs/dmesg.log` and, if rotated, `dmesg.old.log` after the log
writer flushes. It normally wakes every 30 seconds and also at shutdown.
There is no need for a cable during playback. Run on the PC

```sh
python3 tools/video/playback_report.py dmesg.old.log dmesg.log > playback.csv
```

Pass only the files present, oldest first. The tool also reads serial logs.
Use the log and line number to join each play with the test order. It leaves
unavailable values blank. `drop_pct` uses decoded pictures as its denominator,
`direct_pct` uses UI pictures. From 51096774, [video timing](video.md)
adds lateness, audio format and key spacing. The smoothed decode estimate
is neither a cumulative timer nor a hardware CPU measurement.

For a first breakdown on a debug image record these serial commands. Capture
the replies on the PC as the debug shell excludes replies from dmesg.
Use the same boot mode on both runs.

```text
fw89 paging
fw89 dsp-info
fw89 cpu-info reset
fw89 gfx-stats reset
fw89 video open /card/COMPARE/A15.mp4
```

After playback, collect the following.

```text
fw89 gfx-stats
fw89 cpu-info
fw89 dsp-info
fw89 paging
```

Compare CPU residency, actual bus clocks, video conversion and copy, direct
send, DMA completion, PCM underruns and DSP fallback. Use counter differences
only within a session where the counter did not reset. These windows include
command and startup time. RAM boot can add card reads for paging. Compare
flashed release to flashed release for the final result.

## H.263 on the EL71 debug image

The debug Video package automatically profiles H.263 and H.263+ at stop or
end. No serial connection or settings file is needed. Install `video.pkg89`
through Files on a matching debug image with the packaged video engine
(D131). The package includes the player and the `videoengine.elf` library.
Opening the library as a program cannot start playback. Close other apps
first. Reinstall the original Video package to remove the instrumentation.

Use the same 30-second source for each encode, full detail, compact off,
overlay hidden, no seeking, one play to completion per file. Keep screen
orientation, power and radio settings fixed. In this sequence I means IMA
ADPCM and A means AAC. Use 32 kHz mono for both. The last two clips compare
audio with identical encoded pictures. If AAC switches to ARM on first
use, play H12A again in the same boot to separate startup recovery.

```sh
for fps in 10 15 25 12; do
    python3 tools/video/convert.py --preset el71-hq --fps "$fps" --audio ima source.mkv "H${fps}I.mkv"
done
python3 tools/video/convert.py --preset el71-hq --fps 12 --audio aac source.mkv H12A.mkv
python3 tools/video/playback_report.py --stages dmesg.old.log dmesg.log > stages.csv
```

At 10 and 12 fps the preset requests one key per second. At 15 and 25 fps
it requests one every eight frames. Compare `key_ms` too. The CSV joins
to the normal report by log and summary line number. An incomplete group
with fewer stages than the footer specifies is discarded. Rotation can
split a group, so concatenate both files in order before parsing if needed.

The engine reads the STM clock through `gfx_now()`. Fixed bins and sums
are kept in RAM during active playback. Pauses, seek preroll and the audio
tail are excluded. Each stage reports calls, total, an upper bound on
the 95th percentile and maximum elapsed microseconds. Preemption is included.

- `key` and `inter` time FFmpeg send calls by packet flag, including any
  discarded packets. `drain` is a null send. `receive` includes empty polls.
  Compare combined codec time per decoded picture with the frame budget.
- `read` times file reads. `demux` excludes those nested reads but includes
  seeks. `audio` measures synchronous audiod requests only. It cannot
  measure the CPU time of the separate sound decoder.
- `rgb` and `vuy` time conversion. `buffer` is a wait for a lent display
  buffer. `wait` covers timed sleeps for pacing and recovery.
- UI `copy`, `direct` (callback duration) and `ui_gap` (interval between
  distinct pictures taken) overlap worker time. Do not add them to decoder
  time. A returned callback does not prove that the panel finished drawing.
- `video h263` reports bytes read and time by lag level. Levels 0 through 3
  mean normal, discard nonreferences, also skip loop filtering, and keys
  only. These are requested policies. A stream may have no disposable frames.

## Proposed first implementation for release firmware

The following controls and records are a design. Only the measurements above
are in the current release. Prioritize one automatic, bounded report the
owner can collect from Files, without a special image or serial console.

1. Add **Profile next playback** in the player options. Arm one play in RAM,
   consume the request on open and disarm on failure, close or reboot. Give
   the debug console an equivalent command. Keep profiling off by default.
   Reserve a profile ID and record board, build hash, boot mode, CPU cap,
   actual clocks, viewport, rotation, overlay, codec/profile, audio backend,
   output rate and duration. Use an optional test ID instead of a filename.
2. Use the engine's `measure_start`, `measure_stop` and `measure_finish`
   boundaries. Report open-to-preview separately. Exclude pause, seek
   preroll and audio tail. Split active time by changes in orientation,
   display path or audio clock. For repeatable runs, keep startup, then a
   fixed 20-second steady interval beginning 5 seconds into playback, then
   totals. Mark incomplete intervals. Keep the last valid sample on stop.
3. Expose a platform microsecond clock using the existing `gfx_now()` STM
   source. The 10 ms OS tick is too coarse for the 40 ms frame budget at
   25 fps. Subtract unsigned 32-bit timestamps for short spans, accumulate
   in 64 bits. Keep counts, total, maximum and fixed histogram bins with
   upper edges of 0.25, 0.5, 1, 2, 4, 8, 16, 24, 32, 40, 60, 80, 120,
   250 and 500 ms plus overflow. Report percentile buckets as bounds.
4. Keep single-writer counters per thread. Snapshot the existing CPU,
   graphics, PCM and paging totals at boundaries without resetting global
   counters. Add a snapshot API alongside `gfx_stats_print` and enable
   only the selected timing hooks in an armed release. No heap allocation,
   file I/O, printing or lock per sample. Target at most 8 KiB of extra
   RAM for basic counters. Freeze at stop, then emit numbered lines with
   ID and a final record, under 3 KiB total, through the existing log writer.
   Reject incomplete reports on the host. Keep filenames and media data out.

| Instrument here | Record | What it distinguishes |
|---|---|---|
| `io_read`, window refill, seek | Physical read calls, bytes, latency, refills, seeks, short reads | Slow card or FAT stalls versus buffered reads |
| `av_read_frame`, packet dispatch | Demux time excluding nested reads, packet counts and bytes, queue empty/full time | Parsing, starvation and backpressure |
| `avcodec_send_packet`, `avcodec_receive_frame` | Separate elapsed times, packets consumed, output types, no-output calls, drain time | Decode cost versus reordering and waiting for output |
| `catch_up`, `set_lag`, `present` | Time in each lag level, jumps, rejected key flags, lateness before conversion, intentional waits, longest gap between UI frames | Late decoding, bad restart metadata, overly aggressive skipping and bursts |
| Audio feed and audiod worker | Queue minimum, blocked feed time, PCM underrun duration, audio vs system clock, discontinuities, DSP busy time and fallback | Audio-driven stalls versus codec saturation |
| Scale, publish, UI and DIF completion | Per-path pixels and time, publish-to-take delay by frame sequence, transfer duration and completed frames | ARM conversion, contention, display bandwidth and missed updates |

Measure wall time around the codec calls themselves. End the receive timer
before calling `present`. Count nested file reads once. Use a separate
timeline for audiod, the UI and asynchronous DMA. Their times overlap and
must not be summed as CPU load. Track wall time left unattributed in the
video thread. Keep at most eight worst stalls with media timestamp, stage,
lag, queue fill, audio lead and elapsed time. Export after playback only.

## Second step when a stage is expensive

Sample the interrupted PC in the existing GPTU tick ISR in
`os/nuttx/arch/pmb887x/pmb887x_timer.c` before scheduler processing.
Use the saved ARM context, once per physical interrupt, even if several
logical ticks are due. Leave the watchdog, interrupt priority and tick
frequency unchanged. Use resident code and storage. No stack walk, symbols,
allocation or logging in interrupt context. Record PC, interrupted task ID
and a small phase tag in a preallocated 4,096 × 8-byte buffer. Refuse this
optional mode if 32 KiB is unavailable. Freeze when full and report gaps
and lost samples. At nominal 100 Hz a 30-second run yields about 3,000
samples. Check actual coverage against STM elapsed time.

Dump the buffer to a separate file after stopping, with format version,
board, firmware hash, load addresses, sample count and CRC. Use the exact
unstripped ELF on the PC. Resolve addresses against executable ranges,
normalize the Thumb bit and group by thread, function and source line.
Retain unknown PCs and idle as separate categories. JIT addresses require a
matching method-range map. Never assign them to the nearest ELF symbol.
The same sampler can profile Java with `java_write`, `java_wait` and
`java_direct` counters. Fixed 100 Hz sampling can alias 25 fps playback.
Repeat with different start phases, compare against stage timers, and
report masked-IRQ blind spots. A PC histogram cannot measure blocked time.

## Hardware acceptance plan

- Keep a manifest with SHA-256 of each file, its card path, build, board,
  test order and power state. Keep the card, CPU limit, volume, radio
  activity, orientation and overlay fixed. Use the same bytes in a
  memory-timed emulator run. Never pool debug, release and RAM boot results.
- Start with `COMPARE/A15.mp4`, `COMPARE/C25.mp4` and `STEP25/W256.mp4`.
  Include the small H.263 clip when identified. Keep `25fps.mkv` as the
  S75 correctness control. Compare the original audio with a video-only
  stream copy, then compare windowed and full screen one change at a time.
  A muted track can still be decoded. Record the selected clock in each case.
- Alternate baseline and candidate for at least three paired plays. Separate
  cold from warm starts. Report median and range for UI fps, longest UI gap,
  late frames, underruns and A/V drift. Compare the same on-screen content,
  including around skipped frames. The H.263 regression made the higher
  frame count visually worse.
- Measure profiler overhead first on identical firmware with profiling off,
  counters on and PC sampling on. Target under 2% change in median UI fps
  for counters, under 5% for sampling, no extra underruns and no increase
  in long stalls. Repeat inconclusive pairs. Shrink instrumentation before
  using a result outside those bounds.
- Test timestamp wrap, partial logs, pause, seek, stop, EOF, full buffers,
  unavailable storage and the disabled path. In the emulator inject a slow
  read, a decode delay and a delayed display completion separately. Each
  should increase the corresponding bucket. Require a repeatable gain on
  EL71 before calling an emulator improvement a hardware improvement.

## EL71 widescreen follow-up, 2026-12-21

Use the [same source](emu-gaps/2026-12-21-el71-h263-display-timing.md)
and IMA commands, adding `--no-pad` for W12I and W15I. Play W15I with
the first profiler, then install the new Video package and play W15I,
W12I and the original H15I. Compare the same clip across packages first.
Compare the two sizes within a package separately. The two encodes have
different macroblock boundaries. Removing the bars does not guarantee
a smaller file.

In the memory-timed EL71 emulator with full-screen direct output, the
first profiler on W15I averaged 3.04 ms per VUY conversion and displayed
13.33 fps. The new loop averaged 1.33 ms and displayed 14.67 fps. The
new package on H15I averaged 1.75 ms and 13.60 fps. Direct callback time
was 12.65 ms on W15I and 16.73 ms on H15I. W12I reached 11.70 fps.
All four runs completed with zero reported audio underruns. These are
single runs. Handset comparison is pending.

For 180 × 320, ARM926 guest instructions in vscale_vuy_420_armv5te
fell from 217,600 to 179,520 per picture. For 240 × 320 the counts
were 237,280 and 237,440. A trial writing eight pixels at once increased
both counts (235,840 and 311,040) by rereading chroma for the second
row. The shipped loop keeps four-word stores and reuses chroma between
rows. Only the final two pixels of widths not divisible by four need
the scalar path.

## EL71 handset follow-up, 20261221/6

The owner's log has two Video installations and four plays at 208 MHz.
The order below assumes the first installation was the previous profiler
and the second was the widescreen build. The log identifies the library
by name, not revision. The first run stopped after 22.81 seconds. The
others ended normally. All used direct VUY and 32 kHz mono IMA with
zero reported audio underruns.

| File and run | UI fps | VUY ms per call | Direct ms per call | Longest UI gap ms | Skipped |
|---|---:|---:|---:|---:|---:|
| W15I before | 11.62 | 23.58 | 30.85 | 636 | 43 |
| W12I after | 11.64 | 6.10 | 22.17 | 702 | 5 |
| W15I after | 12.77 | 6.15 | 22.31 | 509 | 27 |
| H15I after | 13.28 | 6.94 | 30.29 | 560 | 6 |

The padded file also improved over the earlier 20261221/4 run. That
width already used the unrolled loop. Buffer alignment, firmware and
background load were not independently controlled. No individual read
in the four runs took over 15 ms. A group of reads could still cost a
frame. The updated W15I run spent 4.20 s in timed waits. These include
normal pacing and cannot all be reclaimed by faster code.

The next profiler adds `refill`, the entire demux call including nested
reads, packet handling and PCM decoding. Compare its maximum with
`ui_gap`. Do not add it to `demux` and `read`. The footer fields
`forward_ms` and `back_ms` are the largest applied audio clock corrections
in each direction, excluding initial synchronization. The CSV accepts
logs without these fields. Reuse W15I, W12I and H15I from the widescreen kit.

### H.263 PCM read-ahead trial

For H.263 with locally decoded audio the engine now targets 300 ms
of generated PCM when the smoothed decode takes at least 65% of a
frame. Below that threshold it retains 150 ms at 32 kHz. Previously a
crossing could fill the 32 KiB feed on top of the sound decoder's ring.
The ordinary prefill, low-rate reserve, early key decision and sustained
overload recovery still apply.

Single emulator runs using the same earlier debug core and the two
instrumented packages, memory timing enabled, full-screen, IMA sound:

| Clip | Policy | UI fps | Longest refill ms | Longest UI gap ms | Dropped | Skipped |
|---|---|---:|---:|---:|---:|---:|
| W12I | Baseline | 11.80 | 453 | 490 | 4 | 3 |
| W12I | Adaptive reserve | 12.03 | 33 | 110 | 0 | 0 |
| W15I | Baseline | 13.37 | 381 | 590 | 36 | 14 |
| W15I | Adaptive reserve | 14.10 | 390 | 649 | 8 | 19 |
| H15I | Adaptive reserve | 14.10 | 37 | 539 | 28 | 0 |

All runs reported zero underruns. The changes do not establish a fix
for long gaps at 15 fps. A four-packet limit cut W15I's longest refill
to 39 ms but the longest UI gap reached 809 ms. A fixed 300 ms reserve
gave a 1,138 ms gap. Neither trial is in the package. In a separate
host comparison with a 44 ms decoder delay and 13 ms added to each
32 KiB read, W15I's longest refill went from 149 to 16 ms. The host
test does not model display contention. Confirm on the handset.

### EL71 handset and higher frame rates

The last three completed runs in `tmp/20261221/9/dmesg.log` on the
phone used mono 32 kHz IMA audio. All reported zero audio underruns
and zero skipped frames. The installation messages do not identify the
package revision, so these results alone cannot establish the effect
of the reserve policy.

| Clip | UI fps | UI frames / decoded | Dropped | Longest refill ms | Longest UI gap ms |
|---|---:|---:|---:|---:|---:|
| W15I | 15.05 | 449 / 449 | 0 | 71 | 140 |
| W12I | 12.04 | 359 / 359 | 0 | 36 | 126 |
| H15I | 14.82 | 442 / 449 | 7 | 64 | 313 |

W15I spent 36.94 ms per decoded frame in key and inter decoding,
6.29 ms in VUY conversion and 12.96 ms in refills. These stages took
56.2 ms per frame on average. Refills already include reads and demux.
The UI can overlap the worker. The 18 and 20 fps frame periods are
55.6 and 50 ms. Refill cost per picture and inter-frame differences
can change with frame rate, so measure both on the phone.

Use the same 30-second source with `tools/video/convert.py --preset
el71-hq --no-pad --audio ima` and set `--fps` to 18 or 20. Keep the
installed package fixed. After transfers finish, play W15I, W18I and
W20I to completion in full screen, then collect dmesg. Compare the
stage totals per decoded frame along with UI gaps, drops, skips and
underruns.

One emulator run per clip with memory timing enabled and the adaptive
package from `169f387c` completed with zero audio underruns. W18I showed
470 frames (15.75 fps), dropped 9 and skipped 60. W20I showed 500
(16.74 fps), dropped 2 and skipped 97. Treat these as playback checks
only. See the [EL71 timing gap](emu-gaps/2026-12-21-el71-h263-display-timing.md).
