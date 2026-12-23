# No write-protected card: a read-only drive only sets the WP switch, never the CSD bits

- Phones: el71, s75
- Status: open, seen in the source of 631b8405c5

## What happens

`qemu/hw/sd/sd.c` turns a read-only drive (`-drive …,readonly=on`) into its write-protect switch
(`sd->wp_switch`) and refuses writes. The CSD it sends has PERM_WRITE_PROTECT and TMP_WRITE_PROTECT
clear. The phones have no WP line (microSD on the EL71, RS-MMC/MMC on the S75), so FW89 knows a
write-protected card only from those CSD bits (`platform/sd/sd_regs.c` `write_protected`). From the
code (not run), a read-only drive is therefore mounted read-write and every write fails at the card
with an I/O error, instead of the clean read-only mount (EROFS) a real write-protected card gets.

## What should happen

A way to present a card whose CSD has PERM_WRITE_PROTECT (bit 13) or TMP_WRITE_PROTECT (bit 12) set,
for example a `write-protect=perm|tmp` property on the sd-card device, or TMP_WRITE_PROTECT when the
drive is read-only.

## Minimal reproducer

Start with a card image attached as a read-only drive and read the CSD (CMD9): bits 13 and 12 are 0.

## Effect on FW89

The mount of a card that is write-protected by its CSD is untested in the emulator.
