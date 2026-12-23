# An MMC card is only QEMU's eMMC model, never an MMC 3.x or RS-MMC card

- Phones: el71, s75 (the S75's slot is an RS-MMC socket)
- Status: open, seen in the source of 631b8405c5

## What happens

The card slot (`qemu/hw/sd/sd-slot.c`) creates an SD card, or with the launcher's
`--sdcard-type mmc` QEMU's eMMC model as a removable card (`tools/emu/emu.py` has no option for it).
FW89's tests attach the same model to the MCI's card bus by hand:

```sh
-- -drive if=none,id=mmc0,format=raw,file=card.img -device emmc,drive=mmc0,bus=CARD
```

There it comes first on the bus, ahead of the slot's empty SD card, and the detect output reports it
as inserted. The stock firmware of both phones identifies and uses it
([../hw/mmci.md](../hw/mmci.md) facts 21–26). It is not the model a real RS-MMC card needs:

- it is an embedded device (CID CBX = 01 "BGA", boot and RPMB partitions, CSD_STRUCTURE 3,
  EXT_CSD_REV 5): there is no MMC 3.x card (CSD 1.x, no EXT_CSD, the typical RS-MMC);
- its CSD always says 100 MHz (TRAN_SPEED 0x0B) and READ_BL_LEN 10;
- attached by hand, it can't be removed: `qom-set /machine/peripheral/SD_SLOT inserted false`
  removes only the slot's own empty card, and the detect line then says "no card" while one answers;
- it is never busy after a write
  ([2026-12-06-sd-card-programs-instantly.md](2026-12-06-sd-card-programs-instantly.md)).

## What should happen

A removable MMC 3.x RS-MMC (byte addressing, CSD 1.2, 20 MHz, no EXT_CSD) and an MMC 4.x card in
sector mode (over 2 GiB, EXT_CSD), with hot plug as for SD cards. The S75's socket is an RS-MMC
socket ([../hw/board-s75.md](../hw/board-s75.md)), the stock names "MMC/RSMMC card" (EL71v45 string
at 0xA08511EF) and has an MMC branch in its card identification (mmci.md facts 21–22), and the
owner's S75 runs an RS-MMC card.

## Minimal reproducer

```sh
truncate -s 64M card.img
python3 tools/emu/emu.py start mmc-gap --device siemens-s75 --flash <S75v40 fullflash> \
    --sdcard card.img --trace-io MCI --trace-time
# build/run/mmc-gap/trace.log: CMD55 and ACMD41 answer (an SD card)
python3 tools/emu/emu.py stop mmc-gap
```

## Effect on FW89

The MMC path is tested on the eMMC model (`test/emu/card_test.py` steps `mmc` and `mmchc`,
`test/emu/ramboot_test.py --card mmc`: byte and sector mode, read-write and read-only) and on the
host against a scripted card (`test/host/platform/test_sd_card.c`: RS-MMC 3.x, 2 GB byte mode, 8 GB
sector mode, a busy card, a 1.8 V card, a card that never gets ready). Not covered: an MMC 3.x card
without EXT_CSD, hot plug of an MMC card, and real card timing.
