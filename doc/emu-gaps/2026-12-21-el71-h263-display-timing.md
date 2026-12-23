# EL71 H.263: display preparation and direct output take longer on the handset

- Phones: el71
- Status: open. The measurements include scheduling and don't isolate a hardware cause; not rerun on
  631b8405c5

## What happens

The same H.263+ 240 × 320 clips with 32 kHz mono IMA ADPCM, full-screen with direct VUY output, the
emulator with memory timing on. Elapsed milliseconds:

| Rate | System | Codec / decoded picture | VUY / conversion | Direct / callback | UI fps |
|---|---|---:|---:|---:|---:|
| 12 | EL71 | 45.10 | 21.05 | 41.63 | 11.28 |
| 12 | emulator | 47.63 | 1.72 | 16.60 | 11.83 |
| 15 | EL71 | 44.03 | 21.58 | 41.57 | 10.69 |
| 15 | emulator | 48.11 | 1.74 | 16.70 | 14.51 |

Direct output runs on the UI thread and overlaps the other measurements; the callback doesn't
measure panel completion. Core and background load weren't matched.

## What should happen

The emulator reflects the cost of preparing full-screen VUY pixels and handing them to the display.
One CPU speed factor can't account for both the decoder and the conversion. Cache, bus, display
traffic and preemption haven't been separated.

## Minimal reproducer

Make the clips and follow the [handset
procedure](../hardware-profiling.md#h263-on-the-el71-debug-image):

```sh
ffmpeg -i <video> -t 30 -vf scale=640:360:flags=lanczos -c:v ffv1 -c:a flac source.mkv
python3 tools/video/convert.py --preset el71-hq --fps 12 --audio ima source.mkv H12I.mkv
python3 tools/video/convert.py --preset el71-hq --fps 15 --audio ima source.mkv H15I.mkv
```

With `PMB887X_MEMORY_TIMING=1` and the files under `/card/Videos`:

```text
fw89 video cue /card/Videos/H12I.mkv
fw89 video mode full on
fw89 video open /card/Videos/H12I.mkv
fw89 video open /card/Videos/H15I.mkv
```

Compare `video stage` total_us divided by n for vuy and direct, and confirm copied=0 in the
summaries.

## Effect on FW89

Phone results decide whether a video change meets its frame budget. The emulator checks functional
playback.
