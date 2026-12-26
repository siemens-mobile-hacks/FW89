# SDRAM stays accessible during self-refresh

- Phones: all
- Status: open, seen in the source of 631b8405c5. The status bits SELFRENST and SELFREXST follow the
  commands

## What happens

Setting SELFREN in `qemu/hw/ifx/ebu/ebu.c` changes only the status bits. SDRAM reads and writes keep
working, and the contents never decay, whatever the EBU clock or the refresh setting.

## What should happen

The stock firmware waits for SELFRENST after SELFREN and for SELFREXST after SELFREX around every
idle clock switch ([../hw/clocks.md](../hw/clocks.md) fact 13, about 24,000 times in 69 s). An SDRAM
access between entry and exit can't complete, or returns garbage, while the chip refreshes itself.

That includes the accesses the program doesn't name: with a write-back D-cache on, a load from SRAM
that misses can write a changed line of SDRAM back at that moment. The emulator models no data cache.

## Minimal reproducer

In a debug image, read SDRAM between SELFREN and SELFREX, for example by moving the STM reads of
`wait_6m5()` in `hal/src/boot/clock.c` to a variable in SDRAM, then run
`tools/emu/haltest.py --board el71 --suite boot --suite clock`. The emulator runs on.

## Effect on FW89

The emulator can't show that nothing touches SDRAM while it refreshes itself, nor that its contents
survive the 6.5 MHz level: the clock suite's "SDRAM keeps its contents" passes either way. Only a
phone shows it. `tools/check_sleep_code.py` checks the first in the linked code instead.
