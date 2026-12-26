# The emulated voice converter has no anti-alias filter

- Phones: el71, e71, s75
- Status: open, seen with 631b8405c5

## What happens

At 8 kHz the emulated converter lets through sound above 4 kHz, folded back. A 6 kHz tone comes out
as 2 kHz at full strength, and 3000 and 5000 Hz fed together cancel or double.

## What should happen

A real converter filters its input to half the sample rate: at 8 kHz nothing above 4 kHz is left.
At 16 kHz the filter reaches up to 8 kHz.

## Minimal reproducer

`test/emu/mic_test.py` feeds 1 and 6 kHz; look at the spectrum of the 8 kHz recording:

```sh
python3 test/emu/mic_test.py --no-build --name mic-alias
ffmpeg -i build/el71-debug/mic-alias/after/narrow.wav -lavfi showspectrumpic narrow.png
```

It has a second tone at 2 kHz, as strong as the one at 1 kHz.

## Effect on FW89

None on the code. The emulator can't show how far the real converter's band reaches at 16 kHz: the
steps for a phone are in [../hw/dsp-audio-el71.md](../hw/dsp-audio-el71.md#to-test-on-a-phone).
