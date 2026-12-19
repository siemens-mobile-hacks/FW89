# SD card: reads have no access time

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: `hw/sd/sd.c` unchanged: reads still answer after MCI_NAC_CYCLES 2. Filed on
  /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary `build-fresh/pmb887x-emu`
- Found by: spike S9.1
- Status: open

## What happens

After a read command (CMD17, CMD18), the MCI model starts the data after `MCI_NAC_CYCLES` = 2
card clocks (`qemu/hw/arm/pmb887x/mci.c` lines 26, 285, 307): 0.17 µs at FW89's 12 MHz. A read is
then only its bus time: 1427 KiB/s raw for 8 KiB per CMD18 (`doc/hw/mmci.md`, "Measured in the
emulator"), 95 % of what the 1-bit bus can carry.

The emulated card's own CSD says otherwise. For a standard-capacity card, `qemu/hw/sd/sd.c` line
606 sets CSD byte 1 (TAAC) to 0x26 (1.5 ms), and byte 2 (NSAC) to 0.

## What should happen

A card answers a read after its read access time (N_AC). The SD Physical Layer Simplified
Specification, part 1, defines it from TAAC and NSAC in the CSD (section 5.3.2, and the timing
diagrams in section 4.12.4). The typical value is TAAC + NSAC × 100 clocks, which is 1.5 ms for
this CSD. The maximum is ten times that, at most 100 ms. Real cards are often faster than their
CSD says, but never as fast as 2 clocks: flash pages must be read and corrected first. No
hardware measurement of the phones' card reads exists yet (`doc/hw/mmci.md`).

## Minimal reproducer

```
FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin test/emu/loadspeed.py --board el71 --runs 1
```

Loading `/card/apps/hdec.elf` (637 KB) issues about 2500 card commands, because NuttX's loader
reads symbols 16 bytes at a time and the FAT driver keeps one sector. The `elfload:` line shows
`card-cmds`. In the emulator the reads cost bus time only. With 1.5 ms per command the same
load would take about 3.7 s longer.

## Effect on FW89

The emulator can't say how long loading code or data from the card takes when that means many
small reads. Spike S9.1 (`doc/spikes/S9.1-app-load-speed.md`) gives the `/card` figures as
the emulator's time plus card commands × an assumed access time, and lists that access time as
a hardware measurement to make. Anything else that reads the card in small pieces (the media
index, thumbnails) is optimistic in the emulator for the same reason.
