# EL71 H.263 display preparation and direct output take longer on the handset

- Phone: EL71, debug Video package 32f5be53
- Emulator: /workspace/pmb887x-emu-latest, dd0ab6e4fe, build/, memory timing enabled
- Status: open. The measurements include scheduling and do not isolate a hardware cause.

## What happens

The same H.263+ 240 × 320 clips with 32 kHz mono IMA ADPCM ran full-screen
with direct VUY output. Handset evidence comes from the owner's
20261221/4/dmesg.log lines 405 and 424. The emulator used the package
installed over the earlier local debug build. Core and background load
were not independently matched. All times below are elapsed milliseconds.

| Rate | System | Codec / decoded picture | VUY / conversion | Direct / callback | UI fps |
|---|---|---:|---:|---:|---:|
| 12 | EL71 | 45.10 | 21.05 | 41.63 | 11.28 |
| 12 | emulator | 47.63 | 1.72 | 16.60 | 11.83 |
| 15 | EL71 | 44.03 | 21.58 | 41.57 | 10.69 |
| 15 | emulator | 48.11 | 1.74 | 16.70 | 14.51 |

The phone spent 6.905 s converting 320 pictures at 15 fps. The codec
(send and receive) used 17.656 s for 401 pictures, including 81 dropped
after decoding. Reads and demux took 3.556 s. Timed waits used only 0.24 s.
Direct output runs on the UI thread and overlaps these measurements.
The callback does not measure panel completion.

## What should happen

The emulator should reflect the cost of preparing full-screen VUY pixels
and handing them to the display. A single CPU speed multiplier cannot
account for both the decoder and conversion measurements. Cache, bus,
display traffic and preemption have not been separated.

## Minimal reproducer

Use the H12I and H15I clips and the debug package from the
[handset procedure](../hardware-profiling.md#h263-on-the-el71-debug-image).
For the measured source, create the intermediate with

```sh
ffmpeg -i tmp/videos/MVI_1586.MOV.mkv -t 30 -vf scale=640:360:flags=lanczos -c:v ffv1 -c:a flac source.mkv
python3 tools/video/convert.py --preset el71-hq --fps 12 --audio ima source.mkv H12I.mkv
python3 tools/video/convert.py --preset el71-hq --fps 15 --audio ima source.mkv H15I.mkv
```

Boot with PMB887X_MEMORY_TIMING=1 and the same files under /card/Videos.
Use the debug shell on the emulator, waiting for each summary.

```text
fw89 video cue /card/Videos/H12I.mkv
fw89 video mode full on
fw89 video open /card/Videos/H12I.mkv
fw89 video open /card/Videos/H15I.mkv
```

Compare `video stage` total_us divided by n for vuy and direct. Confirm
copied=0 in the summaries. The 10 fps handset run included menu use,
RGB conversion and a pause. The AAC run included two DSP restarts.

## Effect on FW89

Use handset results to decide whether a change meets the frame budget.
The emulator still checks functional playback. No timing workaround added.
