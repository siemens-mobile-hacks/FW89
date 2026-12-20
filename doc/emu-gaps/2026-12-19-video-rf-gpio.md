# EL71 and S75 stop before boot on a missing d1094xx input

- Phones EL71 and S75
- Emulator `/workspace/pmb887x-emu-latest/build/pmb887x-emu`, checkout
  dd0ab6e4fe at the time of inspection
- Found by video-h264, FW89 based on 25846650
- No longer reproduced after the update. The shared emulator checkout
  changed from 902ba35e62 during testing. It is unclear whether the
  executable and board files matched.

## What happens

The emulator exited during board creation on two EL71 runs and one S75
run. All three serial logs were empty. The respective diagnostics were

```text
qemu: hardware error: GPIO input 'RF3EN[0]' not found in 'd1094xx'
qemu: hardware error: GPIO input 'RF2EN[0]' not found in 'd1094xx'
```

## What should happen

The board should initialize and reach the FW89 serial banner. The same
EL71 image and benchmark had booted immediately before the update. This
is a machine construction error, with no inference about physical wiring.

## Minimal reproducer

With FW89's development environment and the two fullflash variables set,
use the default emulator and run the following for each board.

```sh
python3 tools/fw89.py build --board el71 --debug
python3 test/emu/video_bench.py --board el71 --name video-h264-repeat --no-build --full --clips avc320.mkv,h264-main-qvga-aac.mp4,avc160.mkv,h264-bl-qvga-aac.mp4
python3 tools/fw89.py build --board s75 --debug
python3 test/emu/video_bench.py --board s75 --name video-h264-s75final --no-build --full --clips avc320.mkv,h264-main-qvga-aac.mp4,avc160.mkv
```

## Effect on FW89

The second EL71 timing pass and S75 playback checks could not start.
The original EL71 comparisons completed. No emulator or board changes
were made for this problem.

On December 20, after merging the coordinator's update 18d13d31 and
loading the GStreamer runtime for the updated emulator, both boards
booted with dd0ab6e4fe. The EL71 H.264 preset and S75 decoder benchmarks
ran to completion.
