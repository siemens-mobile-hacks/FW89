# SD card: reads have no access time

- Phones: el71, s75
- Status: open, seen in the source of 631b8405c5

## What happens

After CMD17 or CMD18 the MCI model starts the data after `MCI_NAC_CYCLES` = 2 card clocks
(`qemu/hw/amba/pl180-mci/pl180-mci.c`): 0.17 µs at 12 MHz. A read costs only its bus time, 1427
KiB/s raw for 8 KiB per CMD18 ([../hw/mmci.md](../hw/mmci.md)), 95 % of what the 1-bit bus can
carry. The card's own CSD says otherwise: `qemu/hw/sd/sd.c` sets TAAC to 0x26 (1.5 ms).

## What should happen

A card answers a read after its access time N_AC (SD Physical Layer Simplified Specification, part
1, sections 5.3.2 and 4.12.4): typically TAAC + NSAC × 100 clocks, 1.5 ms for this CSD, at most ten
times that and 100 ms. Real cards are often faster than their CSD says, but never 2 clocks. There is
no hardware measurement of the phones' card reads.

## Minimal reproducer

Time a file read in small pieces from the card and count its card commands (`--trace-io MCI`).
Loading a 637 KB ELF issued about 2500 commands, because the loader reads symbols 16 bytes at a time
and the FAT driver keeps one sector. At 1.5 ms per command that load would take about 3.7 s longer.

## Effect on FW89

The emulator is optimistic for everything that reads the card in small pieces: loading apps, the
media index, thumbnails. Estimate `/card` times as the emulator's time plus card commands × an
assumed access time.
