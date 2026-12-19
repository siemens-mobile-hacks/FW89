# The cell is always at −60 dBm and the noise scales with the receive gain

- Phone(s): el71, s75 (the S68's HD155165BP model shares the air model)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: gsm-air's level and noise unchanged (source). Filed on
  /workspace/pmb887x-emu, commit ef7555cf19, binary /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: the S75 no-cell investigation (doc/hw/gsm-l1-rf.md facts 20-22)
- Status: open

## What happens

`qemu/hw/gsm/gsm-air.c` puts its one cell at a fixed −60 dBm. The receiver noise is
`MAX(amplitude / GSM_AIR_SIGNAL_TO_NOISE_RATIO, GSM_AIR_MIN_NOISE_AMPLITUDE)` (316, 1). The
amplitude already includes the HD15515x receive gain. So the signal-to-noise ratio is about 50 dB at
any gain until the amplitude drops near 316 LSB. A receive gain 48 dB too low (R2 0x8F, 19 dB in
`hd155153np_receiver_gain_db`) still gives a clean FCCH and SCH. Empty channels read as noise at the
gain's own scale.

## What should happen

On a phone the noise floor sits at the receiver's input (about −110 dBm plus the noise figure) and is
amplified with the signal. The ADC adds its own quantisation noise at a fixed level. Cells arrive
from about −50 to −105 dBm. A gain chosen for a strong cell then hides a weak one below the ADC's
floor. This is why the stock runs an AGC per channel (gsm-l1-rf.md fact 20: it searches the
emulator's cell at R2 0x15, 67 dB, and empty channels at 0x2D).

## Minimal reproducer

FW89 at 98b5a1c (before the AGC) sends R2 0x8F in every FCCH window and camps in both images:

```sh
git checkout 98b5a1c   # in a scratch worktree
FW89_FULLFLASH_S75=/workspace/fullflashes/S75v40lg1.bin test/emu/telephony.py --board s75
```

On the owner's S75 the same image finds no FCCH on any of 144 searches (gsm-l1-rf.md fact 19).
A cell level option (`-global gsm-air.level-dbm=-95` or similar) with noise at a fixed input level
would expose it.

## Effect on FW89

The emulator can't show whether FW89's receive gain is right. Only the comparison with the stock's
R2 telegrams in a `--trace-io RF` run can (fact 20). FW89's AGC (fact 22) is tested against that
trace and with `test/host/platform/test_l1_agc.c`, not by a weak cell. No workaround in FW89.
