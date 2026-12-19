# The virtual SIM card answers without its supply (VDD_SIM is not modelled)

- Phone(s): el71, s75, s68
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: gsm-sim still answers without VDD_SIM (source). Filed on
  /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary build-fresh/pmb887x-emu
- Found by: the S68's "no ATR" on hardware (2026-12-11)
- Status: open

## What happens

The card answers its reset whatever the PMIC's SIM regulator does. The ISO 7816 slot
(`qemu/hw/smartcard/iso7816.c`, `iso7816_slot` inputs) has only `RST` and `CLK`: it has no
supply input, and the SIM module's `CC_IO` output (`qemu/hw/arm/pmb887x/sim.c`,
`sim_update_outputs()`) reaches no pull-up whose level depends on the supply. The PMIC model's
SUPPLY_ENABLE_1 (0x06) is not connected to the slot. Its reset value 0x2F has bit 4 clear (the
card's regulator off, [../hw/sim.md](../hw/sim.md) fact 14), so in the emulator the card answers
before anything has switched it on.

## What should happen

VDD_SIM is the PMIC's SIM regulator A output, switched by SUPPLY_ENABLE_1 bit 4 at 2.9 V
(SUPPLY_MODE bit 1) ([../hw/sim.md](../hw/sim.md) facts 1, 14, 15); the S68's theory of operation
lists it as "SIM REGa, 2.9 V / 1.8 V, start-up default off, VDD_SIM". The card's VDD contact and
the I/O line's 6.8 kΩ pull-up (R1614) are both on VDD_SIM (S68 schematic p12/sheet16;
[../hw/board-s68.md](../hw/board-s68.md) fact 62). With bit 4 clear the card has no power and
cannot answer, and the I/O line is held at 0 V. A model would gate the card's reset and clock
on the supply bit, and read the I/O line low while the supply is off.

## Minimal reproducer

The HAL SIM suite with FW89's supply switch removed (a local edit, not committed): in
`hal/src/sim/sim.c`, make `supply()` return 0 before any PMIC access.

```sh
sed -i 's/^static int supply(bool on) {$/static int supply(bool on) {\n\treturn 0;/' hal/src/sim/sim.c
FW89_FULLFLASH_S68=/workspace/es89/S68v52.bin \
  .venv/bin/python tools/emu/haltest.py --board s68 --suite sim --name gap-sim-vdd
git checkout hal/src/sim/sim.c
```

Result (2026-12-11): `sim: up, ATR 3b 10 95, first byte 5055 us ...` and `PASS s68: HAL tests
(sim): 23 tests, 0 failed`: the card answers and runs T=0 with the PMIC never written
(SUPPLY_ENABLE_1 at its reset value 0x2F, bit 4 clear). The same on el71 and s75.

## Effect on FW89

A missing or wrong supply switch can't be seen in the emulator: the SIM's supply sequence
(sim.md "Sequence", steps 2 and 6) is checked only against the stock's PMIC trace, not by the
card answering. The S68's and S75's "no ATR" on hardware (sim.md fact 16) can't be reproduced.
The `sim:` line's diagnostics (sim.md "Diagnostics") were added to settle it on the phone instead.
