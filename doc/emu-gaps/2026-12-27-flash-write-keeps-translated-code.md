# Code that ran from flash still runs after the flash is erased and programmed

- Phones: all; seen on the S75 and S66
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

## Effect on FW89

None on a phone. In the emulator a package that was replaced or moved since the start can crash or misbehave, and
the two tests above fail.
