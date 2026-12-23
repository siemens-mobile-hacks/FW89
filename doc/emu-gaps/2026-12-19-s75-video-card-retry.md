# S75 retries a two-sector card read during paused video mode changes

- Phones: s75
- Status: open, the cause may be in the firmware or the emulator; not rerun on 631b8405c5

## What happens

With memory timing on, the S75's video modes test reports a failed two-sector read (four boots, one
of them with no other emulator running). The failing sector varies. Typically the movie is paused
after a seek and the player has just enabled reduced decoding or direct YUV:

```text
video mode: smooth=1 direct=0 reduced=1 compact=0 full=0
sd: clock 24000000 -> 12000000 Hz after an error
sd: read 4168+2 failed (-5), retrying
```

The EL71's modes test shows no card errors.

## What should happen

A readable FAT32 image plays without card errors. There is no hardware comparison, and the serial
log can't tell a host controller error from a response error.

## Minimal reproducer

```sh
python3 tools/fw89.py build --board s75 --debug
PMB887X_MEMORY_TIMING=1 python3 test/emu/video_test.py --board s75 --name s75-retry --no-build --only modes
```

## Effect on FW89

The driver recovers at 12 MHz and playback reaches the end, but the test's card error check fails.
