# The S66 model silences the wired headset

- Phones: s66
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

## What should happen

The stock headset route should produce sound. With a stereo headset connected at boot, S66 v34
writes the same `52=72 55=03 43=22 53=9E` at 4.978 s and leaves the route active until 8.462 s.
Register 06 takes only `2F` and `3F` through the stock boot and playback, with bit 6 clear in both.
The stock route is documented in [SGOLD board facts](../hw/sgold-board-facts.md#the-headset), fact 44,
and the stock's register 06 values in [SIM](../hw/sim.md#sgold).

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

## Effect on FW89

The WAV fails the headset playback check on the S66. The stock-script comparison in
`test/emu/sgold_headset.py` verifies the DSP and PMIC routing.
