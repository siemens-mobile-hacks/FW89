# NOR flash: chips, read-while-write partitions, commands, and /data

## Summary

- **EL71:** one ST M58PR512LE (0020:8819) at A0000000, 64 MiB: 256 blocks of 256 KiB, a 1 KiB
  write buffer, eight read-while-write partitions of 8 MiB. Command set 0x0200 (Intel
  Performance): word program is 0x41 and buffered program 0xE9, not 0x40/0xE8.
- **S75:** two Intel chips of 32 MiB, 128 KiB blocks, a 64-byte write buffer. 0089:880D at
  A0000000 (CS0) has sixteen partitions of 2 MiB and four 32 KiB parameter blocks at the top
  (A1FE0000). 0089:881C at A2000000 (CS2) has its four parameter blocks at the bottom and declares
  no partitions. Command set 0x0001 (0x40/0xE8).
- **The owner's S75** has instead two Spansion S29WS256N dies (0001:227E:2230, CFI command set
  0x0002, AMD's), 32 MiB each: 4 × 32 KiB, 254 × 128 KiB and 4 × 32 KiB sectors, a 64-byte write
  buffer, sixteen banks of 2 MiB (facts 27–31). FW89 drives them with the stock's own sequences
  (facts 33, 36). At stock mount it may clear the volatile DYB of a protected FFS sector, and
  around a write to the apps area that of its sector, which it sets again
  ([Ghidra evidence](s75-flash-boot.md)).
- FW89's apps region (A1000000–A17FFFFF, D43) and data region (A1800000 up) start on partition
  boundaries on both phones, above the partitions that hold the fw region: programming or erasing
  either never stops code fetches from FW89's code, and writing `/data` never stops code running
  from the apps region (fact 7). The read-while-write proof confirms it in the emulator (fact 15).
- Flash map 3 (D114) added apps_low (A0800000–A0F7FFFF), which shared a partition with the stock
  region and the crash log. Flash map 5 (D136) removes both: apps_low is A0800000–A0FFFFFF, all
  of EL71/E71/S68 partition 1 and S75 partitions 4–7, so every partition from
  A0800000 to the apps area's end is apps area only. Programming a block of a partition turns
  every read of that partition into a status read until it ends, so the store writes only pieces
  whose partition holds no code: EL71/E71 A0800000–A17FFFFF, S75 A0800000–A0FFFFFF, S68
  A0800000–A0FFFFFF while the image fits the fw region. An image whose tail runs into the apps
  area (EL71/E71 `image_into_apps`, or an S75 debug image reaching A083FFFF) makes the partition
  with its tail flasher-only (EL71/E71: A1000000–A17FFFFF stays writable; S75: A0A00000–A0FFFFFF;
  the boot log's `apps: piece` lines). In the emulator flash operations complete at once
  ([emu gap](../emu-gaps/README.md#fixed-upstream)), so this rule is checked
  by the piece logic, not by a stall.
- The stock firmware writes every flash command with the EBU write protection of the
  asynchronous flash alias (BUSCON4 WRITE) lifted only for that command group, from SRAM, with each
  block unlocked only for its operation (facts 9–11). FW89's NOR driver (`hal/src/cfi/`, its one
  store `hal_cfi_put()` in `cfi_bus.c`) does the same.
- In the emulator Intel/ST programs and erases finish at once and suspend does nothing
  ([../emu-gaps/2026-12-06-cfi-flash-instant-operations.md](../emu-gaps/README.md#fixed-upstream);
  its AMD part takes the datasheet's typical times, fact 36),
  and the EBU write protection doesn't apply to flash
  ([../emu-gaps/2026-12-06-ebu-flash-write-protect-ignored.md](../emu-gaps/README.md#fixed-upstream)).
- **EL71 program regions:** the M58PR512LE takes either repeated programs of the first 16 bytes
  of every 32 or one program of a whole 1 KiB region, never both and never twice before an erase
  (fact 16). The stock firmware keeps to it (fact 17), and so does sieffs, FW89's `/data` since
  D68; littlefs with prog_size 16, `/data` before it, didn't (fact 18). The S75's chips have no regions
  (fact 19). See [../spikes/S-lfs-block-size.md](../spikes/S-lfs-block-size.md).
- **The stock identifies its chips** with a CFI Query (0x98 at word 0x555), then Read Identifier
  (0x90), each ended with Read Array (0xFF), through the slow asynchronous aliases CS4 (CS0's chip)
  and CS6 at 0x90000000 (CS2's), write protection lifted only around the commands; the IDs decide
  the sizes and whether a second chip is mapped at A2000000 (facts 22–25). RAM-boot images do the
  same with these three commands only (fact 26, D38 amended 2026-12-10), and on an AMD die the
  stock's autoselect (fact 36, D38 amended 2026-12-11).
- `/data` is sieffs through NuttX (D67, D68). Neither an `O_TRUNC` rewrite nor `rename()` over
  an existing file is atomic (sieffs, as the phone's firmware, removes the target before it
  renames); the safe update is "write a .tmp, rename it over the file, and take the .tmp when the
  file is missing", which lib/safefile does (D28). "littlefs under NuttX" below is the record of
  `/data` before D68.
- **The stock file system** (the phones' "FFS") keeps to the EL71's program regions by its
  layout: records of up to 512 bytes lie in the first 16 bytes of the slots of an entry's index,
  larger ones in whole 1 KiB regions. Its facts, with where each came from, are in the sieffs
  repository (`third_party/sieffs/doc/stock-ffs.md`), the driver FW89 mounts on `/data` (D67,
  D68), and in a RAM-boot image on the phone's own partitions; `tools/trace-ops.py TRACE LO HI rules` in that repository replays the regions
  over an emulator flash trace. The stock firmware stalls at boot on a block filled to its last
  index slot, and drops files of a volume whose record 0 or records 1, 3 and 4 are not its own
  (stock-ffs.md M1, M2).

Sources:

```sh
E="python3 tools/emu/emu.py"
# stock flash traffic and EBU writes, 7 s (EL71) / 12 s (S75); 25 s without the EBU trace
$E start nor-stock-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" \
    --trace 'FLASH*' --trace-io EBU --trace-time
$E start nor-stock-s75 --device siemens-s75 --flash "$FW89_FULLFLASH_S75" \
    --trace 'FLASH*' --trace-io EBU --trace-time
# FW89's probe, program, erase and lock tests and their diagnostics
python3 tools/emu/haltest.py --board el71 --suite cfi     # likewise s75
# /data acceptance: pre-load, persistence, overhead, RWW proof, power cuts, fw89img verify
python3 test/emu/nor_data.py --board el71 --runs 20       # likewise s75
```

The emulator's chip tables are `/workspace/pmb887x-emu/qemu/hw/block/cfi-flash/parts.c`, its
command handling `intel.c` and `amd.c`. The Spansion part on an S75 (facts 27–36): `--device
siemens-s75+spansion` with `tools/emu/emu.py`, which writes a board file that replaces both flash
peripherals' parts (`flash = { vid = 0x0001, pid = [0x227E, 0x2230, 0x2200] }`); the stock trace
of facts 33 and 34 is `$E start nor-stock-s75a --device siemens-s75+spansion --flash
"$FW89_FULLFLASH_S75" --trace 'FLASH*' --trace-time`, 2 s from power-on. The stock SRAM routines are in the analysed EL71v45 Ghidra program
(`/es89/EL71`).

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | EL71: 0020:8819 (ST M58PR512LE), CFI primary command set 0x0200, PRI v1.4, PRI features 0x7E6. One chip on CS0, A0000000–A3FFFFFF: 256 uniform blocks of 256 KiB; write buffer 1024 bytes (512 words). Four 8 KiB EFA blocks besides. | el71 | FW89 probe (HAL suite `cfi`: `chip 0020:8819 cmdset 0200, 8 partitions of 8192 KiB, buffer 1024 B`); emulator `parts.c`; stock trace (`FLASH` lines) | verified (emulator) |
| 2 | S75 chip 1: 0089:880D at A0000000–A1FFFFFF, command set 0x0001, PRI v1.3, PRI features 0x400003E6. 255 blocks of 128 KiB, then four 32 KiB parameter blocks at A1FE0000 (top boot); write buffer 64 bytes. | s75 | FW89 probe (`chip 0089:880d cmdset 0001, 16 partitions of 2048 KiB, buffer 64 B`); `parts.c` | verified (emulator) |
| 3 | S75 chip 2: 0089:881C at A2000000–A3FFFFFF on CS2 ([ebu-sdram.md](ebu-sdram.md) fact 18, BUSCON2 writable): four 32 KiB parameter blocks at A2000000 (bottom boot), then 255 blocks of 128 KiB; write buffer 64 bytes. PRI features 0xA6: no read-while-write partitions (bit 9) and no protection fields (bit 6). | s75 | FW89 probe at A2000000 (HAL suite `cfi`, "second chip"); `parts.c`; emulator `hw partition` lines (one for this chip) | verified (emulator) |
| 4 | CFI times, typical: EL71 word 64 µs, full buffer 2048 µs, block erase 1024 ms, each at most four times that; S75 (both chips) word 256 µs, buffer 512 µs, block erase 1024 ms. | el71 / s75 | CFI query (FW89 probe diagnostics) | verified (emulator); not measured on hardware (how: "Not established", the `storage: erase timing` line) |
| 5 | The PRI partition-region list follows the PRI's protection fields (present only with feature bit 6), the page-mode byte and the synchronous-mode list, and is present only with feature bit 9. Each region gives its partition count and size; PRI v1.4 regions carry 2 more bytes per region and 6 more per erase-block type than v1.3. FW89 takes one partition per chip when the list doesn't cover the chip. | el71, s75 | emulator `intel.c` PRI encoding; FW89 probe agrees with the emulator's `hw partition` lines on both phones | verified (emulator) |
| 6 | Read-while-write partitions: EL71 eight of 8 MiB (A0000000, A0800000, … A3800000); S75 chip 1 sixteen of 2 MiB; S75 chip 2 one (32 MiB). The emulator keeps a read mode per partition: a partition in status mode reads status while the others read array data. | el71 / s75 | FW89 probe; emulator `--trace 'FLASH*'` lines `<n> hw partition 0x… ... 0x…` (`cfi-flash.c:566`) | verified (emulator) |
| 7 | With the flash maps of [../architecture.md](../architecture.md) section 4 (map version 2): the apps region (A1000000–A17FFFFF) is EL71 partition 2 and S75 chip-1 partitions 8–11; the data region begins at A1800000, the start of EL71 partition 3 and of S75 chip-1 partition 12. The fw region (A0080000–A0F7FFFF), stock and crashlog lie in the partitions below (EL71 0–1, S75 0–7); the data region's tail shares a partition with EEFULL (EL71 partition 7, A3800000–A3FFFFFF; S75 chip 2). Writing the crashlog would busy a partition FW89 runs from. | el71, s75 | `build/<board>/gen/flashmap.json` against fact 6 | verified |
| 8 | The EL71 (0x0200) takes word program 0x41, buffered program 0xE9 and blank check 0xBC; 0x40 and 0xE8 are not declared for it and the emulator rejects them (`cfi_intel_command_is_declared`, `intel.c:524`). The S75 chips (0x0001) take 0x40 and 0xE8. The stock EL71 firmware programs with 0x41 and 0xE9, the S75 with 0xE8. | el71 / s75 | stock traces; `intel.c` | verified (emulator) |
| 9 | The stock firmware clears the WRITE bit (31) of BUSCON4, the asynchronous alias of the flash window, around every command group (which of CS0 and CS4 serves an access when both match is not established, [ebu-sdram.md](ebu-sdram.md) fact 17): EL71 0x80522600 → 0x00522600 → 0x80522600, S75 0x80520600 ↔ 0x00520600. The BUSCON4 writes come from SRAM (PCs 0x8A128 and 0x8A134). | el71, s75 | stock traces (`EBU` writes between `FLASH` command lines); Ghidra `/es89/EL71` FUN_0008a120 | from stock code |
| 10 | CS0 (burst) and CS4 keep WRITE set the rest of the time ([ebu-sdram.md](ebu-sdram.md) facts 17, 19), so a stray store into the flash window doesn't reach the chip. FW89 does the same: `wp_off()`/`wp_on()` around each command group, with IRQ masked. The emulator ignores the bit for flash. | el71, s75 | stock traces; [../emu-gaps/2026-12-06-ebu-flash-write-protect-ignored.md](../emu-gaps/README.md#fixed-upstream) | from stock code |
| 11 | Blocks power up locked. At boot the stock firmware locks every block (0x60, 0x01); before each program or erase it unlocks that block (0x60, 0xD0), afterwards it locks it again. It polls with 0x70 until SR.7 is set, then returns the partition to read array (0xFF). No suspend (0xB0) appears in either trace. | el71, s75 | stock traces; emulator (all blocks locked at reset) | from stock code |
| 12 | Stock buffered programs never cross a write-buffer boundary. The EL71 programs buffers of any word count at any word address, split at 1 KiB boundaries, and programs some words again later (bits only cleared); the S75 programs 32-word buffers. | el71 / s75 | stock traces (`buffered program <n> words` lines) | from stock code |
| 13 | In the emulator a program or erase is finished when the confirming write is done: FW89 measures erase 181 µs, word 262 µs, full buffer 349–376 µs, all driver overhead. Suspend is accepted and ignored. | el71, s75 | HAL suite `cfi` diagnostics; [../emu-gaps/2026-12-06-cfi-flash-instant-operations.md](../emu-gaps/README.md#fixed-upstream) | verified (emulator) |
| 14 | The S75 data region (A1800000–A3F9FFFF) holds both parameter-block groups: A1FE0000–A1FFFFFF and A2000000–A201FFFF each make one 128 KiB data block of four 32 KiB erase blocks. 317 data blocks take 323 physical erases. | s75 | `test/host/flashmap` (`317 data blocks, 323 physical erases`) | verified |
| 15 | Read-while-write proof (`fw89 rww 5`), measured while `/data` was littlefs (before D68; sieffs passes the same step, D67): littlefs rewrites a 16 KiB file with every program and erase holding its partition in status mode for at least 15 ms (longer than the 10 ms tick) with IRQ enabled; the tick interrupt and the code it runs come from the fw partitions. With map version 2 (apps below `/data`): EL71: 115 operations at A1840260–A2FBFFFF (partitions 3–5), 531 ticks for 531 expected, no fault. S75: 39 operations at A1820260–A3E20BFF (chip-1 partition 12 and chip 2), 904 ticks for 904 expected, no fault. (Map version 1, 2026-12-06: the same result in EL71 partition 2 and S75 chip-1 partition 8.) | el71, s75 | `test/emu/nor_data.py` step `rww` in `scripts/check.sh`, 2026-12-07 | verified (emulator) |
| 16 | The EL71's chip divides every block into 1 KiB program regions of 32 segments of 32 bytes, each segment an 'A' half (bytes 0–15) and a 'B' half (16–31). A region whose data is only in A halves is in control mode: it takes any number of further programs, A halves only (a B-half bit fails with SR4+SR9). A region with any B-half data is in object mode: one buffered program starting on the region's first byte, then nothing until the block is erased (SR4+SR8). The PRI's main erase-block record ends in `0A 00 10 00 10 00` (region 2^10 bytes, control-mode valid/invalid sizes 16 bytes), bits per cell 0x12 (MLC). | el71 | ST datasheet M58PR256LE/512LE/001LE (September 2007) sections 4.7, 4.9, 5.1, 5.2, 6.1, 6.2; emulator `parts.c` `flash_0020_8819_pri`; Linux `cfi_cmdset_0001.c` (`ProgRegShift` → `writesize`) | from the datasheet; the emulator doesn't model it ([../emu-gaps/2026-12-07-m18-program-regions.md](../emu-gaps/README.md#fixed-upstream)) |
| 17 | The stock EL71 firmware keeps to fact 16: in 60 s from boot it makes 6,054 programs (2 erases), 5,771 control-mode (A halves only) and 283 first programs of object-mode regions, each starting on its region; none breaks a rule. It programs 1,967 words again (668 with the same value, 1,299 clearing more bits), all in control-mode regions. | el71 | stock trace replayed by `../spikes/S-lfs-block-size.assets/nortrace.py --whole` ([../spikes/S-lfs-block-size.md](../spikes/S-lfs-block-size.md), "The EL71's program regions") | verified (emulator trace of stock code) |
| 18 | FW89's `/data` until D68 (sieffs since, which keeps fact 16) broke fact 16: littlefs with prog_size 16 programs regions that already hold B-half data and puts B-half data into control-mode regions. The spike's scenario has 1,390 such programs, 12 at first boot; a real chip would fail them. With prog_size 1024 (one whole region per program) the host model replays 0. | el71 | [../spikes/S-lfs-block-size.md](../spikes/S-lfs-block-size.md) (`nortrace.py`, `lfsmodel.c`) | replay of the rules on the emulator's trace; not seen on hardware |
| 19 | The S75's chips report PRI v1.3, which has no program regions. The stock S75 firmware programs words again in place: 2,800 words in about 60 s from boot (2,015 clearing more bits, 785 with the same value), 10,676 buffered programs of mostly 64 bytes, 3 erases. | s75 | CFI query (facts 2, 3); stock trace ([../spikes/S-lfs-block-size.md](../spikes/S-lfs-block-size.md), SmartFS) | verified (emulator trace of stock code) |
| 20 | Both stock firmwares hold the same table of supported flash IDs as (vendor, device, index) words: EL71v45 from A12E0C84, S75v40lg1 from A13A4368. Entries: 0089:880C, 880F, 880D, 8810, 887E, 881C, 8819; 0020:880D, 8810, 8819; 0001:227E2218, 227E2230, 227E2223; 00EC:22FC0401, 22FD0401; 0022:8820. 0001:227E:2230 is the Spansion/AMD MirrorBit part (command set 0x0002) that bsp gives the CF75's second variant and the Panasonic 705P. | el71, s75 | both fullflashes (read-only); `bsp/lib/data/board/siemens-cf75.toml`, `panasonic-705p.toml`; emulator `parts.c` `flash_0001_227e_2230_2200` | from stock data |
| 21 | Until 2026-12-11 FW89 couldn't use a command set 0x0002 chip: `read_query` accepted 0x0001 and 0x0200 only, and on an emulated EL71 with the Spansion part `/data` stopped at `data: FAIL probe no CFI flash`; the owner's S75 printed the same. Since then the driver drives it (fact 36). Since 2026-12-16 the [S75 cold boot](s75-flash-boot.md) also configures the two S29WS256N dies for burst reads. RAM boot stays asynchronous. | el71, s75 | FW89 source; emulator test board | verified (emulator) |
| 22 | **The stock's flash identification** is `FUN_a0545784` (EL71v45), run during the EBU set-up at 0.1204 s of the boot. `ebu_setup_from_list` (A0547D88, called at A05457D8) maps three probe windows, all 64 MiB with the slowest timing (BUSCON 0x80520637, BUSAP 0xFFFFFFFF): chip 1 at A0000000 through **CS4** (ADDRSEL4 0xA0000011, CS0 disabled as 0xA0000010), chip 2 at **0x90000000 through CS6** (ADDRSEL6 0x90000011, CS2 disabled), chip 3 at 0x80000000 through CS3. For each chip it gets the chip select (`FUN_0008ac80`), clears that window's BUSCON WRITE bit (`FUN_0008a120`, SRAM PC 0x8A134; BUSCON addresses at SRAM 0x8ADFC), calls the identify routine 0x8A990 (fact 23) and sets WRITE again: calls at A054581C, A0545824, A0545830 (chip 1), A05458B8, A05458C0, A05458CC (chip 2), A05459B8, A05459C0, A05459CC (chip 3). | el71 | Ghidra `/es89/EL71` (headless copy); trace `--trace 'FLASH*' --trace-io EBU` (BUSCON4 0x80520637 → 0x00520637 → 0x80520637 around the commands, LR A0545820/A0545834) | from stock code; verified (emulator trace) |
| 23 | **The identify routine** (SRAM 0x8A990, copied from A12E07F4; the SRAM block of [ebu-sdram.md](ebu-sdram.md) fact 22): first the CFI check (SRAM 0x8A680, flash A12E04E4): **0x98 written at base + 0xAAA** (word 0x555), words 0x10–0x12 (byte offsets 0x20, 0x22, 0x24) compared with 'Q', 'R', 'Y', the primary command set from the low bytes of words 0x13 and 0x14, then **0xFF at base**; without "QRY" it returns 0 and writes no 0xFF. Command set 1, 3 or 0x200: the Intel/ST ID read (SRAM 0x8A910, flash A12E0774): **0x90 at base**, the manufacturer at base + 0 (kept as a byte), the device at base + 2, **0xFF at base**. Command set 2: the AMD ID read (SRAM 0x8A7B4): 0xAA at +0xAAA, 0x55 at +0x554, 0x90 at +0xAAA, the IDs, 0xF0 at base. No answer: index 0x17. The (manufacturer, device) pair is then looked up (SRAM 0x8A710) in fact 20's table (SRAM 0x8AE20 = flash A12E0C84; 16 entries of 12 bytes: index, manufacturer, device). No other command is sent; the routine programs, erases and locks nothing. | el71 | Ghidra `/es89/EL71`, the SRAM block's instructions | from stock code |
| 24 | **Sizes and the second chip, by table index:** chip 1 index 0xB (0089:887E) or 0xE (0020:8819) is 64 MiB; 7 (0089:880D), 0xC (0020:880D), 0x12 and 0x14 are 32 MiB. Chip 2 is mapped at **A2000000** only if it matches chip 1: index 7 or 0xC after 7 or 0xC; 9 (0089:881C) or 0xA (0089:8819) after 7; 0x12 or 0x13 (64 MiB) after 0x12; 0x14 after 0x14. Chip 3 (index 9) goes to A4000000 after chip 2 index 7, 9 or 0xA. | el71 | Ghidra `/es89/EL71` A0545834–A0545A00 | from stock code |
| 25 | **The same routines in the other firmwares**, byte for byte (the CFI check and the Intel ID read, and the whole 16-entry table): S75v40 CFI check A13A3BC4, ID read A13A3E54, table A13A4368 (copied to SRAM 0x8E000 on the S75; caller A022E234/A022E248 for chip 1, A022E2D4/A022E2E8 for chip 2); S68v52 A107C970, A107CC00, table A107D110 (caller A01F830C); the owner's S68 v31 A10793C4, A1079654, table A1079B64. In the emulator the stock sends one CFI Query and one Read Identifier per chip: EL71 and S68 0020:8819 on CS0; S75 0089:880D on CS0, then 0089:881C through CS6 at 0x90000000; nothing answers at 0x90000000 on the EL71 and S68. | el71, s75, s68 | the fullflashes (read-only; the v31 one a copy); stock traces at 0.12034–0.12040 s | from stock code; verified (emulator trace) |
| 26 | **FW89's RAM-boot ID probe** (D38 amended 2026-12-10; `hal/src/boot/flash_id.S`, called from `hal_boot_ebu_ram()` before anything reads the flash) follows facts 22 and 23 with the Intel/ST commands only: CS0's die through CS4 at A0000000 (CS0 disabled meanwhile) and CS2's through CS6 at 0x90000000, each window 64 MiB, BUSCON 0x80520637, BUSAP 0xFFFFFFFF, WRITE cleared only around the commands, IRQ and FIQ masked, from SRAM. Per die: 0x98 at base + 0xAAA; words 0x10–0x14 and **0x27 (the device size, log2 bytes)** read; 0xFF at base (also without "QRY", unlike the stock); then, for command set 1, 3 or 0x200 only, 0x90 at base, words 0 and 1 read, 0xFF at base. Both windows are cleared again afterwards. The emulator answers both modes (CFI word 0x27 = 0x1A on the EL71/S68 part, 0x19 on the S75's). | el71, s75, s68 | FW89 source; emulator runs (`test/emu/ramboot_test.py`, flash trace) | verified (emulator) |
| 27 | **The S29WS256N** (0001:227E:2230:2200; autoselect words 0x00, 0x01, 0x0E, 0x0F), 32 MiB per die: CFI command set 0x0002 at 0x13, PRI at 0x40 ("PRI", v1.4), size 2^0x19; erase regions 4 × 32 KiB, 254 × 128 KiB (0x2D–0x34: 0x0003/0x0080, 0x00FD/0x0200), 4 × 32 KiB; write buffer 2^6 = 64 bytes (32 words). CFI times, typical: word 2^6 = 64 µs, buffer 2^9 = 512 µs, sector erase 2^10 = 1024 ms; at most 16, 16 and 8 times that (0x23–0x25 = 4, 4, 3). The CFI query is 0x98 at word 0x555 (note 15: 0x55 is not enough on the WS256N). The owner's S75 has two such dies (CS0, CS2). | s75 (owner's) | Spansion S29WS256N/S29WS128N datasheet, Document 002-01825 Rev. *B ([digikey copy](https://mm.digikey.com/Volume0/opasdata/d220001/medias/docus/924/S29WS128N_256N_RevB_1-8-16.pdf)), tables "CFI Query Identification String", "Device Geometry Definition", "Primary Vendor-Specific Extended Query", note 15; the owner's `flash id:` (command set 0002, 32 MiB × 2); emulator `parts.c` `flash_0001_227e_2230_2200` | from the datasheet; verified (emulator) |
| 28 | **Banks:** sixteen banks of 2 MiB per die (PRI 0x57 = 0x10 = CFI 57h; 0x58–0x67 the sectors per bank: 0x13, fourteen 0x10, 0x13), banks 0 and 15 each four 32 KiB and fifteen 128 KiB sectors. A program or erase busies its bank only: the other banks read array data meanwhile (simultaneous read/write). Autoselect, CFI and the status reads are per bank too: autoselect needs the bank address (note 8), and a bank left in autoselect reads IDs while the others read array data. | s75 (owner's) | Spansion S29WS256N/S29WS128N datasheet, Document 002-01825 Rev. *B ([digikey copy](https://mm.digikey.com/Volume0/opasdata/d220001/medias/docus/924/S29WS128N_256N_RevB_1-8-16.pdf)), "Bank Organization" (CFI 57h–67h), "Simultaneous Read/Write", command table notes 4 and 8; emulator `--trace 'FLASH*'` `hw partition` lines (16 per die) | from the datasheet; verified (emulator) |
| 29 | **Commands** (16-bit cycles; unlock = 0xAA at word 0x555, 0x55 at word 0x2AA; only the low address bits of those cycles are decoded, note 4, so any sector's address + 0xAAA and + 0x554 serves): Reset 0xF0 (any address); Autoselect unlock, 0x90 at the bank's word 0x555, then (SA)+0x02 = sector protected (0x0001) and (BA)+0x03 the indicator bits; CFI Query 0x98; word program unlock, 0xA0 at word 0x555, the word; write-buffer program unlock, 0x25 at the sector address, the word count − 1 at the sector address, the words (one 32-word page, never crossing it), 0x29 at the sector address; sector erase unlock, 0x80, unlock, 0x30 at the sector. Besides: unlock bypass (0x20), chip erase (0x10), erase and program suspend (0xB0) and resume (0x30), Secured Silicon sector entry (0x88), lock register (0x40), password (0x60), PPB (0xC0), PPB lock (0x50), DYB (0xE0) and configuration register (0xD0/0xC6) command sets. | s75 (owner's) | Spansion S29WS256N/S29WS128N datasheet, Document 002-01825 Rev. *B ([digikey copy](https://mm.digikey.com/Volume0/opasdata/d220001/medias/docus/924/S29WS128N_256N_RevB_1-8-16.pdf)), "Command Definitions" table and its notes 4, 7, 8; emulator `amd.c` | from the datasheet |
| 30 | **Status while busy** (reads in the busy bank): DQ7 the complement of the programmed bit (0 while erasing), DQ6 toggles on every read, DQ5 set when the operation exceeded its time (then Reset 0xF0 is needed), DQ1 set on a write-buffer abort (a wrong count, an address outside the page, no 0x29; then only the abort reset unlock + 0xF0 is accepted), DQ2 toggles in the erasing sector. A program or erase of a protected sector does nothing: the chip returns to reading array data after a few microseconds. | s75 (owner's) | Spansion S29WS256N/S29WS128N datasheet, Document 002-01825 Rev. *B ([digikey copy](https://mm.digikey.com/Volume0/opasdata/d220001/medias/docus/924/S29WS128N_256N_RevB_1-8-16.pdf)), "Write Operation Status" (DQ7, DQ6, DQ5, DQ1, DQ2), "Write Buffer Programming", "Advanced Sector Protection"; emulator `amd.c` | from the datasheet; verified (emulator) |
| 31 | **The S75's regions against the banks** (die 0 at A0000000, die 1 at A2000000): EELITE A0040000–A005FFFF in die 0 bank 0; the firmware A0080000–A0F7FFFF and stock A0F80000–A0FBFFFF in banks 0–7, the MIDI bank (A042EC68 in the emulator runs) in bank 2; FFS_0 A1C00000–A37BFFFF in die 0 banks 14–15 and die 1 banks 0–11, FFS_1 A37C0000–A39BFFFF die 1 banks 11–12, FFS_2 A39C0000–A3F7FFFF banks 12–15. No volume shares a bank with what FW89 reads while it runs, as with the Intel chips (fact 7); FFS_0 holds both 32 KiB groups (A1FE0000, A2000000), 228 sectors for 222 blocks. | s75 (owner's) | fact 28 against `boards/s75.toml`; `test/host/flashmap` `test_cfi_amd` (`test_banks`); emulator RAM boot (no `shares a flash partition` line) | verified (host model, emulator) |
| 32 | **Protection:** each sector has a DYB (volatile, set and cleared by the DYB command set, 0xE0) and a PPB (non-volatile, programmed by 0xC0, erased all at once); a sector is protected when either is set. The PPB lock bit (volatile, set by software, cleared only at power-up or reset) freezes the PPBs. The lock register (one-time programmable) chooses persistent or password protection mode and locks the customer Secured Silicon sector. PPBs ship erased (unprotected). The DYBs' state at power-up is an **ordering option** (all unprotected, or all protected), which the lock register's DYB lock boot bit and the indicator bit DQ1 at (BA)+0x03 (1 = unprotected at power-up) show. | s75 (owner's) | Spansion S29WS256N/S29WS128N datasheet, Document 002-01825 Rev. *B ([digikey copy](https://mm.digikey.com/Volume0/opasdata/d220001/medias/docus/924/S29WS128N_256N_RevB_1-8-16.pdf)), "Advanced Sector Protection", "Lock Register", "Persistent Protection Bits", "Dynamic Protection Bits", "Ordering Information" | from the datasheet |
| 33 | **The stock's programs and erases** on the Spansion part (S75 v47 in the emulator, 2 s from power-on): only write-buffer programs of whole 64-byte pages (4,292) and sector erases (1); no word program (0xA0), no suspend, no unlock bypass, no chip erase. The EL71v45 code that does it (the same table of IDs as the S75, fact 20): the AMD ID read FUN_a12e0618 (SRAM 0x8A7B4; base = address & ~0xFFF, unlock at base + 0xAAA and + 0x554, 0x90 at + 0xAAA, the manufacturer as a byte, device words 0x01 and 0x0E, or 0x01 and 0x03 for vendor 0xEC, then 0xF0 at base); the write-buffer program at A12F3C68: the unlock helper FUN_a12f2460 masks the address with a RAM word (0x83C90) and writes 0xAA at + 0xAAA and 0x55 at + 0x554 of the result, then 0x25 and the count − 1 at the program address, the words, 0x29 at the masked base; the poll FUN_a12f3b2c on DQ6, after DQ5 0xF0 at the address (result 2), after a write-buffer abort the unlock helper and 0xF0 at base + 0xAAA (result 4). FUN_a12f3b90 writes 0xB0 (erase suspend) but isn't called in the trace. An older AMD 0x60-0x60-0x60 protect sequence (A12F2A4C, A12F3884) isn't used on the WS-N. | s75, el71 code | emulator trace (`write to buffer at page`, `erase sector` lines; `--device siemens-s75+spansion`); Ghidra `/es89/EL71` | from stock code; verified (emulator trace) |
| 34 | **The stock's protection at every start** (same trace): at 0.1203 s per die CFI query, autoselect, and the configuration register 0x1FCB (synchronous burst set-up); at 0.1886 s DYB-protects all 524 sectors of both dies; at 0.1903 s (die 0) and 0.1920 s (die 1) programs the lock register to 0xFFFC (persistent protection mode and the customer Secured Silicon sector locked; bits only cleared, so the same value again changes nothing) and sets the PPB lock bit; from 0.1959 s to 1.78 s DYB-unprotects 297 sectors: EELITE A0040000–A005FFFF and A1C00000–A3F7FFFF and A3FA0000–A3FFFFFF (EEFULL, spare), so every S75 `[[stock_ffs]]` sector is unprotected once the stock has run. 136 Secured Silicon entries on die 0 (reads). No PPB is programmed. The DYBs are lost at power-off (fact 32). | s75 | emulator trace (`configuration register`, `DYB … protected/unprotected`, `lock register`, `PPB lock bit set`, `SecSi sector mode` lines) | verified (emulator trace of stock code) |
| 35 | **FW89 after a power-off:** a RAM boot runs without the stock's start, so the sectors are as the part's ordering option leaves them (fact 32); the PPBs are as the stock left them (it programs none, fact 34). With the DYB-unprotected option the FFS is writable; with the other every sector starts protected. The owner's a6dabccb boot showed protected counts 228/16/46, consistent with this option. The emulator profile `siemens-s75+spansion-dyb` starts protected. See [sector handler](s75-flash-boot.md). | s75 (owner's) | facts 32, 34; emulator `amd.c` | from the datasheet; verified (emulator) |
| 36 | **FW89's AMD path** (D38 amended 2026-12-11): `flash_id.S` reads an AMD die's ID by autoselect as fact 33's routine (unlock, 0x90, words 0x00, 0x01, 0x0E, 0xF0 at base); `hal_cfi_probe` queries with 0x98 at word 0x555 first (no 0xFF before it: an AMD chip ignores 0xFF outside its query and autoselect modes), reads the geometry and the banks (fact 28), reads the ID by autoselect and resets with 0xF0. `hal/src/cfi/cfi_amd.c` programs with fact 33's write-buffer sequence (the unlock cycles at the sector's own address + 0xAAA/+ 0x554, the confirm at the sector) split at the 64-byte pages, or the word program, erases with the sector erase, waits on the DQ6 toggle (1 ms sleeps after 2 ms for erases), and on DQ5 resets with 0xF0, on a write-buffer abort with the abort reset; it reads programs back and checks erased sectors blank, so a protected sector shows as `HAL_CFI_ERR_VERIFY`. At stock mount only, flashmap_prepare_stock checks protection and requests a verified DYB clear for protected S75 FFS sectors. Remaining protection keeps a volume read-only. The driver never changes PPB, lock register or PPB lock. The emulator RAM boot with `--device siemens-s75+spansion` writes and reads back `/data` (`flash id: cs0 0001:227e:2230 cfi 0002 32 MiB, cs2 0001:227e:2230 cfi 0002 32 MiB`), every program and erase inside the stock FFS volumes and no protection command in its trace. The emulator's AMD part, unlike its Intel/ST ones (fact 13), takes the typical times of fact 27: 512 µs a buffer program, 1.024 s an erase. | s75 (owner's) | FW89 source; `test/host/flashmap` `test_cfi_amd`; `test/emu/ramboot_test.py --device siemens-s75+spansion` | verified (host model, emulator) |
| 37 | **The stock E71v45 changes programmed data in place with single-word programs.** In 40 s from power-on on the tester's E71 backup (emulator): 56 single-word programs (0x41), 50 of them into a 16-byte A half that already held data (FIT state words, e.g. `FFFC` at 03F77500 and `FFFF` at 03F77502); 18 buffered programs (0xE9), the 10 that overlap programmed A halves only rewriting areas programmed in the same session. FW89 since 2026-12-14 programs the changed words of any range that already holds data one word at a time (`hal_cfi_program`), and logs the phase, the last status register and the time of a failed program. | e71 | `emu.py start --device siemens-e71 --trace 'FLASH*' --trace-time`, replayed against the backup | from stock code (trace) |
| 38 | **Blank check** (command set 0x0200): 0xBC then 0xD0 at any address of a main block; the bank reads status until SR7; SR5 set means the block is not blank (SR4 and SR5 both: a wrong confirm, the command aborted; SR3: VPP). "The Blank Check command checks whether a main array block has been completely erased. Only one block at a time can be checked." It can't be suspended, nor run during a suspend, and no dual operation runs meanwhile. Typical time 3.2 ms (no maximum given). On a cut erase: "The block erase operation aborts if Reset, RP, goes to VIL. As data integrity cannot be guaranteed when the block erase operation is aborted, the block must be erased again." Intel's P30 datasheet says of the same command "especially useful in the case of erase operation interrupted by a power loss event". The emulator takes 0xBC on every 0x0200 part (0020:8819, 0089:887E) and refuses it on 0x0001 parts; its check is "every byte FF", at once (`intel.c` `cfi_intel_blank_check`, `cfi_intel_command_is_declared`). The stocks never send it: 25 s of the EL71v45 and S75v40 starts trace 2 and 3 erases (reclaims of used blocks) and no blank check; their FFS format erases every block it formats (sieffs doc/stock-ffs.md M1). The AMD S29WS256N (fact 29) and the Intel 0x0001 parts have no such command. | el71, e71, s68 (0x0200 dies) | M58PR256LE/512LE/001LE datasheet Rev 2 (September 2007): section 4.17 p. 32, Table 8 p. 38, section 4.6 p. 24, Table 23 p. 66 ([copy](https://static.datasheets.com/doc/2291283-micron-m58pr512le96zb5-ds.pdf)); Micron P30 datasheet (PC28F512P30EFA, page 29); emulator `qemu/hw/block/cfi-flash/intel.c`; stock traces (emulator, `--trace 'FLASH*'`, 2026-12-19) | from the datasheet; verified (emulator) |

## How FW89 writes

`hal/src/cfi/` is `.ramfunc` and built with `-mlong-calls`: `cfi.c` the probe, geometry and the
Intel/ST command sets, `cfi_amd.c` the AMD command set (fact 36), `cfi_bus.c` the one store,
`hal_cfi_put()`, which lifts the window's write protection for it. Each command sequence runs with
IRQ masked; waiting for SR.7 (Intel/ST) or for DQ6 to stop toggling (AMD) runs with IRQ enabled,
from SRAM, and after 2 ms sleeps between polls. `hal_cfi_program()` splits at write-buffer
boundaries (fact 12), uses 0x41/0xE9, 0x40/0xE8 or AMD's 0x25/0x29 by command set (facts 8, 33) and
reads the data back. `platform/flashmap` hands out only the data region, splits operations at physical
erase blocks (fact 14), unlocks each block for its operation only (fact 11), and panics on any
address outside the data region. `os/nuttx/boards/pmb887x/src/fw89_data.c` is the MTD device
(`/dev/data`) and mounts `/data`.

Before it mounts, `flashmap_identify()` names what the data region holds. It finds the three stock
volumes when every block that carries a label carries its volume's, valid (`F0`) or being
reclaimed (`C0`, a reclaim a cut of power stopped), and each volume has at least one such block.
It finds FW89's own disk when every labelled block of the region has `FFS_0` (or the legacy `FFS`)
that way, and for `FFS_0` at least one of them lies outside the stock FFS_0 volume (a stock FFS_0
whose FFS_1 and FFS_2 are blank is not a cut FW89 format). It finds an erased region when every
byte is FF. Anything else is UNKNOWN: nothing is mounted or written, and the log says which block
broke which rule (`data: not stock: … at 0x… (FFS_0): "…" state …`, among them `another label`,
`unfinished header of another label` and `no block with its label`) and how far the other layouts
got.

The other blocks may be on their way to the label, any number of them (*owner, 2026-12-18*): a
blank header, a header a cut format stopped (every bit of the label still set, state neither `F0`
nor `C0`), or what a power cut inside an erase leaves: no header and single 0 bits in the body (a
field dump of an S75, 2026-12-18: one FFS_0 block, 1299 such bytes up to +0x12BFC, valid
neighbours). The stock keeps such blocks; sieffs's scan marks each for formatting and the mount
erases and formats them all as the firmware does (`st_scan()`, `st_repair_blocks()`), so a format
of a volume that a cut stopped is finished by the next mount. sieffs needs no particular block to
mount: a volume whose root record was in a lost block mounts read only (sieffs_api.c, F5), so
nothing writes over what is left.

A volume with no root and no record at all (every block erased, formatted and empty, or on its
way, the format a cut stopped before the root) is not a volume yet: sieffs mounts it empty and read
only, and only a mount with `format` formats it. FW89 never asks for that on its own for a stock
volume; it asks the user once a boot (D125).

At switch-off and restart, `power.c` calls `flashmap_freeze()` before the PMIC: it waits for the
erase or program under way (at most 5 s) and refuses every later one. The log says
`power: flash writes stopped (waited N ms)`.

### Skipping erased blocks

A 256 KiB erase takes about a second (fact 4; the emulator models it), so a format of the EL71's
157 blocks took over two minutes, though a first start finds every block erased already. Reading
a block takes milliseconds, but a block that reads all FF isn't necessarily erased: an erase that
power stopped late can leave cells that read as ones and fail later, and the datasheet asks for
another erase then (fact 38). The rule (sieffs `erased_to_completion()`, D134):

- **Skipped:** a block that reads all FF *and* whose erase is known to have completed, because
  the chip's blank check passes it (fact 38: `hal_cfi_blank_check`, `flashmap_blank_check`, the
  MTD's `SIEFFS_MTDIOC_BLANKCHECK` in `fw89_data.c`), or because FW89 erased it to completion
  itself just before, in the same power-on (sieffs `trustblank`).
- **Erased:** every other block, as the stock's format does: one with any byte not FF, one the
  blank check fails, and every block of a chip without the check (the S75's Intel 0x0001 pair,
  the Spansion dies, the S66's 880D) unless FW89 erased it just before.

Where it applies: the format of an erased /data at a first start, Settings → Storage → Erase
drives (`reset()`: a block that reads FF and passes the blank check is neither erased nor timed,
`erased=` counts the others), the format of a drive whose format a cut stopped (D125), and the
mount's repair of erased blocks. The S66's Erase drives erases every sector of its disk (its chip
has no blank check: it no longer skips sectors that only read blank) and then formats with
`trustblank`, so each sector is erased once. On the EL71 in the emulator a first start formats in
2.4 s instead of 130 s and reaches `fw89_main: ui` at 5.9 s instead of 134 s; the S75 still erases
its 381 blocks (about 320 s). The bytes written are the same either way (sieffs's test; the
emulator: the EL71's data region after both formats differs only in the root's time stamp).

## littlefs under NuttX

*History: `/data` was littlefs until D68 replaced it with sieffs, the phones' own file system.
The patch, `tools/mklfs` and the parameters below are gone; the measurements stay as the record
of why. The safe-update findings still hold for sieffs (`services/init/src/data_test.c`).*

**Parameters** (`configs/common/data.defconfig`, `fw89_data.c`; `tools/mklfs` uses the same and
its host test compares them):

| Parameter | Value | Why |
|---|---|---|
| block_size | the board's data block: EL71 256 KiB, S75 128 KiB | littlefs needs block = erase unit |
| block_count | EL71 157, S75 317 (map version 2, after the 8 MiB apps region) | |
| read_size, prog_size | 16 B (MTD block size 16, factors 1) | the CPU reads any width; programs go through the write buffer in any word count (fact 12), so small units cost nothing and keep commits small. **Wrong for the EL71**: its program regions (fact 16) need prog_size 1024 (fact 18) |
| cache_size | 1 KiB (factor 64) | the EL71's write buffer: a full cache is one buffered program; per open file plus two for the mount |
| lookahead_size | 64 B | 512 blocks, more than either phone has: one allocation scan sees the whole region |
| block_cycles | 200 (NuttX default) | |
| name_max, file_max, attr_max | 32, 2147483647, 1022 (NuttX defaults) | must match the superblock mklfs writes |
| inline files | on (littlefs default): files up to min(cache, attr_max, block/8) = 1022 bytes live in the directory's metadata | a settings file rewrite then erases nothing most of the time (below) |
| metadata_max | 16 KiB, through FW89's NuttX patch `os/nuttx/patches/0001-littlefs-metadata-max.patch` (`CONFIG_FS_LITTLEFS_METADATA_MAX`; stock `littlefs_bind` has no option for it) | see below |

Heap: about 3 KiB per mount (read and program caches, lookahead) and 1 KiB per open file.

**Overhead** (`test/emu/nor_data.py` step `overhead`, each on a fresh format; `fw89 fs df`):

| Contents | EL71 (256 KiB blocks) | S75 (128 KiB blocks) |
|---|---|---|
| empty file system | 2 blocks (512 KiB) | 2 blocks (256 KiB) |
| 100 files of 64 bytes | 4 blocks (1 MiB) | 4 blocks (512 KiB) |
| one file of 1 MiB | 7 blocks (1.75 MiB) | 11 blocks (1.375 MiB) |

The root's metadata pair (with the superblock) is the floor. `fs fill` puts the 100 files in a new
directory, `/data/s`, whose metadata pair is the other two blocks: the files are inline in it. A file outside the metadata takes whole blocks plus
littlefs's CTZ skip-list pointers, so a 1 MiB file takes 4 + 1 blocks on the EL71 and 8 + 1 on
the S75.

**Atomic updates.** Bare littlefs commits a rewrite only at close or sync, and `lfs_rename()`
replaces an existing target in one commit. NuttX changes both:

- `littlefs_open()` syncs right after opening with `O_TRUNC` ("In case of O_TRUNC, sync to commit
  the truncation", `third_party/nuttx/fs/littlefs/lfs_vfs.c:660-678`), so the truncation is
  committed before any data is written. In the power-cut test a cut during an in-place rewrite
  left a stress file empty (S75, cut 18 of 20, seed 374222611, before the test switched to
  renames).
- `rename()` unlinks an existing target in a commit of its own before it calls littlefs's rename
  (`third_party/nuttx/fs/vfs/fs_rename.c:480-492`). With "write a .tmp, rename it over the file"
  a cut between the two leaves no file and the complete new version in the .tmp: 10 of 20 cuts on
  the EL71 and 8 of 20 on the S75 landed there.

So files on `/data` are updated by writing `<name>.tmp`, closing it and renaming it over
`<name>`, and a reader that finds `<name>` missing takes a valid `<name>.tmp` (and completes the
rename). The .tmp must be checkable (a header and size or a checksum), because a .tmp without
its target can also be a first write that was cut. lib/safefile does both halves (T3.1b, D28);
lib/settings, mediad's cache files and `fw89 fs stress`/`verify`
(`services/init/src/data_test.c`) use it.

**Power cuts** (`test/emu/nor_data.py --runs 20`, 2026-12-06): eight files of 16–3015 bytes are
rewritten round-robin as above; the VM is stopped at a random moment 0.3–4 s in, and the next boot
checks every file. Both phones: 20 of 20 cuts with every file at its last completed version or at
the one in flight, no format, no damaged file; the in-flight file kept its new version 10 times
(EL71, all from the .tmp) and 8 times (S75, all from the .tmp). Because emulated operations are
instant, cuts fall between flash operations, never inside one (fact 13).

With lib/safefile and a lib/settings file (T3.1b, 2026-12-06, metadata_max 16 KiB): `fs stress`
also saves each version in the namespace `/data/fw89var/test/stress/settings` after its file. Both phones: 20
of 20 cuts with every file and the settings at their last completed version or the one in flight,
never the settings' defaults, no format, no damaged file. In-flight file new/old: EL71 15/5 (4
only as a .tmp), S75 14/6 (3); settings new/old: EL71 6/14 (5 taken from their .tmp), S75 6/14
(4). On the host, `test/host/lib/cut.h` cuts every step of an update instead (development.md,
"Host tests").

**metadata_max.** littlefs appends commits to a metadata block until it is full and only then
compacts it; with `metadata_max` unset that is the whole 256 or 128 KiB block, and every lookup
and commit rereads the log. `doc/hw/nor-flash.assets/lfsbench.c` measures the cost per update on a
RAM device with `/data`'s parameters, 4000 updates of 8 files, last 1000 (bytes read per update
on average, the most for one update, block erases per 1000 updates):

| Updates | Block | metadata_max unset | 16 KiB | 8 KiB |
|---|---|---|---|---|
| NuttX .tmp + rename, files ≤ 3 KiB | 256 KiB | 953 KB, most 3.5 MB, 667 erases | 82 KB, most 430 KB, 699 | 52 KB, most 212 KB, 741 |
| same | 128 KiB | 495 KB, most 3.3 MB, 669 | 82 KB, most 430 KB, 699 | 52 KB, most 212 KB, 741 |
| NuttX .tmp + rename, files ≤ 915 B (inline) | 256 KiB | 785 KB, most 4.0 MB, 4 | 72 KB, most 249 KB, 86 | 65 KB, most 169 KB, 216 |
| same | 128 KiB | 396 KB, most 2.0 MB, 9 | 72 KB, most 249 KB, 86 | 65 KB, most 169 KB, 216 |
| bare littlefs in place, files ≤ 3 KiB | 256 KiB | 158 KB, most 1.9 MB, 666 | 15 KB, most 130 KB, 678 | |

(Every file over 1022 bytes takes a fresh block per update, hence the ~670 erases per 1000 in
the first rows whatever `metadata_max` is.) With 16 KiB, updates read about ten times less, and
inline (settings-sized) files cost one erase per ~12 updates instead of almost none: at about 1 s
per erase on hardware (fact 4) that is the better balance than 8 KiB's one per ~5. FW89 sets it
through a build-time NuttX patch (D28; `os/nuttx/patches/0001-littlefs-metadata-max.patch`,
`CONFIG_FS_LITTLEFS_METADATA_MAX=16384` in `configs/common/data.defconfig`).

In the emulator (`test/emu/nor_data.py --only rate`: `fw89 fs rate 60 8`, the stress pattern
through lib/safefile on a fresh format, updates per second in 5 s windows of phone time,
2026-12-06), identically on both phones:

| | first 5 s | 5–10 s | 25–30 s | last 5 s | updates in 60 s |
|---|---|---|---|---|---|
| metadata_max unset (stock NuttX) | 9.8 | 4.2 | 2.2 | 1.4 | 171 |
| 16 KiB (patched) | 13 | 13.2 | 12.2 | 11.4 | 726 |

Emulated flash operations are instant (fact 13), so these figures measure reading and CPU time
only; on hardware every erase adds about a second.

## Not established

- Whether a real EL71 refuses the programs fact 18 counts (a RAM-booted test that programs one
  region twice in a spare data block and reads SR would show it).
- Which flash the owner's EL71 and S68 have (the S75 has the Spansion part of fact 20: command set
  0002, 32 MiB × 2, 2026-12-11; its full ID comes with the next RAM boot); FW89's RAM boot prints
  it (`flash id:` after the banner, fact 26), as does the bsp's `examples/flash_info`.
- The exact DYB power-up option. Autoselect reports combined DYB/PPB protection.
- Whether the owner's dies' PPBs are all erased (fact 32; the stock programs none, fact 34).
- Program, erase and suspend timing on hardware, and whether erase suspend works with FW89's
  driver (the emulator can't show it, fact 13). **Measuring fact 4's block erase:** Settings →
  Storage → Erase drives (D96) ends with one serial line,
  `storage: erase timing blocks=<n> erased=<n> kib=<k> erase_ms=<ms> avg_ms=<ms> min_ms=<ms> max_ms=<ms> format_ms=<ms> check_ms=<ms> delay_ms=<ms> result=<0|-errno>`
  (`os/nuttx/boards/pmb887x/src/fw89_storage_progress.c`): every block of the data region
  erased one at a time through `hal_cfi_erase` (unlock, erase, status poll, lock, as FW89 always
  erases), each timed on the monotonic clock (10 ms tick) with the driver's overhead included.
  `erased` counts the blocks actually erased (a block the chip's blank check finds erased isn't,
  and isn't timed: "Skipping erased blocks"); `delay_ms` must be 0 (the debug console's `fw89 erase-delay` adds it to every block).
  In the emulator: `blocks=157 erased=157 kib=256 erase_ms=20410 avg_ms=130 min_ms=130
  max_ms=130 … delay_ms=120` on the EL71, i.e. ~10 ms a block without the delay (fact 13).
- Whether a write through a window with WRITE set is really dropped on hardware (fact 10).
- Whether the S75's chip 2 really has no read-while-write partitions or the emulator's PRI just
  doesn't declare them (fact 3). FW89 never runs code from chip 2, so it doesn't matter yet.
