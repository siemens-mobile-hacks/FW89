# The emulated EL71 has the ST flash, the owner's EL71 the Intel one

- Phone(s): el71
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the bsp still has no EL71 board with the Intel 0089:887E. Filed on
  pmb887x-emu as built by sieflasher's tests (tests/.emu) and /workspace/pmb887x-emu
- Found by: the owner's sieflasher install of FW89 (2026-12-14), which printed flash `0x887e`
- Status: open

## What happens

The emulator always gives the EL71 the ST M58PR512LE (0020:8819) on CS0: FW89's probe, the
stock firmware and the bsp's flasher89 (`info`) all see `0020:8819`.

## What should happen

The owner's EL71 has an Intel part, 0089:887E (FW89's board line `flash cs0 0089:887e 64M`,
sieflasher `flash 0x887e`). Both are in the stock's table of supported chips
([../hw/nor-flash.md](../hw/nor-flash.md) facts 20 and 24), so EL71s ship with either. The
emulator has a 0089:887E table (`parts.c`), but no EL71 configuration uses it.

## Why it matters

Every emulated run of FW89's NOR driver, sieffs and the flasher kits on the EL71 exercises the
ST part only. The owner's phone uses the Intel one: its CFI data, timings and status bits are not
tested before a hardware run. The install of 2026-12-14 wrote both parts to the Intel chip without an
error (not read back), so this is a coverage gap, not a known failure.

## Suggested fix

A way to choose the CS0 chip for the EL71 (for example a device variant `siemens-el71-intel`
or an option), so that FW89's tests can run on both.
