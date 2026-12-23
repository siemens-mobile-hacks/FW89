# EBU: SDRAM set-up and bus timings have no effect

- Phones: all
- Status: open, seen in the source of 631b8405c5

## What happens

`qemu/hw/ifx/ebu/ebu.c` maps a chip select's memory as soon as its ADDRSEL has REGENAB set:

- **SDRAM works without any initialisation.** SDRMCON, SDRMOD and SDRMREF are stored and read back;
  only the self-refresh status bits follow a command.
- **SDRSTAT never reports busy** (`EBU_SDRSTAT_UNK8`), so the SDRM_BUSY poll always passes at once.
- **Flash timings have no effect.** BUSAP, the BUSCON wait and burst fields and BFCON make no
  difference; a flash in burst mode with a mismatching read configuration register reads correctly.
- **All EBU registers reset to 0.** On hardware the boot ROM leaves BUSAP0 and others in a state
  that isn't known ([../hw/boot-handover.md](../hw/boot-handover.md) fact 19).
- **Overlapping windows:** the lower chip-select number always wins. The hardware rule isn't known.

## What should happen

SDRAM has to be initialised before it holds data. The stock firmware sets BUSCON1, ADDRSEL1 and
SDRMOD0, polls SDRSTAT0.SDRM_BUSY, then sets SDRMCON0 and SDRMREF0
([../hw/ebu-sdram.md](../hw/ebu-sdram.md)). The bsp preloader, validated on hardware, does the same
(`loaders/dwd-usb-preloader/src/sdram.c`) and probes AWIDTH and size by reading back, which only
makes sense if wrong SDRMCON values give aliased or broken memory. Wrong flash wait states at 104
MHz give corrupted reads: the bsp uses the slowest BUSAP (0xFFFFFFFF) while it reconfigures
(`loaders/flasher89/src/flash-ebu.c`), and the stock fetches code through a slow alias while it
retimes CS0.

## Minimal reproducer

Stop a stock boot at the jump and write SDRAM with no SDRAM initialisation:

```sh
pmb887x-emu --device siemens-el71 --fullflash tmp/el71.bin --headless \
  --qemu-monitor unix:tmp/ebu.mon,server,nowait -- -gdb tcp:127.0.0.1:23471 -S
gdb-multiarch -q -batch -ex 'target remote 127.0.0.1:23471' \
  -ex 'tbreak *0xA0090000' -ex c \
  -ex 'set *(unsigned *)0xF0000088 = 0xA8000031' \
  -ex 'set *(unsigned *)0xA8000000 = 0x12345678' \
  -ex 'x/wx 0xA8000000'
echo quit | socat - UNIX-CONNECT:tmp/ebu.mon
```

With BUSCON1, SDRMCON0 and SDRMOD0 all 0 the last command prints 0x12345678.

## Effect on FW89

A wrong SDRMCON, SDRMOD, refresh value, order, burst mode or wait state passes in the emulator and
fails only on hardware. The values must come from ebu-sdram.md; the emulator test only shows that
the code runs. Related:
[2026-12-17-sdram-geometry-never-aliases.md](2026-12-17-sdram-geometry-never-aliases.md),
[2026-12-17-nor-wait-states-not-modelled.md](2026-12-17-nor-wait-states-not-modelled.md) and
[2026-12-16-s75-burst.md](2026-12-16-s75-burst.md).
