# S75 retries a two-sector card read during paused video mode changes

- Phone S75 with the v40 LG1 base
- Emulator `/workspace/pmb887x-emu-latest` at 902ba35e62, binary `build/pmb887x-emu`
- Found during `video-speed-check`
- Open for investigation. The cause could be in firmware or the emulator.

## What happens

With memory timing enabled, the S75 video modes test reported a failed
two-sector read on four boots, including a run with no other emulator
running. The failing sector varied. In the isolated run the movie was
paused after a seek and the player had enabled reduced decoding.

```text
video mode: smooth=1 direct=0 reduced=1 compact=0 full=0
sd: clock 24000000 -> 12000000 Hz after an error
sd: read 4168+2 failed (-5), retrying
```

Other runs reported sectors 4924, 4860 and 4922. Some retries occurred
when enabling direct YUV. The S75 modes test reproduced the retry at
sector 4660 during the EL71 high-quality video work.

Two EL71 runs with an experimental second DMA transfer saw similar
two-sector retries at sectors 7224 and 9190. The experiment was discarded.
The EL71 modes test and ten high-quality plays on the final build showed
no card errors. These observations do not establish a link to DMA.

## What should happen

The test expects a readable generated FAT32 image to play without any card
errors. There is no hardware comparison for this failure. The serial log
alone cannot distinguish a host controller error from a response error.

## Minimal reproducer

With `FW89_FULLFLASH_S75` set to the S75v40lg1 base and the FW89
development environment active, run

```sh
python3 tools/fw89.py build --board s75 --debug
PMB887X_MEMORY_TIMING=1 python3 test/emu/video_test.py --board s75 \
  --name video-speed-check-s75-retry --no-build --only modes
```

## Effect on FW89

The driver recovered at 12 MHz. Playback reached the end, but the card
error check failed. The test still checks every card error and the SD
driver is unchanged.
