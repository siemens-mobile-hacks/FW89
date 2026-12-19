# Memory card: `--sdcard` presents only SD cards, never an MMC or RS-MMC card

- Phone(s): el71, s75 (the S75's slot is an RS-MMC socket)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the launcher's `--sdcard-type mmc` (95bc1ffaf6, qemu 7aefed6e1c) puts QEMU's
  eMMC model in the slot as a removable card; it is still the eMMC model (no MMC 3.x card, fixed
  CSD), and tools/emu/emu.py has no option for it (source). Filed on /workspace/pmb887x-emu, commit
  ef7555cf19 (qemu 96ef1208ad), binary /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task T3.4b
- Status: partly fixed upstream: an MMC card can be put in the slot (`--sdcard-type mmc`, eMMC
  model); no MMC 3.x card

## What happens

The card slot (`qemu/hw/sd/sd-slot.c`, `sd_slot_create_card`) always creates a `TYPE_SD_CARD`,
and `--sdcard` (`src/main.cpp:586`) has no option for another card type. An SD card answers
CMD55/ACMD41 and never CMD1, so the emulator can't show how the stock firmware or FW89 treats an
MMC, RS-MMC or MMCmobile card, which is what the S75's socket takes and what the owner's S75 has
in it.

QEMU's own eMMC model (`TYPE_EMMC`, "emmc", JEDEC 4.3/4.5) can be attached to the MCI's card bus
by hand, outside the slot:

```sh
-- -drive if=none,id=mmc0,format=raw,file=card.img -device emmc,drive=mmc0,bus=CARD
```

It ends up first on the bus (`qemu/hw/sd/core.c` `get_card` takes the first child, and qdev
inserts children at the head), ahead of the slot's empty SD card, and the slot's detect output
reports it as inserted. The stock firmware of both phones
identifies it as an MMC card and uses it (traces in [../hw/mmci.md](../hw/mmci.md) facts 21-26),
and FW89's card test uses it (`test/emu/card_test.py` steps `mmc`, `mmchc`;
`test/emu/ramboot_test.py --card mmc`). This is a QEMU device used unmodified, not a change to
FW89, but it is not the model a real RS-MMC card needs:

- it is an embedded device (CID CBX = 01 "BGA", boot and RPMB partitions, CSD_STRUCTURE 3,
  EXT_CSD_REV 5): there is no MMC 3.x card (CSD 1.x, no EXT_CSD, the typical RS-MMC);
- its CSD always says 100 MHz (TRAN_SPEED 0x0B) and READ_BL_LEN 10;
- it can't be removed or inserted: `qom-set /machine/peripheral/SD_SLOT inserted false` removes
  only the slot's own (empty) SD card, the eMMC stays on the bus, and the detect line then says
  "no card" while one answers;
- like the SD card it is never busy after a write
  ([2026-12-06-sd-card-programs-instantly.md](2026-12-06-sd-card-programs-instantly.md)).

## What should happen

`--sdcard` (or a sibling option) should be able to present a removable MMC card, at least an
MMC 3.x RS-MMC (byte addressing, CSD 1.2, 20 MHz, no EXT_CSD) and an MMC 4.x card in sector mode
(over 2 GiB, EXT_CSD), with hot plug through the slot as for SD cards. Evidence that the phones
use such cards: the S75's socket is an RS-MMC socket ([../hw/board-s75.md](../hw/board-s75.md)),
the stock firmware names "MMC/RSMMC card" (EL71v45 string at 0xA08511EF) and has an MMC branch in
its card identification (facts 21-22), and the owner's S75 runs an RS-MMC card.

## Minimal reproducer

```sh
truncate -s 64M card.img
python3 tools/emu/emu.py start mmc-gap --device siemens-s75 \
    --flash /workspace/fullflashes/S75v40lg1.bin --sdcard card.img --trace-io MCI --trace-time
# build/run/mmc-gap/trace.log: CMD55 (0x37) answers, ACMD41 answers: an SD card; there is no
# option that makes the slot's card answer CMD1 and time out on CMD55 instead.
python3 tools/emu/emu.py stop mmc-gap
```

## Effect on FW89

None blocking: FW89's MMC path is tested on QEMU's eMMC model (both phones, byte and sector
mode, read-write and RAM-boot read-only) and on the host against a scripted card
(`test/host/platform/test_sd_card.c`: RS-MMC 3.x, 2 GB byte mode, 8 GB sector mode, a busy card,
a 1.8 V card, a card that never gets ready). Not covered by the emulator: an MMC 3.x card
without EXT_CSD, hot plug of an MMC card, and real card timing; these stay on T7.4's hardware
checklist.
