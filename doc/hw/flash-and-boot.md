# Stock flash layout and boot

How the stock firmware of the EL71 and S75 lays out the flash, and how the bootcore starts whatever
is in the firmware area. FW89's own maps, and what it does with each region, are in
[../storage.md](../storage.md).

## EL71 flash layout (64 MiB, 256 KiB blocks)

Sources: the stock firmware's own region table, recorded by web-tools' region test in
`/workspace/reference/flash-regions-report/report.json` (for
`20230919_EL71_v45_clean_recalc.bin`); 256 KiB block tags at block end + 0x3FFE0; Ghidra /es89/EL71.

| Region | Address, size | Contents | FW89 |
|---|---|---|---|
| BCORE | A0000000, 256 KiB | Bootcore "BC85" v0300, BROM header, FFS descriptor at A003A000, model/IMEI records near A003E000 | **never written** |
| EELITE | A0040000, 256 KiB | Small EEPROM blocks (calibration and settings); patched images also keep a swilib table at A0074000 | **never written**; calibration may be read |
| Firmware | A0080000 … A1FFFFFF | Stock code and data, language pack at A15C0000, resources at A1B00000 | replaced by FW89 |
| TEGIC | A2000000, 256 KiB | T9 dictionary | part of FW89's data region |
| FFS_2 "Config" (2:) | A2040000, 8 MiB | Stock file system | in FW89's data region; mounted in place by sieffs |
| FFS_0 "Data" (0:) | A2840000, 17.75 MiB | Stock file system | in FW89's data region; mounted in place by sieffs |
| FFS_1 "Cache" (1:) | A3A00000, 5 MiB | Stock file system | in FW89's data region; mounted in place by sieffs |
| (unnamed) | A3F00000, 256 KiB | The EEPROM's spare block, empty (all 0xFF) in EL71v45. If it holds a whole copy of a block (check sum in its last 8 bytes, A3F3FFF8), the stock restores that block from it at the start and erases the spare (A0576594); FW89 doesn't look. x65flasher counts it as firmware | FW89's (data region) |
| EEFULL | A3F40000, 512 KiB | Large EEPROM blocks (calibration, IMEI-related, settings) | **never written**, but for the AFC learning's sums (5439 +0x34, 16 bytes) and, on the E71 only, the AFC sub-range (5436 +0x12), saved the stock's way ([../hw/eefull-write.md](../hw/eefull-write.md)); calibration may be read |
| EXIT | A3FC0000, 256 KiB | The stock's crash and turn-off log ([../hw/exit-crashlog.md](../hw/exit-crashlog.md); 28 % non-0xFF) | FW89 writes its own log there in the same format |

The partition names used in the code are in a table at A08BA410 (EEFULL, FFS_0/1/2, EELITE,
TEGIC, EXIT, BCORE). The EEPROM block format, and which blocks are security-related, are described
in `/workspace/reference/papuas111/05-eeprom.md`. The Siemens service `.map` files in
`/workspace/TgSorted/3-reference/docs/S68.zip/*/map/*.map` describe single blocks (German
comments).

### How the stock firmware finds its partitions (FW89 doesn't need this)

FW89 lays the flash out itself ([D8](../decisions.md)), so these facts only matter for `fw89img
inspect` and for understanding stock images. FW89 needs only the kept regions (the bootcore, EELITE
and EEFULL), whose addresses are fixed per model and listed in the board overlays.

- The stock firmware finds its partitions through an `"OTP\0"`-tagged pointer inside the firmware
  area: near offset 5 MB in EL71v45, 1.7 MB in S68v52.
- The bootcore's descriptor at A003A000 only describes FFS_0 (EL71: 0x47 blocks, S68: 0x6B
  blocks).
- Each FFS block also carries its partition name in its last 0x20 bytes.
- `/workspace/node-sie-ffs/src/fullflash/partitions.ts` finds partitions both ways.
- **The S75 differs.** In S75v40lg1:
  - the `OTP\0` pointers sit at file offsets 0x1E62C8 (first of five), all pointing to
    0xA04C7AF4, inside the firmware area;
  - the bootcore descriptor at A003A000 is blank (0xFF);
  - FFS blocks have no name tag at their end: the last 0x20 bytes of the first block of
    FFS_0, FFS_1 and FFS_2 hold binary words, not an ASCII name.

## S75 flash layout (64 MiB = two 32 MiB Intel chips, 128 KiB blocks)

Source: `report.json` entry for `S75v40lg1.bin` (same file as
`/workspace/fullflashes/S75v40lg1.bin`).

| Region | Address, size | FW89 |
|---|---|---|
| BCORE | A0000000, 256 KiB by the firmware's table (x65flasher counts only the first 128 KiB as bootcore and A0020000–A003FFFF as firmware); bootcore version 0202 | **never written** (the whole 256 KiB) |
| EELITE | A0040000, 128 KiB | **never written** |
| UNUSED | A0060000, 128 KiB | Empty (all 0xFF) in S75v40lg1; x65flasher counts it as firmware. FW89's: spare, left erased |
| Firmware | A0080000 … A1BFFFFF | replaced by FW89 |
| FFS_0 | A1C00000, 27.75 MiB | in FW89's data region; mounted in place by sieffs |
| FFS_1 | A37C0000, 2 MiB | in FW89's data region; mounted in place by sieffs |
| FFS_2 | A39C0000, 5.75 MiB | in FW89's data region; mounted in place by sieffs |
| (unnamed) | A3F80000, 128 KiB | Empty (all 0xFF) in S75v40lg1; x65flasher counts it as firmware. FW89's (data region) |
| EEFULL | A3FA0000, 256 KiB | **never written**, but for the AFC learning's sums (5439 +0x34, 16 bytes) saved the stock's way ([../hw/eefull-write.md](../hw/eefull-write.md)) |
| EXIT | A3FE0000, 128 KiB | The stock's crash and turn-off log, including the string `M_x75`. FW89 writes its own there in the same format |

The second flash chip starts at A2000000, on CS2 ([../hw/nor-flash.md](../hw/nor-flash.md)). The
S68's stock layout and kept regions are in [../hw/board-s68.md](../hw/board-s68.md).

## How the firmware is started

Sources: disassembly of `/workspace/fullflashes/EL71v41lg91.bin` at 0xA0001008–0xA0001060, the
bsp's `lib/init/header.S`, and the stock EL71v45 image.

1. The CPU starts in the boot ROM (BROM, `brom_boot_from_flash` at 00400178). The BROM reads the
   flash header at offset 0x30–0x3C (entry 0xA0001000, its complement, then 0xA0001008, then
   `CJKT`) and starts the bootcore.
2. The bootcore checks for service and update requests (it calls 0xA000A738 first; inference:
   that is the boot-mode check).
3. It reads the word at 0xA008003C. If it is `CJKT` (or 0x930D572B), it jumps with
   `ldr pc, [0xA0080038]`. **No checksum or signature covers the firmware.**
4. Stock EL71v45 at 0x80000: the 64-byte header is 0xFF except `0x38 = 0xA0090000` and
   `0x3C = "CJKT"`. Build information follows at A0081000 ("mch_x75idbi18",
   "M_x75plat_MP_main_1.0", "M_swiftemea_TH", 2006-11-24).

**S75v40 at 0x80000 differs:**
- The entry pointer at 0x38 is 0xA0080000 (the slot itself), with `CJKT` at 0x3C.
- At 0x80000 sits a trampoline `ldr pc, [pc, #-4]` followed by the word 0xA0090000.
- The S75's BROM header is at 0x30: 0xA0000000, its complement, 0xA0000074, `CJKT`.
- Both bootcores jump with `ldr pc` through the word at 0xA0080038; on the S75 that word leads to
  the trampoline (verified, [../hw/boot-handover.md](../hw/boot-handover.md)). S68v52 looks like the
  EL71 (0x38 = 0xA0090000).

FW89 therefore puts **both** forms in its image:
- a trampoline at 0x00 (`ldr pc, [pc, #-4]` plus FW89's entry address);
- 0xA0080000 at 0x38;
- `CJKT` at 0x3C.

That works whichever way a bootcore jumps. The bsp's `header.S` (BOOT_FLASH variant) writes the
same 64-byte layout.

### What the stock firmware binds to the phone

The stock firmware checks values tied to the flash chip's serial number (bootcore HASH/IMEI, SKEY
and BKEY in EEPROM, block 5468; see `/workspace/pmb887x-emu/docs/recalc-siemens-fullflash.md`).
These are the stock firmware's own checks. FW89 does not need them and must not change the
blocks.

## Recovery

The bootcore's service mode lets a flasher rewrite the firmware area even when the firmware does
not start. See `/workspace/reference/papuas111/02-boot-and-modes.md`, `/workspace/sieflasher` and
web-tools' flasher. Because the bootcore is never touched, a broken FW89 on a real
phone is recovered by flashing a backup of the original fullflash. On the EL71 the bootcore runs
a keyless loader only when the slot's hook at 0xA008FE00 returns the phone's boot key
([../hw/uart-boot.md](../hw/uart-boot.md) facts 20-27); with the slot half-written, the
flasher needs a loader that carries the key itself. On the emulator, every run uses
a copy, so nothing needs recovering.

## Emulator model detection

pmb887x-emu detects the phone model from Siemens model records at 0x8FC80, 0x220, 0x880 or 0xC80
(`/workspace/pmb887x-emu-web/doc/architecture.md`). 0x8FC80 lies inside the firmware area, which
FW89 overwrites. FW89's tools therefore always pass `--device siemens-el71` or
`--device siemens-s75`.
