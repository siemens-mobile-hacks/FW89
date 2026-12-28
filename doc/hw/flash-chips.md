# Flash chips of the stocks

Which NOR dies the stock firmwares accept, with which timings, and which of them FW89 drives.

## Summary
Every stock looks its probed NOR dies up in a fixed table and runs only with a die or die pair from
it, at timings chosen by the dies, not by the phone. FW89 starts on any die layout the phone's
flash map has (one 64 MiB die, or two of 32 MiB, on the SGOLD2; one 32 MiB die, or two, on the
SGOLD) whose dies its NOR driver programs (CFI command sets 0001, 0200 and 0002): every chip of
every supported stock's table that fits, and other compatible ones fitted to the phone. It runs
the dies the stocks time alike with those timings and every other one on the slowest asynchronous
timing ([D84](../decisions.md)). How the stock identifies a die: [nor-flash.md](nor-flash.md)
facts 22-26; the S75's: [s75-flash-boot.md](s75-flash-boot.md); the SGOLD layouts:
[sgold-flash.md](sgold-flash.md). `tools/re/stock_flash.py` reads the table from a fullflash and
checks the board data against it.

## Facts
| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **The table** is a run of 12-byte records (type u32, vendor u32, device u32, little-endian). A device word above 0xFFFF holds the second ID word in its low half (AMD autoselect word 0x0E, Samsung's extended ID). The identification compares the probed IDs with each record (nor-flash.md fact 23) and keeps the type; sizes and pairing follow the type (nor-flash.md fact 24). | all | `tools/re/stock_flash.py` over the dumps | from stock code |
| 2 | **SGOLD2, 16 records**, the same in every SGOLD2 stock: types 05 0089:880C, 06 0089:880F, 07 0089:880D, 08 0089:8810, 0B 0089:887E, 09 0089:881C, 0A 0089:8819, 0C 0020:880D, 0D 0020:8810, 0E 0020:8819, 10 0001:227E:2218, 12 0001:227E:2230, 13 0001:227E:2223, 14 00EC:22FC:0401, 15 00EC:22FD:0401, 16 0022:8820. At EL71v45 A12E0C80, E71v45 A12D4880, S75v52 A13A8404, S68v52 A107D10C (nor-flash.md facts 20, 25 for S75v40 and S68v31). | el71, e71, s75, s68 | `tools/re/stock_flash.py` | from stock code |
| 3 | **SGOLD layout A, 11 records**: 01 0089:8862, 02 0089:8864, 03 0089:8866, 04 0089:880B, 05 0089:880C, 06 0089:880F, 07 0089:880D, 08 0089:881C, 09 0001:227E:2204, 0A 0001:227E:2218, 0C 0001:227E:2230. At S66v34 and the owner's S66 A08392C8, S65v58 A08393B4, CX65v50, CX70v56 and M65v58 A08391B4, SK65v50 A021BAE8. **Layout B, 8 records**: 05 0089:880C, 06 0089:880F, 07 0089:880D, 08 0089:881C, 0A 0001:227E:2218, 0C 0001:227E:2230, 0D 00EC:22FC:0400, 0E 00EC:22FD:0400. At C75v24 and ME75v22 A021C2B8, CX75v25 and M75v25 A021C4B8. | s66, s65, cx65, cx70, m65, sk65; c75, me75, cx75, m75 | `tools/re/stock_flash.py` | from stock code |
| 4 | **The chips' command sets and sizes** where a source gives them: 0089:880D, 881C and 8819 command set 0001 (Intel extended), 32 MiB; 0089:887E and 0020:8819 command set 0200 (Intel performance), 64 MiB; 0001:227E:2230 command set 0002 (AMD), 32 MiB per die; 0089:8862 command set 0003 (Intel W18 family), 4 MiB. The others of the tables have no source in reach (no datasheet, no emulator part); nor-flash.md fact 24 gives 32 MiB for types 0C, 12, 14 and 64 MiB for 13 from the stock's size code. | all | pmb887x-emu `qemu/hw/block/cfi-flash/parts.c` lines 93-174; nor-flash.md fact 24 | verified (emulator) for the parts, from stock code for the sizes |
| 5 | **One 64 MiB die (0020:8819 or 0089:887E)**: every SGOLD2 stock writes the same sequence; the burst timing is the firmware's own, not the board's. EL71v45 and E71v45: AS0 A0000011, BUSCON0 A2520E00, BUSAP0 8CE11222, BFCON 4D03, RCR 5003; S68v52: BUSAP0 8D221222, BFCON 4D43, RCR 2803; CS4 A0000011 / 80522600 / 44D15211 on all. The EL71 stock on the S68 writes the EL71's values and the S68 stock on the EL71 the S68's. The S75v52 stock with one 64 MiB die stops at 0.13 s (it has no layout for it). | el71, e71, s68 (s75 none) | emulator, `tools/emu/emu.py start --device siemens-<p>+flash-…` with each stock, `--trace FLASH*,EBU`, 3 s | verified (emulator) |
| 6 | **880D + 881C, 880D + 0089:8819** (the Intel pair): AS0 A0000021, BUSCON0 A2520E00, BUSAP0 89221222; AS2 A2000021, BUSCON2 00522601, BUSAP2 48D05211 (asynchronous); BFCON 4F43, RCR 20C3 once (CS0); CS4 A0000021 / 80520600 / 45F15222, CS6 A2000020 / 80520637 / FFFFFFFF. The same on EL71v45, E71v45, S68v52, S75v52. | el71, e71, s75, s68 | as fact 5 | verified (emulator) |
| 7 | **880D + 880D**: as fact 6 on CS0, and CS2 in burst too: BUSCON2 A2520E00, BUSAP2 89221222, RCR 20C3 written a second time through CS2's window; CS6 A2000021 / 80520600 (EL71/E71: 00520600) / 45F15222. | el71, e71, s75, s68 | as fact 5 | verified (emulator) |
| 8 | **Two S29WS256N (0001:227E:2230)**: BUSAP0 and BUSAP2 875A1222, both dies in burst, BFCON 4F43, the AMD configuration register 1FCB written to each die (no Intel RCR); CS4 and CS6 80520600 / 85B15222. | el71, e71, s75, s68 | as fact 5; s75-flash-boot.md | verified (emulator) |
| 9 | **A die outside the table, or in a position the table doesn't pair** (nor-flash.md fact 24): the stock stops at its probe. 881C on CS0 (881C + 880D): every SGOLD2 stock exits at about 0.12 s (EL71v45 PC A08793DC). 0089:881C or 0089:8819 alone: every SGOLD stock exits at 0.12 s. Nothing in the stocks falls back to a generic CFI chip. | all | as fact 5 | verified (emulator) |
| 10 | **SGOLD timings**: 880D alone: AS0 A0000021, BUSCON0 A2520E00, BUSAP0 89321220, RCR 20CF; CS4 A0000021 / 80520600 / 89725220 (S66v34, C75v24, CX75v25). The S29WS256N alone: C75v24 and CX75v25 BUSAP0 81B21220 and one AMD configuration write; S66v34 exits right after "autoselect mode" at PC A082CF4C, 0.12 s ([../emu-gaps/2026-12-17-sgold-s29ws256n-autoselect.md](../emu-gaps/2026-12-17-sgold-s29ws256n-autoselect.md)). SK65v50: 880D + 881C runs (CS2 A2000021 / 0052266F); 880D + 880D, the Spansion pair and 880D + 8819 stop at about 0.95 s at PC A0972F0C, after the flash set-up. FW89's flash boot (`hal_sgold_start`) writes the stocks' set-up for every die and pair the SGOLD stocks drive ([sgold-startup.md](sgold-startup.md) facts 9-10, `hal/src/boot/sgold_flash.h`, `tools/re/sgold_ebu.py --check`); a die no stock drives stays on the slowest asynchronous alias CS4 (BUSCON 80520637, BUSAP FFFFFFFF), which is slow. | s66, c75, cx75, sk65 | as fact 5 | verified (emulator) |
| 11 | **FW89's NOR driver** programs command sets 0001, 0200 and 0002 (`hal/include/hal/cfi.h`, `hal/src/cfi/cfi.c` read_query) and refuses 0003 and every other one. Its flash map refuses a data region whose blocks aren't whole erase blocks of one die, or that shares a read-while-write partition with the code FW89 runs from the flash (the fw and apps regions, A0080000-A17FFFFF on the EL71 and E71, to A0FFFFFF on the S75 and S68; `platform/flashmap/flashmap.c` flashmap_init): such a region stays unmounted, the start goes on. A die without partitions (the emulator's 0089:8819 and 881C, PRI v1.3 without partition records) under the code would otherwise stop the code at the first program: `siemens-s75+flash-0089.8819-0089.881c` stopped the CPU at PC A15706CC (apps region) right after FW89's first unlock at A1800000, before the guard. | all | source; emulator, `tools/emu/emu.py start … --device siemens-s75+flash-0089.8819-0089.881c --trace FLASH*` | verified (host tests: flashmap.*; emulator) |
| 12 | **FW89's detection** (`hal/src/board/board_match.c`): a board's `[detect] flash` names die sizes per chip select (`* 64M`, `* 32M`), any die with a drivable command set fits; an exact `VVVV:DDDD` narrows it. The timings: `hal_board_flash_timing()` classifies the dies (facts 5-8: SINGLE_BURST, INTEL_PAIR, INTEL_PAIR_BURST, SPANSION_PAIR) or ASYNC, and `hal_boot_ebu_select()` (`hal/src/boot/ebu.c`) takes the profile, the S68's burst values on the S68 and the EL71's on the others (the S75 stock has none of its own). ASYNC: CS0 and CS2 at BUSCON 80520637, BUSAP FFFFFFFF, no burst, no read configuration; the restart (`hal_scu_reset`) with BUSAP FFFFFFFF. | el71, e71, s75, s68 | source; `test/host/hal/test_board_match.c`; `test/emu/board_detect_test.py` | verified (emulator) |

## What FW89 drives, per chip

| Chip | In the tables of | Command set | FW89 |
|---|---|---|---|
| 0089:880D (32M) | all | 0001 | yes, alone or as CS0 of a pair; SGOLD2: burst with 881C, 8819 or 880D on CS2; SGOLD: burst as the stocks, CS2 per sgold-startup.md fact 10 |
| 0089:881C (32M) | all | 0001 | yes on CS2 (the Intel pair; SGOLD after 880D with the stocks' asynchronous timing); elsewhere the slow alias |
| 0089:8819 (32M) | SGOLD2 | 0001 | yes on CS2, with Intel pair timing on SGOLD2 after 880D, slow asynchronous on SGOLD (sgold-startup.md fact 10). On CS0 the phone starts without `/data` (no partitions beside the code, fact 11) |
| 0089:887E, 0020:8819 (64M) | SGOLD2 | 0200 | yes, burst (EL71/E71/S68 values) |
| 0001:227E:2230 (32M) | all | 0002 | yes, the S75's burst pair; SGOLD alone in burst (configuration 17C0 layout A, 1FC0 layout B); otherwise asynchronous |
| 0089:8862, 8864, 8866 (W18) | SGOLD layout A | 0003 (8862) | no: command set 0003 isn't driven; sizes 4-16 MiB fit no layout |
| 0089:880B, 880C, 880F, 8810; 0020:880D, 8810; 0001:227E:2204, 2218, 2223; 00EC:22FC, 22FD; 0022:8820 | see facts 2-3 | not known (no source) | yes if the die reports 0001, 0200 or 0002 and the layout's size; SGOLD: 880C, 880F, 2204, 2218 and 22FC:0400 in burst with the stocks' values (sgold-startup.md fact 10), the rest asynchronous; refused otherwise |

### Timings
How FW89 picks them at start:

1. The probe (`hal/src/boot/flash_id.S`, nor-flash.md fact 26) reads CS0's, CS2's and CS3's CFI
   command set, IDs and size.
2. `hal_board_match()` keeps the boards whose chip, die sizes, drivable command sets, hardware ID
   and bootcore agree; exactly one must.
3. `hal_boot_ebu_select()` picks the timings from the dies (fact 12); `hal_boot_ebu()` writes them.

## Functions worth naming (read only, not named here)
- EL71v45: the identification A0545784, `ebu_setup_from_list` A0547D88, the identify routine
  copied to SRAM 0x8A990 from A12E07F4, the CFI check SRAM 0x8A680 (A12E04E4), the table A12E0C80.
- S75v52: the table A13A8404; S75v47 identification A13A70C0, A13A7350, A13A71F4 (table
  A13A7860, s75-flash-boot.md).
- S68v52: the table A107D10C, CFI check A107C970, ID read A107CC00, caller A01F830C.
- S66v34: the table A08392C8; the probe's AMD autoselect at A082CF4C.
- SK65v50: the table A021BAE8; the check that stops at A0972F0C.

## Open questions
- Whether a die larger than the phone's map (a 64 MiB die on an SGOLD, 128 MiB 0089:88B0 on the
  SGOLD2) should be accepted with its first part used: refused today.
- The command sets and geometries of the chips of facts 2-3 without a source.
- Whether S66v34 accepts the S29WS256N on hardware (fact 10, the emulator gap).
