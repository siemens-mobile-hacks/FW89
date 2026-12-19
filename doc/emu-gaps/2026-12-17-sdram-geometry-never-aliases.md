# The SDRAM accepts any SDRMCON geometry and timing and never folds an address

- Phone(s): s66 (seen there); every phone, as the model is shared
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the EBU's SDRAM mapping unchanged (source). Filed on /workspace/pmb887x-emu,
  commit 9c9b5764b5, binary build-fresh/pmb887x-emu
- Found by: the S66 flash boot crashing on hardware (2026-12-17), doc/hw/sgold-startup.md fact 5
- Status: open

## What happens
The EBU model (qemu/hw/arm/pmb887x/ebu.c) stores SDRMCON, SDRMOD and SDRMREF and reads them
back, and nothing else uses them: CS1's RAM is a flat region of the board's size behind the
ADDRSEL window, whatever column width (AWIDTH), page and bank masks (PAGEM, BANKM) or timing
fields are programmed. No geometry makes it fold one address onto another or return wrong data.
`PMB887X_MEMORY_TIMING=1` (board/timings/memory.c) does not change this: it charges each SDRAM
access a cost fitted from the CPU, AHB and EBU clocks and ignores SDRMCON, SDRMOD and SDRMREF.

So the S66 stock's size probe takes the other branch than on the phone. After a provisional
setup with AWIDTH 2 (SDRMCON 20D52070, ADDRSEL1 A8000031), the stock writes halfword 5555 at
A8000000 and CAFE at A8000200 and reads A8000000 (`ebu_sdram_size_probe`, A082C344). The emulator
returns 5555, so the stock keeps the 16 MiB type 82 (SDRMCON 20D52070, CS1 A8000031) on its final
pass on controller 1; the trace of 2026-12-13 recorded these values.

## What should happen
On the owner's S66 (PMB8875 1A05, BC65 0200, NOR 0089:880D, 8 MiB SDRAM on CS1), 2026-12-17:
- FW89 flash build with SDRMCON0/1 20D52070, SDRMOD 23, SDRMREF 19, BUSCON1 30720200 then
  40720200: the 1 MiB copy of .sdram_text read back wrong in 133326 of 267696 words, the same on
  every read; the word read at A8000000 was the one written at A8000200. Registers read back:
  SDRMCON0 20D52070, SDRMOD0 23, SDRMREF0 19, SDRSTAT0 100, EBU_CON 05000040, CGU_CON1
  00220002, CGU_CON2 2000E122. FW89 crashed at start.
- The same build with only SDRMCON0/1 changed to 208D1070 (AWIDTH 1, PAGEM 1, BANKM 2): 0 words
  different, FW89 boots fully. Read back: SDRMCON0 208D1070, SDRMOD0 23, SDRMREF0 19, SDRSTAT0
  100, EBU_CON 05000040.
- The cable boot's bsp preloader measures AWIDTH 1 on this phone (SDRMCON0 008FDFFF, ADDRSEL1
  A8000041).

So with a column width wider than the part's, column bit 0x200 is lost and A8000200 lands on
A8000000; the stock's probe reads CAFE and takes type 81 (SDRMCON 208D1070, ADDRSEL1 A8000041).
The model should fold addresses as the part does when AWIDTH is wider than the part's columns
(and when PAGEM/BANKM do not match), so that a wrong geometry fails as on hardware. The part's
geometry would come from the device profile (siemens-s66: 8 MiB, 256 columns).

## Minimal reproducer
```
cp "$FW89_FULLFLASH_S66" tmp/s66-gap.bin
tools/emu/emu.py start sdram-gap --device siemens-s66 --flash tmp/s66-gap.bin \
    --trace-io EBU --trace-time
# after 2 s: the trace shows SDRMCON1 (F0000058) = 20D52070 and ADDRSEL1 (F0000088) = A8000031
# on the stock's final pass; on the phone the stock ends with 208D1070 and A8000041.
tools/emu/emu.py stop sdram-gap
```
Or from FW89: a bare test that sets SDRMCON 20D52070 on the S66 and compares a halfword written at
A8000200 with what A8000000 returns: the phone folds, the emulator does not.

## Effect on FW89
FW89's flash boot copied the emulator trace (20D52070 on both controllers) and passed every
emulator test while failing on the phone. It now runs the stock's probe and takes type 81 or 82
as the stock does (hal/src/boot/ebu.c, `hal_sgold_start`); the host test test_s66_sdram covers
the folding part with a fake SDRAM. In the emulator the probe still takes type 82, so the
emulator tests cover only that branch; the type 81 branch runs only on hardware.
