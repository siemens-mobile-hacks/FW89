# Code that ran from flash still runs after the flash is erased and programmed

- Phones: all; seen on the S75, S66 and E71
- Status: open, reproduced on 4338c1f979 (qemu 0a9c588e71)

## What happens

`cfi_flash_data_write()` and `cfi_flash_erase_block()` (`hw/block/cfi-flash/cfi-flash.c`) change the bytes
of the ROM device directly, and nothing tells QEMU to drop the blocks it translated from them. When the
partition is back in ROMD mode and the CPU comes to an address where a block started before, the old block
runs instead of the new code.

FW89 comes to it when a package is installed over the place where another, or the same one at another
address, ran since the start. In the test below the `ssh` package runs at A1109000, is uninstalled and
installed again at A1123000, 104 KiB further on:

- S75: `strncmp()` returns to A11233D8 in the package. An old block there pops r4 to r6 and the PC without a
  push: SP is 16 bytes too high and the PC is 0 (prefetch abort).
- S66: the same with the package at A1588000 and then A15A3000. `platform_ssh_stop()` comes back with r5 lost
  (data abort at 00000042).

The registers at the abort are the same in every run. Where the store puts a package decides whether old
blocks are met, so other images and phones pass.

## What should happen

The new code runs. On the phone the I-cache can hold old code too, and FW89 invalidates it after every
write (`memprot_flash_close()`, `os/nuttx/arch/pmb887x/pmb887x_mmu.c`). QEMU ignores that instruction and
relies on the device to report writes: `memory_region_flush_rom_device()`, as
`hw/block/pflash_cfi01.c` does. It asks for ROMD mode, so the flash model can collect the range that was
written and call it in `cfi_flash_romd_map()`.

An emulator built with that change passes the test on the EL71, S75 and S66. The same build without the one
call aborts as above.

## Minimal reproducer

```sh
CHECK_TESTS="bluetooth-package sgold-bluetooth-package" CHECK_BOARDS="s75 s66" scripts/check.sh build emu
```

with FW89 9f6f167b5: the S75 aborts at the server's start after the second install, the S66 when the third
install stops the server.

## E71 core update

Boot an E71 debug flash built at `07e51e560` and install the debug core from `c5d95d623`
through Files, with the firmware image as the only member at flash offset 0x80000.
The updater reports success. On automatic restart the early PMIC log reaches
`platform_console_begin` and the CPU reports a data abort at A0318B58 with R3 and
FAR both E121F001.

The old instructions at A0318B54 and A0318B58 load a pointer from A0318B78 and read
a byte through it. In the new image A0318B78 holds instruction E121F001 and
A0318B58 branches to `platform_console_muted`. Executing the old translation with
the new literal explains both the PC and the fault address. The flash matches the
new image byte for byte. Starting a fresh emulator process with the same flash
reaches the UI.

The E71 update from `c663977c` to `6be960a1` also reproduced this on automatic restart.
PC A0122BAC faulted with FAR and R3 both EB02F16D. The old image has an ARM byte
load through R3 there (E5D33000). The replacement has Thumb code at that address.
All 6,728,448 installed bytes match. Starting another process on the installed flash
reached `fw89_main: ui 0`.

## S66 firmware update over ADB

With emulator `4338c1f979`, install an S66 firmware body that moves code
between builds using `adb shell -T -e none fw89 install - < firmware.bin`.
The observed switch was from a development build based on `5950e329` to
one based on `eca010b3`. On automatic restart, AppBringUp aborts at
A0D28E24 with LR A0AE7F14 and R6 and FAR both 42BCBDF8.

The old call at A0AE7F10 goes to A0D28E18, which loads R6 from A0D2906C
and reads a byte through it at A0D28E24. The new call goes to A0D2A6A0.
The new word at A0D2906C is 42BCBDF8, exactly the fault address. All
5,863,952 body bytes match the file and the installed Start passes its
checksum. Starting a fresh emulator process with the same flash reaches
`fw89_main: ui 0`.

## Effect on FW89

None on a phone. In the emulator a package that was replaced or moved since the start can crash or misbehave, and
the two tests above fail.
