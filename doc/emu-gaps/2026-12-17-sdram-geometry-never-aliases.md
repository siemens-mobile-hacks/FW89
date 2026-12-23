# The SDRAM accepts any SDRMCON geometry and timing and never folds an address

- Phones: all (seen on the s66)
- Status: open, seen in the source of 631b8405c5

## What happens

`qemu/hw/ifx/ebu/ebu.c` stores SDRMCON, SDRMOD and SDRMREF and nothing else uses them: CS1's RAM is
a flat region of the board's size behind the ADDRSEL window, whatever column width (AWIDTH), page
and bank masks (PAGEM, BANKM) or timing fields are programmed. `PMB887X_MEMORY_TIMING=1` doesn't
change this.

So the S66 stock's size probe takes another branch than on the phone. With a provisional AWIDTH 2
(SDRMCON 20D52070, ADDRSEL1 A8000031) the stock writes halfword 5555 at A8000000 and CAFE at
A8000200 and reads A8000000 (`ebu_sdram_size_probe`, A082C344). The emulator returns 5555, and the
stock keeps the 16 MiB type 82.

## What should happen

On the owner's S66 (PMB8875 1A05, BC65 0200, NOR 0089:880D, 8 MiB SDRAM on CS1):

- With SDRMCON0/1 20D52070, SDRMOD 23, SDRMREF 19 and BUSCON1 30720200 then 40720200, a 1 MiB copy
  read back wrong in 133326 of 267696 words, the same on every read; the word read at A8000000 was
  the one written at A8000200.
- With only SDRMCON0/1 changed to 208D1070 (AWIDTH 1, PAGEM 1, BANKM 2) no word differs.
- The bsp preloader measures AWIDTH 1 on this phone (SDRMCON0 008FDFFF, ADDRSEL1 A8000041).

With a column width wider than the part's, column bit 0x200 is lost, the stock's probe reads CAFE
and takes type 81 (SDRMCON 208D1070, ADDRSEL1 A8000041). The model should fold addresses as the part
does, with the part's geometry from the board (siemens-s66: 8 MiB, 256 columns).

## Minimal reproducer

```
tools/emu/emu.py start sdram-gap --device siemens-s66 --flash <copy of the S66 fullflash> --trace-io EBU --trace-time
# after 2 s: SDRMCON1 (F0000058) = 20D52070 and ADDRSEL1 (F0000088) = A8000031 on the stock's final pass;
# the phone ends with 208D1070 and A8000041.
tools/emu/emu.py stop sdram-gap
```

## Effect on FW89

A wrong SDRAM geometry passes every emulator test and crashes on the phone. FW89 runs the stock's
probe and takes type 81 or 82 (`hal/src/boot/ebu.c`, `hal_sgold_start`;
[../hw/sgold-startup.md](../hw/sgold-startup.md) fact 5). The emulator covers only the type 82
branch; the host test `test_s66_sdram` covers the folding part with a fake SDRAM.
