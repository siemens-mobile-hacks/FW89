# SGOLD stock identity and diagnostic flash copies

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
   detection. Admit S66, S65, CX65, CX70, alternate M65, C75, ME75, CX75 v25 and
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

8. The apps area (D111) is the stock firmware space outside every block the stock's partition
   table lists, outside the sectors holding the table itself and outside FW89's windows. The
   table also lists EXIT (A: 200000–220000; B: 1FA0000–1FC0000) and `__FM__` (C00–2000, inside
   BCORE). The table's entries, block lists and names lie in 839F88–83AC51 on layout A (sector
   820000–840000) and in 21CBF4–21DA41 on layout B (sector 200000–220000). The second is inside
   D111's B window, so the table's sector stays out. The spans, end excluded:

   | Layout (map) | Spans |
   |---|---|
   | A (`a`) | 1000000–17E0000 (7.875 MiB) |
   | B (`b88`, `b72`, `b56`, `sk65`) | A0000–200000, 220000–7E0000 (7.25 MiB) |

   One apps area per phone since D114's amendment of 2026-12-18. The SGOLD crash log (D117)
   holds 17E0000–1800000 on layout A and 7E0000–800000 on layouts B; on B 800000–840000 stays
   out with it (it shares FW89's body's partition). On layout A the S66's two audio sectors
   1180000–11C0000 are apps area: every SGOLD image carries both resources (D111) and nothing
   reads the flash there. The apps area runs from cached pages once the storage knows the layout
   (`memprot_flash_cache()`, D114); the installer maps one block uncached and writable for each
   program or erase, as on the NewSGold, and the crash log and the disk stay uncached. The S66's disk from before 2026-12-18 holds the A span, so a phone
   that keeps it has no apps area. Layout A's 200000–220000 (EXIT) and E00000–FE0000 (the
   partition with EELITE) are outside D111's A window. The partitions below are 2 MiB, as on
   the S66's 0089:880D. Layout B's chips are assumed to have the same. On layout B the
   first span shares partition 0 with FW89's boot window and EELITE. 220000–7E0000 shares
   partitions 1 and 3 with the table's sector and the crash log. The span after the body shares
   partitions with FW89's body. No span shares a partition with a stock volume. Every map's
   FFS starts on a 2 MiB boundary. Layout A's volumes end at 800000 and start again at
   1800000.

9. FW89's own disk (D116, Erase drives) is every sector outside the kept regions (BCORE,
   EELITE, EEFULL, FW89's startup 80000–A0000 and body 840000–E00000, the partition tables, the
   crash log) and outside the apps area, in address order (boardgen's `SGOLD_DISK`):

   | Layout (map) | Runs | Sectors | Raw size |
   |---|---|---:|---:|
   | A (`a`) | 20000–80000, A0000–220000, 260000–800000, E00000–FE0000, 1800000–2000000 | 139 | 17.375 MiB |
   | B (`b88`, `b72`, `b56`) | 40000–80000, E00000–1FC0000 | 144 | 18 MiB |
   | B (`sk65`) | 40000–80000, E00000–1FC0000, 2020000–4000000 | 399 | 49.875 MiB |

   It holds every block of the stock's FFS volumes and, on A, the stock's EXIT (200000–220000),
   on B the stock's EXIT (1FA0000–1FC0000) and the unlisted 1F80000–1FA0000. On layouts B the
   stock leaves E00000 up to its first FFS block (1200000, 1400000 or 1600000) unused; with the
   stock's volumes FW89 leaves it unused too. 40000–80000 on B is stock code between EELITE
   and the startup sector, as 20000–80000 is on A. The SK65's second die's first block
   2000000–2020000 is erased in the dumps but in no table entry: it stays out. The S66's
   disk from before 2026-12-18 (201 sectors: A's runs with 1000000–1180000 and 11C0000–1800000
   instead of 1800000 on) is still mounted, read-write, without apps area.

   Measured with `tools/re/stock_volumes.py --check`, which computes the spans per dump
   (`apps_spans()`) and compares them with boardgen's `SGOLD_APPS`, and checks `SGOLD_DISK`
   against the dump's table (`disk_problems()`). The apps spans ran over every distinct
   local SGOLD dump (102), and all agreed. The only exceptions were two dumps the map check
   already refused before this change: one without a model string, and one SK65 whose table
   lacks FFS and EEFULL.

### S66 full emulator image

The S66 stock sample with SHA-256 prefix `ef21751c6f715f57` has
`CJKT` at 08003C. Reading little-endian address and length pairs at
83A7D8, 83A7D0, 83A458 and 83A460 gives A0000000, A0FE0000,
A0220000 and A0240000 respectively, each 20000 bytes. Keep the sector
containing the descriptors. The FW89 emulator image uses two windows
in flash offsets, [080000, 0A0000) and [840000, end), end at most E00000.
The gap in the flat input image is FF padding. Copy the corresponding
bytes from the stock control so its storage and descriptors survive.

Use `python3 tools/sgold/full.py --board s66 --base "$stock" --image "$image" --out tmp/s66.bin`.
Add `--verify` to check an existing package byte for byte, or
`--restore tmp/restored.bin` to verify it and restore both windows
from the same stock control into a fresh copy. Compare that copy
with the control before running either in the emulator. This operation
targets disposable files only. Keep the original and both private copies
out of version control.

For the standard release build, `python3 tools/fw89.py flash --board s66 --out tmp/s66.bin`
uses `FW89_FULLFLASH_S66` and `build/sgold-132x176/fw89-sgold-132x176.img`.
It creates a private emulator image and refuses an existing output path.
The packager checks every stock FFS, FFS_B and FFS_C block descriptor
before applying the overlay.

Use strict verification before first boot. For a writable emulator copy,
`tools/sgold/full.py` accepts `--after-run` with `--verify` or `--restore`.
This permits differences only in the stock filesystem blocks
[260000, 800000) and [1800000, 2000000), the crash log and the apps area
([1000000, 17E0000) on layout A). It still checks firmware,
descriptors, bootcore, EEPROM and every other kept byte. Restoring in this
mode preserves the filesystem changes and puts the stock's bytes back in the
apps area and the crash log. It does not check the content of
the filesystems or guarantee they mount in stock firmware. Keep the
original fullflash separately.

After a drive reset, use `--verify --after-run --pooled` instead. The
[139-sector disk](../s66-installation.md#b-opt-in-to-one-shared-disk)
occupies parts of the old OS. Verification permits changes within its runs,
the apps area and the crash log (`layout_plan.CHANGED_RANGES`, which covers the
disk from before 2026-12-18 too) and still checks reserved data. OS-only restore
is disabled in this mode. Use the
[Flasher recovery procedure](../s66-flasher.md#return-to-stock) for the
original disk and firmware together.

## Crash log

FW89's crash writer (decisions.md D101, D117; [exit-crashlog.md](exit-crashlog.md)) writes the
stock EXIT format on SGOLD too, into one 128 KiB sector that is not the stock's own EXIT (layout A
200000–220000, layouts B 1FA0000–1FC0000: the stock firmware's, which FW89 leaves alone):

| Map | Sector | 2 MiB partition | What the stock has there |
|-----|--------|-----------------|--------------------------|
| a (S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72, SL65) | 17E0000–1800000 | 1600000–17FFFFF, stock OS | erased in 97 of 104 dumps; 7 patched C72/S65 dumps have bytes |
| b88, b72, b56, sk65 (C75, CF75, ME75, CX75, M75, SK65) | 7E0000–800000 | 600000–7FFFFF, stock OS | stock code |

Facts from `tools/re/stock_volumes.py` over the 176 distinct SGOLD dumps of every fullflash
source (`--check` fails a map whose table touches its sector; none does): no entry of any name in
a stock's partition table has a block in its map's sector; the sector is outside BCORE, EELITE,
EEFULL, the FFS volumes and FW89's windows [80000, A0000) and [840000, E00000); its partition holds
no FW89 code, so its erase runs with IRQs on (as on NewSGold). 820000, which fw89-packages first
kept for layouts B, shares the partition 800000–9FFFFF with FW89's body at 840000: an erase there
would stop the code FW89 runs, so layouts B use 7E0000.

The storage (`fw89_sgold_storage.c`, `crashlog_arm`) arms the sector once the stock's map and table
agree and the flash is writable, and only when the sector is blank or already an EXIT log (block
header 01 00 01 F8): the stock bytes of a patched layout-A dump or a layout-B stock stay until an
install erases them. `tools/sgold/flasher.py` does that for a non-blank sector (install
`3-crashlog_From_017E.bin`, all FF) and puts the stock bytes back with the undo. Never armed: a
S66 with its disk from before 2026-12-18 (it has 17E0000), a RAM boot, a flash FW89 can't write (AMD, unknown geometry).
The log has no turn-off record on SGOLD yet (no turn-off reason read) and no crash beep.
