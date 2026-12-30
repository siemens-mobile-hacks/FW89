# The S66, EL71 and S75 models silence the wired headset

- Phones: s66, el71, s75
- Status: open, reproduced on 5ce5b26bc7 (qemu 09e814446e, hwdb 6f8befb)

## What happens

In `sgold-bluetooth-speaker`, audiod plays the 1,000 Hz Bluetooth stream for 1.92 s on the wired
stereo headset with no gaps. The captured WAV contains the 750 Hz and 1,250 Hz loudspeaker tones.
It has no 100 ms window dominated by 1,000 Hz. The PMIC trace shows `52=72 55=03 43=22 53=9E`
while the headset plays. Register 06 is `2F`, with bit 6 clear.

QEMU commit `ee56b4e03a` made `d1094xx_output_is_enabled()` require power at `STEREO_VDD` for the
stereo output. The S66 inherits the R65 board's `STEREO_VDD = PMIC:VAUDREGA` wiring from hwdb
commit `17f3534`. The model turns `VAUDREGA` on only when bit 6 of register 06 is set, so the
headset output stays muted.

The EL71 and S75 also connect `STEREO_VDD` to `PMIC:VAUDREGA`. The S75 inherits the connection
from `board/include/siemens-sg2-x75.toml`. In `playback-controls` on both phones, audiod selects
the headset and playback advances, but the captured WAV stops accumulating samples. The test
keeps finding the last loudspeaker samples while the headset is plugged in. The capture resumes
after unplugging and resuming playback on the loudspeaker.

## What should happen

The stock headset route should produce sound. With a stereo headset connected at boot, S66 v34
writes the same `52=72 55=03 43=22 53=9E` at 4.978 s and leaves the route active until 8.462 s.
Register 06 takes only `2F` and `3F` through the stock boot and playback, with bit 6 clear in both.
The stock route is documented in [SGOLD board facts](../hw/sgold-board-facts.md#the-headset), fact 44,
and the stock's register 06 values in [SIM](../hw/sim.md#sgold).

EL71 v45 with a virtual SIM sets register 06 to `0D` at 0.270 s and `1D` at 1.577 s. It plays the
start melody through `55=0C 43=22 53=9F` at 3.360 s, then mutes at 8.090 s. Bit 6 remains clear.
The WAV from a 24 s stock run contains only 234 frames at 48 kHz (4.875 ms). The FW89 DSP test
uses the same route with gain `9D` from 5.019 to 8.060 s and gets no WAV at all.

S75 v40 switches a playing WAV to the stereo headset at 64.196 s in the stock trace. The DSP and
PMIC writes match the stock headset script, ending with `53=A0` at the same volume as the FW89
test. The S75 stock PMIC traces record only `06=0D` and `06=1D`, both with bit 6 clear. The headset
playback script leaves that bit clear. See [audio scripts](../hw/audio-scripts.md#facts), facts 19
and 55, and [stock PMIC writes](../hw/pmic-stock-writes.md#facts).

## Minimal reproducer

With the S66 test image and packages already prepared, run:

```sh
python3 test/emu/bluetooth_files_test.py --board s66 --no-build \
    --audio speaker --memory-timing --name s66-headset-audio
```

The route check passes and the WAV check fails on `(1000, 0)`. The run's PMIC writes are in
`build/run/s66-headset-audio/trace.log`. To see the stock writes, boot the S66 v34 fullflash
with `emu.py start` and `--device siemens-s66 --accessory headset-stereo --trace-io PMIC --trace-time`.
The stock routes the start melody to the headset with the default virtual SIM.

For the EL71 use the same stock command with `--device siemens-el71 --wav` and the EL71 v45
fullflash. Compare the PMIC trace and WAV with the FW89 test.

```sh
python3 test/emu/dsp_test.py --board el71 --only headset --no-build --name el71-headset-audio
```

With the S75 test image and packages prepared, run the controls test. The same test reproduces
the missing headset audio with `--board el71`.

```sh
python3 test/emu/playback_test.py --board s75 --no-build --kinds mp3,wav,flac \
    --seconds 30 --controls 25 --name s75-headset-controls
```

## Effect on FW89

- S66 `sgold-bluetooth-speaker` misses the headset tone. The stock-script comparison in
  `test/emu/sgold_headset.py` verifies the DSP and PMIC routing.
- EL71 and S75 `bluetooth-speaker` each capture 2.0 s of the first 750 Hz tone and none of
  the 1,000 Hz headset tone. The final 1,250 Hz loudspeaker tone returns for 1.8 s and 2.1 s,
  respectively, measured in the same 100 ms windows as `check_speaker_wav`.
- EL71 `dsp`, `audiod` and `player` lack the expected headset capture.
- EL71 and S75 `playback-controls` fail their audio comparisons during the headset portions.
- EL71 `video`, `video-yuv`, `video-aac`, `video-fir` and `dsp-bench` all plug the stereo headset
  through `video_test.start()` and produce no WAV. In `video` and `video-yuv`, the player advances
  by 8,133 ms and 7,000 ms respectively while the capture stays at 0 ms.
- EL71 `video-aac` and `video-fir` each show all 150 frames without drops. The DSP handles 432 and
  217 AAC frames respectively with zero errors or fallbacks, and the FIR handles 864,304 samples
  without errors or fallbacks. Both report zero PCM underruns. The DSP benchmark's quick suite
  completes and its report passes validation before the capture check fails.
- EL71 `video-sound` and `video-sound-gsm` use the loudspeaker and capture their 1,000 Hz tones.
