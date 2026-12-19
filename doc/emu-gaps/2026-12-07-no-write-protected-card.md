# No write-protected card: a read-only drive only sets the WP switch, never the CSD bits

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: `hw/sd/sd.c` unchanged: a read-only drive sets only the WP switch. Filed on
  /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: T6.2 (Files app), testing how it handles a read-only card
- Status: open

## What happens

QEMU's SD card model (qemu/hw/sd/sd.c) turns a read-only drive (`-drive ...,readonly=on`) into its
write-protect switch (`sd->wp_switch`, reported to the slot with `sdbus_set_readonly()`) and
refuses writes. The CSD it sends always has PERM_WRITE_PROTECT and TMP_WRITE_PROTECT clear
(`csd[14] = 0x00`). The PMB887x phones have no WP line (microSD on the EL71, RS-MMC/MMC on the
S75), so FW89 only knows a card is write-protected from those CSD bits (platform/sd/sd_regs.c
`write_protected`, os/nuttx/boards/pmb887x/src/fw89_card.c `geo_writeenabled`). From the code
(not run), a read-only drive is therefore mounted read-write and every write fails at the card
with an I/O error, instead of the clean read-only mount (EROFS, os/nuttx/patches/0003) a real
write-protected card gets.

## What should happen

A way to present a card whose CSD has PERM_WRITE_PROTECT (bit 13) or TMP_WRITE_PROTECT (bit 12)
set, for example a `write-protect=perm|tmp` property on the sd-card device, or setting
TMP_WRITE_PROTECT when the drive is read-only.

## How FW89 tested instead

The read-only path is tested with the RAM-boot image, which reports every card as not
write-able by design (D38): the Files app's new folder, rename, delete and copy onto the card each
show "The memory card is read-only." (T6.2 report). No workaround is in the code.
