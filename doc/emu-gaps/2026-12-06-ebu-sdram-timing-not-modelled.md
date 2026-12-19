# EBU: SDRAM controller and bus timings are not modelled

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: only the self-refresh status bits changed (qemu 4faee25a35); the SDRAM and
  bus timings are still not modelled (source). Filed on /workspace/pmb887x-emu, commit ef7555cf19
  (qemu 96ef1208ad), binary `build-fresh/pmb887x-emu`
- Found by: task T0.4
- Status: open

## What happens

`qemu/hw/arm/pmb887x/ebu.c` maps a chip select's memory as soon as its ADDRSEL has REGENAB set
(lines 60–99). It checks nothing else:

- **SDRAM is usable without any SDRAM init.** CS1 works as RAM whatever BUSCON1.AGEN,
  SDRMCON0, SDRMOD0 and SDRMREF0 hold. Those three registers are stored and read back, but they
  have no effect (lines 177–192, 275–285).
- **SDRSTAT never reports busy.** It always reads `EBU_SDRSTAT_UNK8` (line 187), so the SDRM_BUSY
  poll after the mode-register write always passes at once.
- **SDRMREF self-refresh status bits always read as set** (line 182), whether or not self-refresh
  was requested.
- **Flash timings have no effect.** BUSAP, the BUSCON wait and burst fields, and BFCON make no
  difference. A flash that is set to burst mode with a mismatching read configuration register
  still reads correctly.
- **All EBU registers reset to 0** (lines 355–360). On hardware the boot ROM leaves BUSAP0 and
  other registers in a state that isn't known (see `doc/hw/boot-handover.md` fact 19).
- **Two enabled chip selects with overlapping windows:** the lower chip-select number always wins
  (`memory_region_add_subregion_overlap` priority `1007 - i`, line 97). The hardware rule is not
  known.

## What should happen

On hardware, SDRAM has to be initialised before it holds data. The stock firmware of both phones
and the bsp's DWD USB preloader both do it. The bsp's is validated on hardware.

- The stock firmware sets BUSCON1, ADDRSEL1, SDRMOD0, polls SDRSTAT0.SDRM_BUSY, then sets
  SDRMCON0 and SDRMREF0 (`doc/hw/ebu-sdram.md`).
- The bsp preloader does the same in `bsp/loaders/dwd-usb-preloader/src/sdram.c:32-37,59-93`.
  It even probes AWIDTH and size by reading back. That only makes sense if wrong SDRMCON values
  give aliased or broken memory.

Wrong flash wait states at 104 MHz give corrupted reads on hardware. The bsp uses the slowest
BUSAP (0xFFFFFFFF) while it reconfigures (`bsp/loaders/flasher89/src/flash-ebu.c:10-20`). The
stock firmware fetches code through a slow alias while it retimes CS0.

## Minimal reproducer

Start a stock boot stopped at the jump, then write SDRAM with no SDRAM init:

```sh
pmb887x-emu --device siemens-el71 --fullflash tmp/el71.bin --headless \
  --qemu-monitor unix:tmp/handover-el71.mon,server,nowait -- -gdb tcp:127.0.0.1:23471 -S
gdb-multiarch -q -batch -ex 'target remote 127.0.0.1:23471' \
  -ex 'tbreak *0xA0090000' -ex c \
  -ex 'set *(unsigned *)0xF0000088 = 0xA8000031' \
  -ex 'set *(unsigned *)0xA8000000 = 0x12345678' \
  -ex 'x/wx 0xA8000000'
echo quit | socat - UNIX-CONNECT:tmp/handover-el71.mon
```

The gdb writes go to the same device models as CPU accesses. With BUSCON1, SDRMCON0 and SDRMOD0
all 0, the last command prints 0x12345678. On hardware CS1 would not hold data without the mode
register write and refresh.

## Effect on FW89

- T1.3's SDRAM init can't be tested in the emulator. A wrong SDRMCON, SDRMOD, refresh value or
  order passes there and only fails on hardware. Its emulator test only shows that the code runs.
  The values must come from `doc/hw/ebu-sdram.md`, and the hardware check stays with the owner.
- The same is true for flash burst mode and wait states: a wrong timing can't be seen in the
  emulator.
- Nothing in T0.4 was left undone because of this. The SDRAM and flash facts come from the
  stock's register writes, which the emulator records correctly.
