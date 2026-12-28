# S75 cold boot on the two flash populations

The S75 comes with an Intel or a Spansion flash pair. This covers how the stock identifies them,
their timings and mapping, and the volatile sector protection the Spansion pair starts with.

## Volatile sector protection

The boot log of the owner's S75 (HWID 400) reports 228, 16 and 46 protected
physical sectors in FFS_0, FFS_1 and FFS_2 on two Spansion dies. Autoselect
reports DYB and PPB together. The log alone cannot distinguish them.

Ghidra S75v47, rSIEMENS_S75_v47_clean.bin (hex byte offsets, halfword writes):

* FLASH_AMD_UnlockCycles at A13B6DE0 masks the target to the command base
  and sends AA at +AAA and 55 at +554. FLASH_AMD_ReadIndicator at A13B71C4
  uses that helper, enters autoselect and reads the indicator at +6.
* FLASH_AMD_WriteSectorDYB at A13B7354 selects 00 or 01 from the request
  flag at A13B7364–A13B7378. A13B7384–A13B73B4 uses the unlock helper
  on the requested sector, writes E0 at +AAA, then A0, the selected bit,
  90 and 00 at the sector base. A13B7380 and A13B73BC bracket these cycles
  with the flash window helpers. There is no persistent protection operation.
* FLASH_AMD_SaveRestoreDYBsAcrossLockUpdate at A13B7F04 walks sectors.
  A13B7FC0–A13B7FFC reads each DYB into a bitmap. A13B8108–A13B8148
  sends the unlock pair, E0 at +AAA, A0 at the base, the saved bit at
  the sector address, then 90 and 00 at the base. A13B7EE8 extracts
  one bit. A13B815C advances the iterator. The lock operation in between
  is outside FW89's scope.
* See [NOR facts 32–35](nor-flash.md) for the stock boot trace and sector
  ranges. FW89 uses the clear value (01) on protected stock filesystem
  sectors and on those of its own disk, and checks combined protection again before mounting or erasing
  ([storage.md](../storage.md#a-chip-that-starts-protected)). Around each
  write to the apps area or the crash log (EXIT) it clears the one sector and sets it again (00). It leaves
  persistent protection, lock registers, EEPROM and boot sectors alone.

The C81's stock has the same routines ([board-c81.md](board-c81.md) fact 37), and FW89 treats a C81 with
these dies as the S75.

## Stock identification

Ghidra S75v47, rSIEMENS_S75_v47_clean.bin, ARM little endian. A13A70C0 checks QRY
and reads the CFI command set. A13A7350 reads Intel IDs. A13A71F4 reads the AMD
autoselect ID, including the extension. A13A7150 looks up **16** 12-byte records
at SRAM 8EA40 (ROM A13A7860, first vendor at A13A7864). The first word is the
type, followed by vendor and device. S75v40 has the same list at A13A4364.

| Vendor | Device → stock type (hex) |
| --- | --- |
| 0089 | 880C → 05, 880F → 06, 880D → 07, 8810 → 08, 887E → 0B, 881C → 09, 8819 → 0A |
| 0020 | 880D → 0C, 8810 → 0D, 8819 → 0E |
| 0001 | 227E2218 → 10, 227E2230 → 12, 227E2223 → 13 |
| 00EC | 22FC0401 → 14, 22FD0401 → 15 |
| 0022 | 8820 → 16 |

The list is shared identification code. It does not establish supported board
populations, geometry or write algorithms. At A13A7468 the command set selects
Intel/ST (1, 3, 200 hex, writer A13A7378) or AMD (2, A13A7280). In the latter
case A13A72BC branches on type. Only 12 takes the D0 path. Types 10 and 14
encode the setting in the address with C0. The others leave this path without
a configuration command. A13A72DC–A13A7308 gives the type 12 sequence in 16-bit
bus cycles. Write AA at word 555, 55 at 2AA, D0 at 555, then the configuration
value and F0 at word zero. These are volatile read settings.

## Stock timings and mapping

A02B8C30 selects the timing profile. A02B8D14 loads the fast profile from
A02B8D54/58, and A02B8CB0 loads 1FCB from A02B8D48. A02B9B28 switches between
the main and alias windows and calls the SRAM routines for burst configuration.
Cross-check with S75v40 (literals A02B6E0C, A02B6E18/1C), pmb887x-emu
9c9b5764b5, stock fullflash copy, siemens-s75 and tools/emu/emu.py's
siemens-s75+spansion, --trace 'FLASH*,EBU'. Values below are hex.

| Setting | Intel 880D + 881C | Spansion 227E:2230 × 2 |
| --- | --- | --- |
| CS0 asynchronous BUSCON / BUSAP before protection | 00520600 / 45F15222 | 00520600 / 85B15222 |
| CS0 burst BUSCON / BUSAP | A2520E00 / 89221222 | A2520E00 / 875A1222 |
| BFCON | 0403 → 4603 → 4F43 | same, retained for CS2 |
| CS2 | asynchronous 00522601 / 48D05211 | same timings and burst mode as CS0 |
| Commands | CS4 and CS2 | CS4 and CS6, asynchronous, protected after use |
| Flash read setting | 20C3 on CS0 | 1FCB on both |

Both traces have the same 32 MiB windows A0000000 and A2000000, CS1 SDRAM
at A8000000, SDRMOD 33, SDRMCON 00D7A870, refresh count 19 and CS3 setup.
No new strap, CPU or SDRAM profile was observed. The owner's handset
reports HWID 400 and two 32 MiB CFI 0002 dies with 0001:227E:2230.

FW89 uses the Spansion timings only when both dies have that extended ID, and burst mode only for
the pairs it has timings for. Any other die its NOR driver can program runs on slow asynchronous
timings ([flash-chips.md](flash-chips.md) facts 11 and 12).
See [the emulator limitation](../emu-gaps/2026-12-16-s75-burst.md).

## Other stock layouts and peripherals

Ghidra S75v47 A022FF78 probes CS0, CS2 and CS3. It assigns 16 MiB to first
types 06 and 10, and 32 MiB to 07, 0C, 12 and 14. The CS2 switch around
A0230160 can place a 32 MiB die at A2000000 for the following type pairs.
These are **candidate mappings**, before subsequent initialization checks.

| First | Possible second |
| --- | --- |
| 07 | 07, 09, 0A, 0C, 12 |
| 0C | 07, 0C |
| 12 | 09, 0A, 12 |
| 14 | 14 |

The same routine handles 16 MiB second dies, a 64 MiB type 13 after 12,
and a third 32 MiB type 09 at A4000000 after second type 07, 09 or 0A.
FW89 accepts one 64 MiB die or two of 32 MiB (`[detect] flash` in `boards/s75.toml`), sized by the
CFI query and not by this stock table.

Additional stock v40 emulator runs with only the FLASH0/FLASH1 part IDs
changed showed 07+07 programming 20C3 and 89221222 on **both** dies.
07+12 and 12+09 exited early at A01CC018. The stock image alone cannot
establish why. The boot logic for a second 881C does not apply to every Intel die.

Ghidra S75v47 A0245C30 (loop A0245D70) and A0245E14 separate the lower four
model bits from Bluetooth and band selection. See [straps](boot-handover.md)
facts 22–24. PMIC initialization A01F1C08 sets register 09 to FF and 14 to
3A, consistent with [PMIC](pmic.md) fact 36 and boards/s75.toml. The handset
reports ST 25 where the default emulator reports Dialog 85. Both already
use this startup profile. The W2182 display/audio bridge is a separate
hardware difference covered by [the W2182 driver](w2182.md). The v47 basic
initialization at A038D4B8 matches the first 38 halfwords at v40 A038DB54.
Neither
peripheral selects the memory timings.
