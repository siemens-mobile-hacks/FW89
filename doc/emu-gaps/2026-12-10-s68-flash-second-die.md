# The S68's flash is one 64 MiB chip on CS0; the owner's phone has two 32 MiB dies

- Phones: s68 (point 2: the EBU model in general)
- Status: open, seen in the board files of 631b8405c5

## What happens

1. The S68 inherits one CFI flash from `siemens-sg2-elka.toml`: `FLASH0` on CS0, ST 0020:8819, 64
   MiB. Nothing is on CS2.
2. When a chip is smaller than its chip select's window, the emulator reads 0 above the chip.

## What should happen

1. The owner's S68 has 0089:880D on CS0 at 0xA0000000 and 0089:881C on CS2 at 0xA2000000, 32 MiB
   each ([../hw/board-s68.md](../hw/board-s68.md) facts 80–83).
2. A NOR die has no address pins above its size, so in a larger window it repeats: the owner's S68
   with CS0's 64 MiB window showed the first die again above 32 MiB.

## Minimal reproducer

`tools/emu/emu.py`'s device `siemens-s68+intel-pair` is the S68 with the two dies. With CS0 still at
the boot ROM's 64 MiB window (ADDRSEL0 0xA0000011), `xp /4wx 0xA21C0000` in the monitor gives zeros,
not the words at 0xA01C0000.

## Effect on FW89

The RAM boot (`hal/src/boot/ebu.c`, `map_second_die()`) decides by the dies' CFI sizes and falls
back to reads. The probe is tested on both models: the emulator's S68 gives
`flash id: cs0 0020:8819 cfi 0200 64 MiB, cs2 none`, the two-die device maps CS2. Of the read
fallback only the "upper half reads one value" branch runs in the emulator (its zeros), not the
repeat a real die shows.
