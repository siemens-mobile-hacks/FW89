# The SDRAM accepts any SDRMCON geometry and timing and never folds an address

- Phones: all (seen on the S66, CX70 and S65)
- Status: open, reproduced on 5ce5b26bc7 (QEMU 09e814446e, hwdb 6f8befb559)

## What happens

`qemu/hw/ifx/ebu/ebu.c` maps CS1's RAM as a flat region behind the ADDRSEL window. The mapping
ignores the column width (AWIDTH), page and bank masks (PAGEM, BANKM) and timing fields in
SDRMCON. `PMB887X_MEMORY_TIMING=1` doesn't change this. The S66 inherits `size = 0x800000` for its
SDRAM from `hwdb/board/include/siemens-sgl-r65.toml`. This supplies only the capacity to the
generic SDRAM device in `qemu/hw/mem/sdram/sdram.c`, which also accepts row and column counts.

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

With a built SGOLD image and `FW89_FULLFLASH_S66` set to the stock base, the FW89 test reproduces
the boot failure. The test renames the model to `X66` in a disposable copy of the flash and boots
it on `siemens-s66`.

```sh
PATH="$PWD/.venv/bin:$PATH" python3 test/emu/sgold_audio.py \
    --board s66 --name sdram-gap-fw89 --no-build --unknown
```

The serial log reports `board=sgold` and `ram=16M`, followed by `detected-generic from s66` and
`ram probed`. After `boot: fiq stack set, nx_start`, it reports `Assertion failed : at file:
mm_heap/mm_malloc.c:267 task: Idle_Task`. The player never starts.

The same assertion stops `sgold-format-unread` before the storage setup screen. It also renames
the S66 to `X66` and uses the same build and stock base.

```sh
PATH="$PWD/.venv/bin:$PATH" python3 test/emu/sgold_format.py \
    --board s66 --name sdram-gap-unread --no-build --unread
```

For the `sgold-boards` cases, set `FW89_SGOLD_DUMPS` to directories with stock dumps of the CX70,
S65 and CX75. The test renames copies to `X65`, `Y65` and `Z75`, respectively, and boots them on
their original emulator devices.

```sh
PATH="$PWD/.venv/bin:$PATH" python3 test/emu/sgold_boards.py \
    --board s66 --name sdram-gap-boards --no-build --only CX70,S65,X65,Y65,Z75
```

The `X65` and `Y65` boots report `board=sgold`, `ram=16M` and `ram probed`, then hit the same
`mm_malloc` assertion in `Idle_Task`. Both use the 8 MiB R65 SDRAM model. The recognised CX70 and
S65 boots report `ram=8M` and reach the UI. `Z75` also reaches the UI with `ram=16M` because the
CX75's Sirius model has 16 MiB of backing RAM.

## Effect on FW89

FW89 runs the stock's probe and takes type 81 or 82 (`hal/src/boot/ebu.c`, `hal_sgold_start` and
[SGOLD startup fact 5](../hw/sgold-startup.md)). A recognised S66 uses its board's 8 MiB for
the heap. A generic boot uses the measured size via `hal_sgold_ram_probed`. In the emulator, the
16 MiB result makes `up_allocate_heap` set the heap limit to `0xA9000000`. NuttX places the guard
just below that limit, past the end of the RAM at `0xA8800000`. `mm_malloc` asserts when it tries
to read the guard after the initial free block.

The host test `test_s66_sdram` checks the folding case with a fake SDRAM.
