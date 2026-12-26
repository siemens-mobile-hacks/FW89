# Profiling playback on a phone

How to measure where video playback spends its time on a real phone, with the reference numbers from
the owner's EL71. The emulator's timings can't replace this: one display conversion took 14.8 ms on
the EL71 and 4.9 ms in the emulator. How the player works is in [video.md](video.md).

## Any image: the summary in the log

Play a clip to its end or stop it, wait 30 seconds or switch the phone off, and copy
`/data/fw89var/logs/dmesg.log` and `dmesg.old.log` ([logs.md](logs.md)). On the PC:

```sh
python3 tools/video/playback_report.py dmesg.old.log dmesg.log > playback.csv
```

Pass only the files that exist, oldest first; serial logs work too. Match plays to your test order
by log and line number. Values that aren't in the log stay blank. `drop_pct` is relative to decoded
pictures, `direct_pct` to the pictures the UI took. That the UI took a picture doesn't prove that
the panel finished drawing it. Don't divide a play's time by its frames to get the decoder's cost:
reading, audio and waiting are in it.

On a debug image reset and read the counters around the play:

```text
fw89 paging
fw89 dsp-info
fw89 cpu-info reset
fw89 gfx-stats reset
fw89 video open /card/COMPARE/A15.mp4
```

then `fw89 gfx-stats`, `fw89 cpu-info`, `fw89 dsp-info`, `fw89 paging`. Capture the answers on the
PC: they aren't in dmesg. The counters include the start of the player. A RAM boot adds card reads
for paging, so compare installed images with each other.

## H.263 on the EL71 debug image

The Video package built for a debug image profiles every H.263 and H.263+ play and logs it at the
end. Install its `video.pkg89` through Files on a matching debug image; reinstall the release one to
remove the instrumentation.

Encode the same 30-second source for each case and play each file once to its end, full screen,
overlay hidden, no seeking, same power and radio state:

```sh
for fps in 10 12 15 25; do
    python3 tools/video/convert.py --preset el71-hq --fps "$fps" --audio ima source.mkv "H${fps}I.mkv"
done
python3 tools/video/convert.py --preset el71-hq --fps 12 --audio aac source.mkv H12A.mkv
python3 tools/video/playback_report.py --stages dmesg.old.log dmesg.log > stages.csv
```

`--no-pad` leaves out the black bars of a wide picture (the `W…` clips below). Up to 12 fps the
preset asks for a key frame each second, above that every eight frames. The last pair compares IMA
with AAC sound on the same pictures. A group with fewer stages than its last line names is dropped;
log rotation can split one, so join the files first.

A play whose decoder data is in the CPU's fast memory logs `video: decoder data 6160 bytes in fast
memory` when it opens. Without that line for an H.263 file the data TCM was missing, taken or failed
its test, and decoding should take about a quarter longer (from a model of the CPU).

Each stage has its calls, total, an upper bound for the 95th percentile and the maximum, in
microseconds of elapsed time, preemption included. Pauses, seeking and the audio tail are left out.

| Stage | Covers |
|---|---|
| `key`, `inter` | FFmpeg send calls by packet kind; `drain` a null send, `receive` includes empty polls |
| `read`, `demux` | file reads; demuxing and seeks without those reads |
| `audio` | synchronous audiod requests, not the sound decoder's CPU time |
| `rgb`, `vuy` | colour conversion |
| `buffer`, `wait` | waiting for a display buffer; timed sleeps for pacing and recovery |
| `refill` | the whole demux step: reads, packets and PCM decoding. Contains `demux` and `read` |
| `copy`, `direct`, `ui_gap` | the UI's side: copy, direct send, time between two pictures taken. Overlaps the decoder's time |

`video h263` gives the bytes read and the time at each lag level (0 normal, 1 skip non-reference
pictures, 2 also skip the loop filter, 3 key frames only). `forward_ms` and `back_ms` are the
largest corrections of the audio clock.

## Reference numbers

The owner's EL71, 208 MHz, H.263, 32 kHz mono IMA, direct output, no audio underruns, no skipped
pictures:

| Clip | UI fps | UI pictures / decoded | Longest refill ms | Longest UI gap ms |
|---|---:|---:|---:|---:|
| W15I (320 × 180, 15 fps) | 15.05 | 449 / 449 | 71 | 140 |
| W12I (320 × 180, 12 fps) | 12.04 | 359 / 359 | 36 | 126 |
| H15I (padded to 320 × 240, 15 fps) | 14.82 | 442 / 449 | 64 | 313 |

W15I needed 36.94 ms per picture for decoding, 6.29 ms for the VUY conversion and 12.96 ms for
refills: 56.2 ms. The time per picture is 55.6 ms at 18 fps and 50 ms at 20 fps, so those rates are
at or beyond the limit; they haven't been played on a phone. The memory-timed emulator gave 15.75
and 16.74 fps for W18I and W20I. The padded bars cost display time (direct send about 30 ms against
22 ms).

**Tried and rejected** for long gaps at 15 fps, in the emulator: a limit of four packets per refill
(longest UI gap 809 ms against 649 ms), and a fixed 300 ms audio reserve (1,138 ms).

## What memory costs

The data cache (8 KB) takes a line in on a read miss only. A write to memory that isn't in the cache
goes to the SDRAM as it is, and a new picture never is in the cache. These costs, in CPU cycles, make
a model of the ARM926 give the stage times that the owner's EL71 logged for seven formats, most of
them within 20 % (estimated from those times, not measured one by one). They are for loops that
write a picture while they read others, so each access opens another row of the SDRAM; a plain fill
is cheaper, about 20 cycles a store:

| Access | Cycles |
|---|---:|
| a store of 1 to 3 words, a halfword or a byte | about 115 |
| a store of 4 words with one `stm` | about 76 |
| each further word of that `stm` | about 5 |

So a loop that writes pictures or copies packets should store eight words at a time, onto 32-byte
lines. The emulator's memory timing gives other results
([emu-gaps/2026-12-26-loop-memory-cost.md](emu-gaps/2026-12-26-loop-memory-cost.md)).

## Comparing two builds

- Use the same files (note their SHA-256), card, volume, CPU limit, radio state, orientation and
  overlay. Don't mix debug, release and RAM-boot results.
- Alternate the builds for at least three pairs. Give median and range of UI fps, the longest UI
  gap, late pictures, underruns and A/V drift. Look at the picture too: a higher frame count can
  look worse.
- An improvement in the emulator counts only when it repeats on the phone.

## To test on a phone

- H.263 at 240 × 320, 25 fps, full screen, played to its end with the technical overlay off and once
  with it on: about 25 fps both times, sound whole, volume keys answer at once. The log has the
  `video: decoder data` line and the stages of both plays.
- The same with 320 × 240 (turned) and 132 × 176 at 25 fps, whose conversion took 88 to 94 ms and
  43 ms: `vuy` should be under 10 ms.
- Overlay on, then pause, seek and resume: its text is sharp and the picture under it isn't darkened
  twice.

## Open

- **Release images have no stage profile.** It would take a switch in the player for one play,
  counters without allocation or logging during playback, and a report through the log writer.
- **Nothing samples the program counter.** The tick interrupt
  (`os/nuttx/arch/pmb887x/pmb887x_timer.c`) could record it at 100 Hz for later lookup in the ELF.
  It would miss code with interrupts masked and time spent blocked.
