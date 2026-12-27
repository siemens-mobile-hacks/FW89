# The emulated microphone falls behind the timer under host load

- Phones: el71, e71, s66
- Status: open, seen in the source of 631b8405c5 (`qemu/hw/audio/microphone.c`: the host's audio
  backend fills the buffer, and an empty one gives zeros)

## What happens

On a host with a load average of 30 or more:

- `mic: 500 blocks over 10530 ms, gaps 27 (max 50 ms)` instead of 500 blocks over 9980 ms: the voice
  memo recorder's 20 ms blocks come further apart than 20 ms of the STM, so the uplink's sample
  clock runs slower than the ARM's timer, which a phone's single crystal never does;
- a recording measures 580 Hz by zero crossings instead of micfeed's 1000 Hz: stretches of the input
  carry no tone, as when `tools/emu/micfeed.py`, a separate process, hasn't appended the samples
  yet.

## What should happen

The microphone's samples and the STM run from one clock.

## Minimal reproducer

With other emulators keeping the host busy:

```sh
python3 test/emu/mic_test.py --board e71 --no-build --name mic-load
python3 test/emu/camera_record_test.py --no-build --name record-load
```

## Effect on FW89

FW89 times the sound by the samples and their read times ([../audiod.md](../audiod.md), "Capture"),
so a recorder fills the time the microphone gave no samples with silence. `camera_record_test.py`
accepts silence up to the samples missing from the span plus two blocks, and finds the tone by its
strongest frequency. In a quiet run the silence is 0.
