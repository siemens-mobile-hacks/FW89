# SGOLD flash layouts, stock identity and emulator copies

Where the SGOLD stocks keep their bootcore, EEPROM, tables and volumes, what FW89 takes for its
image, apps area and disk, and how to make emulator copies. The maps in one table:
[../storage.md](../storage.md#flash-maps-of-the-sgold-phones).

All offsets below are hexadecimal **file offsets**, with exclusive ends. Add A0000000
for the stock NOR address. These are measurements of the listed versions, including
the owner's Cingular S66 backup dated 2026-08-30 and a second clean S66v34.
The two S66 references agree. SK65 and SK65 RU use the same dump. The keyboard
layout cannot be inferred from these fields.

## Bootcore and EEPROM

1. Every SGOLD reference has BC65 at 870, a little-endian 16-bit version followed
   by LS at 200 and the NUL-padded eight-byte model at 210. The version is 0202
   on C75 and ME75, 0200 on the others. The names match the model column below.
2. In each stock image the three columns below locate the **descriptors**, pairs
   of little-endian 32-bit NOR address and length. EEFULL has two consecutive
   pairs. To cross-check, find the BCORE string, then its address in the nearby
   partition table. The pointer 18 hex bytes past that address field points to
   the BCORE descriptor. For example, S66 has BCORE at 83A9BB, referenced at
   83A940, and A083A7D8 at 83A958. Each pair gives length 20000. The EEPROM
   names and format markers also match at the three sector starts (BSP
   `unit/eeprom.c`, `partition_header_matches`).

| Model and version | MiB | BCORE pair | EELITE pair | First EEFULL pair | Layout |
|---|---:|---|---|---|---|
| S66 v34, Cingular backup | 32 | 83A7D8 | 83A7D0 | 83A458 | A |
| S65 v58 | 32 | 83A8C4 | 83A8BC | 83A544 | A |
| CX65 v50, CX70 v56, M65 v58 and alternate | 32 | 83A6C4 | 83A6BC | 83A344 | A |
| C75 v24, CF75 v23, ME75 v22 | 32 | 21D6C8 | 21D6C0 | 21D350 | B |
| CX75 v13, alternate M75 | 32 | 21D774 | 21D76C | 21D47C | B |
| CX75 v25, M75 v25 | 32 | 21D848 | 21D840 | 21D550 | B |
| SK65 v50, both keyboards | 64 | 21D6E8 | 21D6E0 | 21CC78 | B |

| Layout | BCORE | EELITE | EEFULL |
|---|---|---|---|
| A | 0–20000 | FE0000–1000000 | 220000–260000 |
| B | 0–20000 | 20000–40000 | 1FC0000–2000000 |

3. SGOLD2 controls match `boards/s75.toml` and [S68 fact 1](board-s68.md).
   S75 v40/v52 has BC75 v0202 and S75 at the same offsets as BC65.
   S68 v52 has BC85 at C70, 0300 followed by LS at 1200 and S68 at 3E000.
   Both are 64 MiB. S75 EELITE starts at 40000 and the two EEFULL headers
   at 3FA0000 and 3FC0000. S68 uses 40000-byte sectors with headers 20 hex
   bytes before their ends at 7FFE0, 3F7FFE0 and 3FBFFE0.

## Diagnostic envelope

4. The slot begins at 80000. The stock pointer at 80038 is A0080000 except
   on S68 (A0090000). At 8003C the stock M65 v58 and M75 v25 have four FF
   bytes and all other references have CJKT. This observation does not establish
   which bootcores enforce that tag. The shared diagnostic supplies both entry
   forms in [architecture section 4](../architecture.md), with CJKT.
5. A contiguous image starting at 80000 on layout A must stop by 220000
   (at most 1664 KiB). In particular the SGOLD2 map embedded by the current
   diagnostic build cannot be used to erase or install a production image here.
   For emulator testing restrict the file overlay to the diagnostic's exact
   length in the first 128 KiB from 80000. Preserve all other bytes, including
   the remainder of that block. No physical flashing procedure is implied.

Run `python3 tools/sgold/package.py --board s66 --base "$FW89_FULLFLASH_S66"
--image build/132x176-bare/fw89-132x176.img --out tmp/s66.bin` with a fresh output
path. After emulation repeat with `--verify` and the actual emulator copy as
`--out`. Both checks use the original base and diagnostic as read-only inputs.

6. The S66 graphical emulator diagnostic has a separate header name
   `s66diag` and may span multiple complete firmware blocks. Before using
   this path, check the four S66 table entries at 83A7D8, 83A7D0, 83A458
   and 83A460 against A0000000, A0FE0000, A0220000, A0240000 respectively,
   each with length 20000. Check the EEPROM markers as above. Overlay only
   the exact bytes at 80000 through the end of the image, never past 220000,
   and compare all other bytes before and after emulation. The diagnostic
   header describes only the test slot. It is unsuitable for installation.
   The shared bare test retains its 128 KiB limit.

7. Shared R65 diagnostic header `r65diag` uses a conservative end
   offset 200000, an empty stock entry, and hardware ID zero for runtime
   detection. Admit S66, S65, CX65, CX70, alternate M65, SL65, C75, ME75, CX75 v25 and
   alternate M75, SK65 and SK65 RU. Both SK65 profiles use the same
   v50 base and an eight-byte [layout tag](sgold-sk65.md) after the
   common payload. Include this tag in the size and preservation checks. Match
   the descriptor offsets for the exact model and revision in the table
   above, with the addresses and lengths in layout A or B. Both EEFULL
   entries must match. C75 and ME75 EEFULL is much later at 1FC0000.
   Their early table descriptors at 21D350 and 21D6C0 must also survive
   even though they are inside the broad envelope. End the shared
   diagnostic at or before 200000, before the first descriptor sector.
   The active image is compared byte for byte after emulation.

## Apps area

8. The apps area is the stock firmware space outside every block the stock's partition
   table lists, outside the sectors holding the table itself and outside FW89's windows. The
   table also lists EXIT (A: 200000–220000; B: 1FA0000–1FC0000) and `__FM__` (C00–2000, inside
   BCORE). The table's entries, block lists and names lie in 839F88–83AC51 on layout A (sector
   820000–840000) and in 21CBF4–21DA41 on layout B (sector 200000–220000). On layout B the
   table's sector stays out of the apps area. The spans, end excluded:

   | Layout (map) | Spans |
   |---|---|
   | A (`a`) | 1000000–1800000 (8 MiB) |
   | B (`b88`, `b72`, `b56`, `sk65`) | A0000–200000, 220000–800000, E00000–1200000 (11.375 MiB) |

   On layouts B 800000–840000 stays out: it shares FW89's body's partition. On layout A the S66's two
   audio sectors 1180000–11C0000 are apps area: every SGOLD image carries both resources and nothing
   reads the flash there. The apps area runs from cached pages once the storage knows the layout
   (`memprot_flash_cache()`); the installer maps one block uncached and writable for each program or
   erase, as on the NewSGold, and EXIT and the disk stay uncached. Layout A's 200000–220000
   (EXIT) and E00000–FE0000 (the partition with EELITE) are not in the apps area. The partitions
   below are 2 MiB, as on the S66's 0089:880D and the CF75's S29WS256N
   ([SK65: two dies](#sk65-two-dies), [CF75: Spansion](#cf75-spansion)). On
   layout B the first span shares partition 0 with FW89's boot window and EELITE. 220000–800000
   shares partition 1 with the table's sector, so the phone can write 400000–800000. No span shares a partition
   with a stock volume. Every map's FFS starts on a 2 MiB boundary. Layout A's volumes end at 800000
   and start again at 1800000.

9. FW89's own disk (made by Erase drives) is every sector outside the kept regions (BCORE,
   EELITE, EEFULL, FW89's startup 80000–A0000 and body 840000–E00000, the partition tables,
   EXIT) and outside the apps area, in address order (boardgen's `SGOLD_DISK`):

   | Layout (map) | Runs | Sectors | Raw size |
   |---|---|---:|---:|
   | A (`a`) | 20000–80000, A0000–200000, 260000–800000, E00000–FE0000, 1800000–2000000 | 138 | 17.25 MiB |
   | B (`b88`, `b72`, `b56`) | 40000–80000, 1200000–1FA0000 | 111 | 13.875 MiB |
   | B (`sk65`) | 40000–80000, 1200000–1FA0000, 2020000–4000000 | 366 | 45.75 MiB |

   It holds every block of the stock's FFS volumes and, on B, the unlisted 1F80000–1FA0000. The
   stock's EXIT stays out: the crash log is there ([exit-crashlog.md](exit-crashlog.md)). On layouts B the
   stock leaves E00000 up to its first FFS block (1200000, 1400000 or 1600000) unused: up to 1200000 it is
   apps area on all of them, and with the stock's volumes the rest is too. The user can give the apps area part of the disk's last
   run on any layout ([D154](../decisions.md)). 40000–80000 on B is stock code between EELITE
   and the startup sector, as 20000–80000 is on A. The SK65's second die's first block
   2000000–2020000 is erased in the dumps but in no table entry: it stays out.
   The first run (B) and E00000–FE0000 (A) share a partition with EELITE, as the apps area's first span on B does, so
   nothing may read EELITE while FW89 writes there: layer 1 works on copies in RAM (`platform/gsm/eelite_copy.c`),
   its transmit tables being looked up in every burst. A read in the partition gets the chip's status, and on a
   Spansion it also turns DQ6, which the driver's own pair of status reads would take for the end of the operation;
   `cfi_amd.c` makes the pair with interrupts masked.

   Measured with `tools/re/stock_volumes.py --check`, which computes the spans per dump
   (`apps_spans()`) and compares them with boardgen's `SGOLD_APPS`, and checks `SGOLD_DISK`
   against the dump's table (`disk_problems()`). The apps spans ran over every distinct
   local SGOLD dump (102), and all agreed but two dumps that the map check refuses anyway: one
   without a model string, and one SK65 whose table lacks FFS and EEFULL.

### S66 full emulator image

The S66 stock sample with SHA-256 prefix `ef21751c6f715f57` has
`CJKT` at 08003C. Reading little-endian address and length pairs at
83A7D8, 83A7D0, 83A458 and 83A460 gives A0000000, A0FE0000,
A0220000 and A0240000 respectively, each 20000 bytes. Keep the sector
containing the descriptors. The FW89 emulator image uses two windows
in flash offsets, [080000, 0A0000) and [840000, end), end at most E00000.
The first holds the [Start](../sgold-start.md), the second the firmware.
The gap in the flat input image is FF padding. Copy the corresponding
bytes from the stock control so its storage and descriptors survive.

Use `python3 tools/sgold/full.py --board s66 --base "$stock" --image "$image" --out tmp/s66.bin`.
Add `--verify` to check an existing package byte for byte, or
`--restore tmp/restored.bin` to verify it and restore both windows
from the same stock control into a fresh copy. Compare that copy
with the control before running either in the emulator. This operation
targets disposable files only. Keep the original and both private copies
out of version control.

For the standard build, `python3 tools/fw89.py flash --board s66 --out tmp/s66.bin`
uses `FW89_FULLFLASH_S66` and `build/sgold-132x176/fw89-sgold-132x176.img`.
It creates a private emulator image and refuses an existing output path.
The packager checks every stock FFS, FFS_B and FFS_C block descriptor
before applying the overlay.

Use strict verification before first boot. For a writable emulator copy,
`tools/sgold/full.py` accepts `--after-run` with `--verify` or `--restore`.
This permits differences only in the stock filesystem blocks
[260000, 800000) and [1800000, 2000000), EXIT and the apps area
([1000000, 1800000) on layout A). It still checks firmware,
descriptors, bootcore, EEPROM and every other kept byte. Restoring in this
mode preserves the filesystem changes and EXIT, and puts the stock's bytes back in the
apps area. It does not check the content of
the filesystems or guarantee they mount in stock firmware. Keep the
original fullflash separately.

After a drive reset, use `--verify --after-run --pooled` instead. The [138-sector
disk](../s66-installation.md#b-opt-in-to-one-shared-disk) occupies parts of the old OS. Verification
permits changes within its runs, the apps area and EXIT (`layout_plan.CHANGED_RANGES`) and
still checks reserved data. OS-only restore is disabled in this mode. Use the [Flasher recovery
procedure](../s66-flasher.md#return-to-stock) for the original disk and firmware together.

## SK65: two dies

From SK65 v50 (code and a 60 s emulator boot of `siemens-sk65`) and v34 (code, and a 40 s boot of
its first die's dump with an erased second die). Addresses are v50's; v34's are in the last table.
The commands are 16-bit writes; "+ AAA" is a byte offset. IRQ and FIQ are masked while a window is
open. Times count the 1 MHz system timer (STM_CLC 001A1A14).

**The dies.**

| | Die 0 | Die 1 | Where |
|---|---|---|---|
| Part | 0089:880D (type 07) | 0089:881C (type 08) | ID table A021BAE8 |
| NOR address, size | A0000000, 32 MiB | A2000000, 32 MiB | A020EA3C |
| Chip select | CS0, alias CS4 | CS2; CS6 is off | A021477C, A0A19928 |
| Read mode | synchronous burst, configuration 20CF | asynchronous, no configuration write | trace |
| BUSCON, BUSAP | A2520E00, 89321220 | 0052266F, 42D84911 | trace |
| BUSCON write protection (bit 31) | set, lifted on CS4 for each command | never set on CS2 | trace |
| Partitions | 16 of 2 MiB | one of 32 MiB | A020F354 from the chip's CFI; constant A021B8FC |
| Blocks | 255 × 128 KiB, then 4 × 32 KiB | 4 × 32 KiB, then 255 × 128 KiB | same |
| Write buffer | 64 bytes | 64 bytes | same |

The descriptor of the 881C is a constant (copied by A020F2EC); its CFI is read only for the command set.

**What the stock keeps where** (partition table A021D748, file offsets). Die 0: BCORE 0–20000, EELITE
20000–40000, FFS 1600000–1D00000, FFS_C 1D00000–1F00000, FFS_B 1F00000–1F80000, EXIT 1FA0000–1FC0000,
EEFULL 1FC0000–2000000. Die 1: only FFS, 2020000–4000000. FFS is one volume over both dies.
1F80000–1FA0000 is in no entry: the stock copies a block there while it rewrites it
(A09B8244, restored at the next start by A09BB72C). 2000000–2020000, the 881C's four 32 KiB blocks,
is in no entry either and gets no command.

**Identification** (A0208854, one die after the other, with A0208740):

1. CFI query 98 at + AAA, Q R Y at words 10–12, the command set from words 13–14, FF at the base
   (A0094AA0). No answer: the die is absent, and no FF is written.
2. Command set 1 or 3: 90 at the base, vendor at word 0, device at word 1, FF (A0095050). Command
   set 2: AMD autoselect (A0094C08).
3. The IDs must be in the table A021BAE8, and the pair in the list at A021BE44: 880C; 880F + 880C;
   880D; 880D + 881C; 0001:227E:2218 twice; 0001:227E:2230. Anything else, an unknown second die
   included, ends in an endless loop (A020F634) before any write.

**Commands.** Both dies use the same routines (driver table set by A020F7D4) and so the same
sequences. They run from flash in die 0's partition 1 (A0200000–A0202730), which holds no volume;
only the BUSCON writes run from SRAM (A0094950 on is copied to 87000). The writes go to the
CPU address + 10000000 (A020F6AC). A020F638 opens the window: it clears bit 31 of the alias' BUSCON
(CS4, or CS6 for die 1) and A020F674 sets it. For die 1 that changes nothing, since CS6 is
off and CS2 is never protected.

| Operation | Sequence | Where |
|---|---|---|
| Unlock a block | 60, D0, FF at the block's start; no status read | A0201EC0 |
| Lock a block | 60, 01, FF at the block's start | A0201EC0 |
| Program, at most 32 words in one 64-byte page | E8, then at once the count − 1, at the first word's address; the words; D0 at the first word's address | A0202248 |
| Erase a block | 20, D0 at the block's start | A0202544 |
| Look at the status | 70, read; when ready FF | A0201A6C, A0202060 |
| Suspend | B0, 70, read until SR.7 is set, FF | A02020FC |
| Resume | 70, read; if SR.7 and SR.6 or SR.2 are set: D0, 70 | A02026B0 |

- No SR.7 poll follows E8, and no 50 comes before a command. A page is programmed in parts: a second
  program may go to the rest of a page that already holds data. Odd ends are filled from the flash.
  The word program 40 is only for a chip without a buffer (A021BA88): neither die uses it.
- Unlock: at a volume's mount, for each of its blocks (338 in the trace, 83 on die 0 and 255 on
  die 1). They stay unlocked. The stock locks only the copy block and the block it
  restored, after a restore at the start (A09BB72C).
- Waiting: there is no time limit. A blocking operation (EELITE, or an urgent request) looks every
  100 µs and suspends and resumes around each look, so that interrupts get in. All others
  start, return, and are looked at from the main loop (about every 21 µs).
- Errors, in this order: SR.6, SR.2, SR.3, SR.4, SR.1. The last three write 50 first. All stop the phone
  (A0201F80, A0202130, class 7320); nothing is retried. SR.5 is not tested: an erase that fails with
  SR.5 alone passes for done.
- One operation at a time over both dies: the next starts only when neither die is
  busy (A09BB68C). Before a read the stock suspends the operation under way only if it is in the
  partition to be read (A09DE1BC, A09DE2B0): on die 0 the same 2 MiB, on die 1 anywhere on the die.
  A read of the other die needs no suspend. At switch-off A09637F0 finishes everything.

The v50 trace has 585 buffer programs on die 0 and 1,986 on die 1, one erase (2280000), and no suspend or
lock. The v34 trace has 48 erases and 141 buffer programs on die 1, with the same accesses. **Not seen in a
trace, from code only:** suspend, resume, lock, every error path.

| Routine | v50 | v34 |
|---|---|---|
| CFI check, Intel ID (sources of the SRAM copies) | A0094AA0, A0095050 | A009498C, A0094F3C |
| ID table, list of combinations | A021BAE8, A021BE44 | A021BB24, A021BE80 |
| Detect | A0208854 | A02088A0 |
| Asynchronous set-up of the 881C | A0A19928 | A0281B28 |
| Window open, close | A020F638, A020F674 | A020F5F8, A020F634 |
| Unlock, program, erase, status, suspend, resume | A0201EC0, A0202248, A0202544, A0202060, A02020FC, A02026B0 | the same addresses |
| Partition table | A021D748 | A021D784 |
| Next operation, suspend and resume for a read | A09BB68C, A09DE1BC, A09DE2B0 | A09790CC, A0980D04, A0980DF8 |

**Unclear:** a routine that sets new bus timings for a new clock (A0095148, A00951B4) would
also give CS2 burst timings, though the 881C is asynchronous. No caller was found, and neither trace
shows it.

**FW89** queries each die separately (`hal/src/cfi`, its table in `cfi.c`). As at A0094AA0,
an absent QRY signature ends the probe without another command. The command set selects
each die's driver. On a replacement pair the first must still be a 32 MiB 0089:880D or
S29WS256N, with 2 MiB partitions. The second may be either of these or a 32 MiB
0089:881C or 0089:8819 ([flash-chips.md](flash-chips.md) fact 4). Its data has no
executable code, so it may also be a single partition. Only the stock 880D + 881C
gets the SK65's CS2 timing ([sgold-startup.md](sgold-startup.md) fact 10). The same
volume, erase block and protection checks apply on both dies.

During a disk program a reader on the
other die can proceed. A reader in the same partition can suspend the program once, outside
the block being written, if the PRI table advertises program suspend. See
[Reading beside a program](nor-flash.md#reading-beside-a-program).

- each block is unlocked for one operation and locked again after it; the stock leaves its volumes unlocked;
- FW89 sends 50 and 70 before E8 and polls SR.7 after it;
- SR.5 is checked, so an erase that fails with it alone is an error, and every wait has a limit;
- an error is reported and the drive stays up, where the stock stops the phone;
- the `erase_suspend` setting allows a pause for a read or, with PRI support, a short
  [write to another block](../storage.md#programming-during-an-erase).

Writes to the second die and its erase timing still need confirmation on a physical SK65.

## CF75: Spansion

The CF75 has an Intel 0089:880D or a Spansion S29WS256N (0001:227E:2230, 32 MiB) on CS0, and one image
drives both. From v23 (code; 60 s emulator boots of `siemens-cf75`, `siemens-cf75+spansion-dyb` and a
CF75 board with a 0089:880D), v10 (code and a boot of `siemens-cf75`), v22 and v07 (code). The
prototype v00 is compared by code only. Addresses are v23's; the others are in the last table. Two of the
ten dumps are said to come from Intel phones; the images don't show the part.

**Accepted parts** (ID table A021C2B8): 0089:880C, 880F, 880D, 881C; 0001:227E:2218, 227E:2230;
00EC:22FC:0400, 22FD:0400. Combinations (A021C518): 880C; 880F + 880C; 880D; 880D + 881C;
227E:2218 twice; 227E:2230; 22FC; 22FC twice. The Spansion's fourth ID word (word 0F) isn't read.
Anything else stops at the start (A020FD7C) before any write.

**Choice of driver** (A0208C88, A0208D94): CFI query 98 at + AAA, command set from words 13–14, FF at
the base. Command set 2: AA at + AAA, 55 at + 554, 90 at + AAA, words 0, 1 and 0E, F0 at the base
(A02000DC). The command set then selects the AMD or the Intel routines (A020FE10, A020FF88).
The Intel routines are the SK65's, at other addresses (program A0202764, erase A0202A60, unlock
A02023DC on v23). With a 0089:880D v23 sets configuration 20CF and BUSAP0 89321220, unlocks the same 115
blocks as below, locks none and starts.

**Geometry** (constant A021BE88): 16 banks of 2 MiB; 4 × 32 KiB, 254 × 128 KiB, 4 × 32 KiB; 64-byte
write buffer. **Volumes** (partition table A021D728): EELITE 20000–40000, FFS 1200000–1D00000, FFS_C
1D00000–1F00000, FFS_B 1F00000–1F80000, EXIT 1FA0000–1FC0000, EEFULL 1FC0000–2000000 (its second
block is the four 32 KiB sectors); copy block 1F80000–1FA0000. v00's FFS starts at 1600000.

**Start**, in the trace's order:

1. 0.120 s: identification, then the configuration register: AA at + AAA, 55 at + 554, D0 at + AAA, the
   value at the base, F0 at the base (A0095400). The value is 1FC0 on v22 and v23, 17C0 on v00, v07 and v10.
   Bus: BUSCON0 A2520E00, BUSAP0 81B21220, BFCON 4B43; CS4 80520600, 89725220. v10's bus values are
   the same.
2. 0.157 s: lock register (AA, 55, 40 at + AAA; read at + EE; if bit 1 is set, A0 at the base and the
   value without it at + EE, wait; 90, 0 at the base), then the PPB lock bit (AA, 55, 50 at + AAA; A0, 0,
   90, 0 at the base; F0 at + AAA) (A0095794). **FW89 leaves both out.**
3. 0.157–0.175 s: reads of the Secured Silicon sector.
4. 0.162–0.605 s: at each volume's mount, the DYB of each of its sectors to "unprotected": 115
   sectors, 20000–40000, 1200000–1F80000 and 1FA0000–2000000.

No PPB is programmed or erased and no password command sent. The stock doesn't set all DYBs to "protected"
first, as the S75's does, and doesn't read a DYB before it writes one. With every DYB set at
power-up (`+spansion-dyb`) the stock sends the same commands and starts.

**Commands**, all through the window CS4 (A020FD80, A020FDBC). "Base" is the address with the low
14 bits cleared; "unlock" is AA at base + AAA, 55 at base + 554 (A0095214).

| Operation | Sequence | Where |
|---|---|---|
| Write a DYB | unlock, E0 at base + AAA; A0, the value (1 unprotected, 0 protected), 90, 0 at the base | A009590C |
| Program, at most 32 words in one 64-byte page | unlock; 25 and the count − 1 at the first word's address; the words; 29 at the base; 4 µs | A0201430 |
| Erase a sector | unlock, 80 at base + AAA, unlock, 30 at the sector's start; 4 µs | A0201898 |
| Suspend a program | B0 at its address, 20 µs | A0201410 |
| Suspend an erase | B0 at the sector, 20 µs, then the status at the address with bit 17 inverted until it is not busy | A0201740 |
| Resume | 30 at the operation's address | A0201A9C |

- The base of a program lies in the same sector as its data. The word program (unlock, A0 at base + AAA,
  the data; A0201100) is only for a chip without a buffer: not this one.
- Status (A0095244): three reads of the last word programmed, or of the sector. If they disagree on
  DQ7, DQ5 or (program) DQ1, or in the DQ6 and DQ2 toggles, two more reads. Then: DQ6 and DQ2 steady
  is done; only DQ2 toggling is error 3; DQ5 is error 2; DQ1 in a buffer program is error 4; else busy.
- After an error: F0 at the address for error 2; unlock and F0 at base + AAA for error 4 (A02013B0). Then the
  phone stops (class 7330). Nothing is retried. The only time limit is the chip's DQ5.
- DYBs back to "protected": only the copy block and the restored block, after a restore at the start (A0872118).
- Scheduling is the SK65's: one operation at a time, no wait unless the volume is EELITE or the request urgent, and
  a suspend only for a read in the same 2 MiB bank (A08936D0, A08937C4).

The v23 trace has 2,716 buffer programs and one erase (1A20000); v10's has 4,016 buffer programs. **From
code only:** suspend, resume, "protected" DYBs, every error path.

**Against the S75's Spansion** ([nor-flash.md](nor-flash.md) facts 33 and 34, S75 v47):

| Step | CF75 | S75 v47 |
|---|---|---|
| Unlock, status, program suspend | A0095214, A0095244, A0201410 | the same code: A13B6DE0, A13B6E10, A13B855C |
| Buffer program, erase, resume | A0201430, A0201898, A0201A9C | same accesses: A13B857C, A13B8900, A13B8B14 |
| Write a DYB | A009590C | same accesses: A13B7354 |
| Erase suspend | the time it took is ignored on v22 and v23; over 35 µs is only logged on v00, v07 and v10 | A13B87A0: over 35 µs is an error |
| Protection at the start | volumes unprotected only | all sectors protected, then the volumes unprotected |
| Configuration register | 1FC0 or 17C0 | 1FCB |
| Dies | one | two |

| Routine | v22, v23 | v07 | v10 | v00 |
|---|---|---|---|---|
| ID table | A021C2B8 | A021C104 | A021C224 | A021BA6C |
| Combinations | A021C518 | A021C324 | A021C444 | A021BDC8 |
| Unlock | A0095214 | A0094DFC | A0094F14 | A0094E88 |
| Protection set-up | A0095794 | A0095134 | A009524C | A0094FC0 |
| Write a DYB | A009590C | A0095378 | A0095490 | A0095278 |
| Status | A0095244 | A020011C | A020011C | A02000AC |
| Buffer program | A0201430 | A0201358 | A0201358 | A0200EE0 |
| Erase | A0201898 | A02017E4 | A02017E4 | A020136C |
| Erase suspend | A0201740 | A0201668 | A0201668 | A02011F0 |
| Resume | A0201A9C | A02019E8 | A02019E8 | A0201570 |
| Partition table | A021D728 | A021D534 | A021D654 | A021CED4 |

v00 accepts the SK65's combinations, not the 00EC parts.

**Unclear:** which part a given CF75 has, except from its ID; why v22 changed the configuration register;
and whether real CF75 parts power up with their DYBs set (the ordering option, nor-flash.md fact 32).

**FW89** uses the S75's Spansion code (`hal/src/cfi/cfi_amd.c`). At a volume's mount it clears the DYBs
of the volume's sectors, as the stock does at step 4. The apps area and EXIT are opened only
around each write and protected again after it. The configuration register is set at the start to the
1FC0 of v22 and v23 (`hal/src/boot/sgold_flash.h`), also over an older stock that uses 17C0; it is lost at
power-off, as the DYBs are. FW89 uses the stock program address for B0 and 30 and waits
at least 20 µs after B0. Only a read in the same bank and outside the target sector can
trigger program suspend. A nested program runs to completion. The following limits apply.

- the lock register and the PPB lock bit (step 2) are left alone: nothing permanent is ever written,
  and no PPB command is sent;
- DQ6, DQ5 and DQ1 report progress and errors. DQ2 distinguishes an erase pause from completion.
- an error is reported and the drive stays up, where the stock stops the phone;
- erase suspension requires `erase_suspend` and PRI support. A write to another sector
  also requires the program-during-suspend bit.

On a CF75 whose chip starts fully protected, read from the code only: Erase drives and Drive sizes work,
as the storage unprotects every sector of the new disk before the first erase and refuses if one stays
protected. But three things are looser than on the S75 and C81
([../storage.md](../storage.md#a-chip-that-starts-protected)):

- sectors that the apps area gets by a move of the border, or has in the place of the stock's volumes, stay
  unprotected until the next power-off, as the start unprotects all of the stock's volumes first;
- finishing an interrupted change of the sizes unprotects the apps area's whole part of the disk's run, not
  only the partitions concerned;
- a refusal leaves the drives unmounted until a restart, and reads as a failed setup.

None of them writes a wrong sector, as the driver's guard follows the border. A fix needs a call that
sets the DYBs again under the SGOLD guard, used in `reset()`, `resize()` and `finish_release()` of
`fw89_sgold_storage.c`.

Not proven on a CF75 with this part: any write, and the DYBs' state at power-up. Both states work in the
emulator.
