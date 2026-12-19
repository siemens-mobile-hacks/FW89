# SDRAM self-refresh isn't modelled: SELFRENST/SELFREXST always read 1, SDRAM stays accessible

- Phone(s): el71, s75, s68
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the status bits now follow SELFREN/SELFREX (qemu 4faee25a35, in e909a22d64);
  SDRAM is still accessible during self-refresh (source). Filed on /workspace/pmb887x-emu, commit
  ef7555cf19 (qemu 96ef1208ad), binary build-fresh/pmb887x-emu
- Found by: the CPU clock governor (D70)
- Status: partly fixed upstream: the status bits are modelled; SDRAM stays accessible in
  self-refresh

## What happens

`qemu/hw/arm/pmb887x/ebu.c` returns EBU_SDRMREF0/1 with SELFRENST and SELFREXST always set
(line 182) and only stores the other bits. Setting SELFREN puts nothing into self-refresh: SDRAM
reads and writes keep working, and its contents never decay, whatever the EBU clock or the
refresh setting.

## What should happen

The stock firmware of all three phones waits for SELFRENST after SELFREN and for SELFREXST after
SELFREX around every idle clock switch ([../hw/clocks.md](../hw/clocks.md) fact 13, about 24 000
times in 69 s), so on hardware the bits follow the command, and an SDRAM access between entry
and exit can't complete (or returns garbage) while the chip self-refreshes.

## Minimal reproducer

```sh
tools/emu/haltest.py --board el71 --suite boot --suite clock --name gap-selfrefresh
```
Then, in a debug image, an SDRAM read between `SELFREN` and `SELFREX` (for example by moving the
STM reads of `wait_6m5()` in hal/src/boot/clock.c to a variable in SDRAM): the emulator runs on;
hardware would not.

## Effect on FW89

None of the governor's code works around it. The emulator can't show that nothing touches SDRAM
while it self-refreshes, nor that its contents survive the 6.5 MHz level: the clock suite's
"SDRAM keeps its contents" and the emulator tests pass either way. Only the owner's hardware
run (clocks.md, "Hardware check for the owner") shows it.
