# EBU: the BUSCON WRITE bit doesn't protect flash windows

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task T3.1
- Status: open

## What happens

`qemu/hw/arm/pmb887x/ebu.c` makes a chip-select window read-only when BUSCON bit 31 (WRITE) is
set only if the device behind it is RAM (line 68: `is_ro = is_ram && …`). Flash windows ignore the
bit: commands written through CS0 (burst, WRITE set by the stock firmware) or CS4 with WRITE set
reach the flash model and are carried out.

## What should happen

The stock firmware on both phones sets WRITE on the burst window CS0 and on the asynchronous
alias CS4, and clears it on CS4 only around each flash command group, from SRAM
([../hw/ebu-sdram.md](../hw/ebu-sdram.md) fact 19, [../hw/nor-flash.md](../hw/nor-flash.md)
facts 9–10). It would not need to if the bit had no effect, so on hardware a write to a window with
WRITE set is expected not to reach the chip. (Not measured on hardware.)

## Minimal reproducer

In `hal/src/cfi/cfi.c`, make `wp_off()` empty and run the HAL suite:

```sh
FW89_FULLFLASH_EL71=… python3 tools/emu/haltest.py --board el71 --suite cfi
```

All program and erase tests still pass (`PASS el71: HAL tests (cfi): 58 tests, 0 failed,
1 skipped`, 2026-12-06).

## Effect on FW89

FW89 follows the stock sequence (`wp_off`/`wp_on` around every command group), but the emulator
can't catch a path that forgets to: a command that would be dropped on the phone works in the
emulator. The reverse also holds: the emulator can't show that FW89's protection stops a stray
write to flash. Nothing is worked around.
