# The virtual SIM card answers without its supply (VDD_SIM isn't modelled)

- Phones: all
- Status: open, seen in the source of 631b8405c5

## What happens

The ISO 7816 slot (`qemu/hw/smartcard/iso7816.c`) has only `RST` and `CLK` inputs, no supply, and
the SIM module's `CC_IO` output reaches no pull-up whose level depends on the supply. The PMIC
model drives a SIM regulator output (`VSIMREGA`) from SUPPLY_ENABLE_1 (0x06), but no board connects
it to the slot. The register's reset value 0x2F has bit 4, the card's
regulator, clear ([../hw/sim.md](../hw/sim.md) fact 14), so the card answers its reset before
anything has switched it on.

## What should happen

VDD_SIM is the PMIC's SIM regulator A output, switched by SUPPLY_ENABLE_1 bit 4 at 2.9 V
(SUPPLY_MODE bit 1) (sim.md facts 1, 14, 15); the S68's theory of operation lists it as start-up
default off. The card's VDD contact and the I/O line's 6.8 kΩ pull-up (R1614) are both on VDD_SIM
([../hw/board-s68.md](../hw/board-s68.md) fact 62). With bit 4 clear the card has no power and the
I/O line is at 0 V. A model would gate the card's reset and clock on the supply bit and read the I/O
line low while the supply is off.

## Minimal reproducer

In `hal/src/sim/sim.c`, make `supply()` return 0 before any PMIC access (a local edit), then

```sh
.venv/bin/python tools/emu/haltest.py --board s68 --suite sim --name gap-sim-vdd
```

All tests pass with the PMIC never written; the same on el71 and s75.

## Effect on FW89

A missing or wrong supply switch can't be seen in the emulator. The supply sequence (sim.md,
"Sequence") is checked only against the stock's PMIC trace, and a phone's "no ATR" (sim.md fact 16)
can't be reproduced; the `sim:` line's diagnostics (sim.md, "Diagnostics") settle it on the phone.
