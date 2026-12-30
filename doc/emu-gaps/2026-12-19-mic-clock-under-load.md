# The emulated microphone falls behind the timer under host load

- Phones: el71, e71, s66, c65
- Status: open, reproduced on 5ce5b26bc7 (`qemu/hw/audio/microphone.c`: the host's audio backend
  fills the buffer, and an empty one gives zeros)

## What happens

On a host with a load average of 30 or more:

- `mic: 500 blocks over 10530 ms, gaps 27 (max 50 ms)` instead of 500 blocks over 9980 ms: the voice
  memo recorder's 20 ms blocks come further apart than 20 ms of the STM, so the uplink's sample
  clock runs slower than the ARM's timer, which a phone's single crystal never does;
- a recording measures 580 Hz by zero crossings instead of micfeed's 1000 Hz: stretches of the input
  carry no tone, as when `tools/emu/micfeed.py`, a separate process, hasn't appended the samples
  yet.

The C65 can also deliver frames on time while the samples go quiet. In the parallel matrix run,
all 251 DSP frames of the 8 kHz recording were 20 ms apart, and the PMIC writes and DSP commands
matched the stock script. The captured PCM (160 words per frame) had a spectral peak at 1,000 Hz.
Six consecutive frames late in the recording fell to 3–4 counts RMS from a
typical 3,610. The zero-crossing estimate fell to 977 Hz in the DSP samples and 974 Hz in the
capture command's output.

## What should happen

The microphone's samples and the STM run from one clock.

## Minimal reproducer

With other emulators keeping the host busy:

```sh
python3 test/emu/mic_test.py --board e71 --no-build --name mic-load
python3 test/emu/camera_record_test.py --no-build --name record-load
python3 test/emu/sgold_mic.py --board s66 --phone c65 --no-build --name mic-load-c65
```

## Effect on FW89

FW89 times the sound by the samples and their read times ([../audiod.md](../audiod.md), "Capture"),
so a recorder fills the time the microphone gave no samples with silence. `camera_record_test.py`
accepts silence up to the samples missing from the span plus two blocks, and finds the tone by its
strongest frequency. In a quiet run the silence is 0.
