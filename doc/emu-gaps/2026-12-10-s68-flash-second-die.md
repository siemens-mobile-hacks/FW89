# The S68's flash is one 64 MiB chip on CS0; the phone's package appears to have a second die on CS2

- Phone(s): s68 (and the EBU model in general)
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bsp e0a5937)
- Found by: the owner's first S68 RAM boot (main 0d08520), [../hw/board-s68.md](../hw/board-s68.md)
  facts 78–81
- Status: open

## What happens

1. `include/siemens-sg2-elka.toml` gives the S68 one CFI flash, `FLASH0` on CS0, ST 0x0020/0x8819
   (64 MiB). The S68 inherits it. Nothing is on CS2, so the stock firmware's CS2 probe
   ([../hw/ebu-sdram.md](../hw/ebu-sdram.md) fact 20) finds nothing and every address reaches the
   one chip through CS0.
2. When a chip is smaller than its chip select's window, the emulator reads 0 above the chip.
   With a 32 MiB chip on CS0 and the boot ROM's 64 MiB window (ADDRSEL0 0xA0000011), the
   monitor shows `xp /4wx 0xA21C0000` → `0x00000000 …` while 0xA01C0000 holds code.

## What should happen

1. On the owner's S68 everything FW89 read below 0xA2000000 matched the phone's own fullflash,
   and everything above didn't (board-s68.md fact 80). The package is drawn with two flash enables
   (F1_CE = CS0, F2_CE = CS2, fact 69), and the stock firmware is the S75's platform, which maps a
   second 32 MiB chip on CS2 (ebu-sdram.md fact 18). So the S68 most likely has two 32 MiB dies,
   CS0 at 0xA0000000 and CS2 at 0xA2000000, like the bsp's `siemens-sg2-x75.toml`. The dies' IDs
   are unknown (no CFI read in RAM boot, D38).
2. A NOR die has no address pins above its size, so in a larger window it repeats (the window's
   upper 32 MiB shows the die again). Inference: no hardware read of it yet.

## Minimal reproducer

A board file with two 32 MiB chips (the S75's parts, as a stand-in) on a copy of a fullflash:

```sh
mkdir -p tmp/board/include
cp third_party/bsp/lib/data/board/include/*.toml tmp/board/include/
# in a copy of include/siemens-sg2-elka.toml: FLASH0 { vid = 0x0089, pid = 0x880D } on CS0 and
# a [peripheral.FLASH1] cfi-flash { vid = 0x0089, pid = 0x881C } with ebu.cs = 2, saved as
# include/siemens-sg2-elka-2die.toml; siemens-s68.toml extending it as siemens-s68-2die.toml
python3 tools/emu/emu.py start s68hw-2die --device $PWD/tmp/board/siemens-s68-2die.toml \
    --flash COPY.bin --rw --serial --wait-serial
python3 tools/emu/emu.py mon s68hw-2die "xp /4wx 0xA21C0000"   # zeros, not the words at 0xA01C0000
```

With that model, FW89 main ce48ad2's S68 RAM-boot payload (no CS2 mapping) prints the owner's lines:
`sieffs: 107 blocks … 0 records … READ ONLY (damaged)` for FFS_0 and FFS_1 and FFS_2 mounted.

## Effect on FW89

- With the bsp's S68 the RAM-boot tests can't show the owner's failure; they pass.
- FW89's RAM boot now maps CS2 when CS0's upper 32 MiB repeats the lower or reads one value other
  than erased (`hal/src/boot/ebu.c`, `map_second_die()`), and logs `flash: …` after the banner.
  The two-die model exercises the "one value" branch (the emulator's zeros), not the repeat a real
  die would show. The emulator gap is not worked around: on the bsp's S68 FW89 keeps CS0 at 64 MiB.
- The S68 **flash image** (`hal_boot_ebu()`) still maps only CS0; it would fail the same way on a
  two-die phone. Not changed: the flash build isn't run on the S68 yet.
