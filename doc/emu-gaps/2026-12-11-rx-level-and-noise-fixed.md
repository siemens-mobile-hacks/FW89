# The noise scales with the receive gain, so any gain finds the cell

- Phones: all
- Status: open, seen in the source of 631b8405c5

## What happens

`qemu/hw/gsm/gsm-air.c` makes the receiver noise
`MAX(amplitude / GSM_AIR_SIGNAL_TO_NOISE_RATIO, GSM_AIR_MIN_NOISE_AMPLITUDE)` (316, 1), where the
amplitude already includes the RF chip's gain. The signal-to-noise ratio is about 50 dB at any gain
until the amplitude drops near 316 LSB: a receive gain 48 dB too low (R2 0x8F, 19 dB) still gives a
clean FCCH and SCH. Empty channels read as noise at the gain's own scale. The one cell is always at
−60 dBm ([2026-12-19-gsm-signal-level.md](2026-12-19-gsm-signal-level.md)).

## What should happen

On a phone the noise floor sits at the receiver's input (about −110 dBm plus the noise figure) and
is amplified with the signal, and the ADC adds its own quantisation noise at a fixed level. Cells
arrive from about −50 to −105 dBm. A gain chosen for a strong cell hides a weak one below the ADC's
floor, which is why the stock runs an AGC per channel ([../hw/gsm-l1-rf.md](../hw/gsm-l1-rf.md) fact
20: it searches the emulator's cell at R2 0x15, 67 dB, and empty channels at 0x2D).

## Minimal reproducer

Send R2 0x8F in every FCCH window instead of the AGC's choice and run
`third_party/siegsm/test/emu/telephony.py --board s75`: it camps. On the owner's S75 an image that
did so found no FCCH on any of 144 searches (gsm-l1-rf.md fact 19).

## Effect on FW89

The emulator can't show whether FW89's receive gain is right. The AGC (fact 22) is checked against
the stock's R2 telegrams in a `--trace-io RF` run and by `test/host/platform/test_l1_agc.c`, not
with a weak cell.
