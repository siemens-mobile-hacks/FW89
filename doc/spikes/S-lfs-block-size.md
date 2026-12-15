# S-lfs-block-size: littlefs on /data, its block size and small files

*History: written while `/data` was littlefs; littlefs was replaced by sieffs, the phones' own file system (D67, D68). The findings stand as the record.*

A review of `/data` prompted by questions in the owner's chat, done on 2026-12-07 on branch
`fw89-lfscheck` (from main ccfb485). The emulator was pmb887x-emu ef7555cf19 (qemu 96ef1208ad),
driven by `tools/emu/emu.py`; the phones EL71v45 and S75v40lg1; littlefs v2.11.3 and NuttX
13.1.1 as vendored. The questions were: does littlefs really take a whole erase block per file,
does the file system know the flash's real geometry, what does the NOR trace show, should
`metadata_max` and `lookahead_size` change, how does the Siemens FFS do it, which flash
geometries exist in these phones, and would JFFS2, SmartFS, SPIFFS or NXFFS do better. The owner
added that putting data into fewer, bigger files is not an option: `/data` must hold many small
user files.

**Verdict.**

- **On a real EL71, `/data` would fail as configured.** The EL71's flash (ST M58PR512LE, an
  Intel M18-type MLC part) splits every block into 1 KiB *program regions* that take either
  repeated small programs into their first 16 bytes of every 32 ("control mode") or one
  program of the whole region ("object mode"), never both and never a second object-mode
  program before the block is erased. littlefs programs 16-byte units wherever its logs end, so
  replaying the rules on FW89's NOR trace finds programs the chip would refuse in every phase
  that writes metadata: 1,390 in the scenario below, the first ones at first boot. The stock
  firmware breaks none (6,054 programs from boot). The fix is one setting: `prog_size` 1024,
  which the host model replays with 0 refusals. The emulator doesn't model program regions
  ([../emu-gaps/2026-12-07-m18-program-regions.md](../emu-gaps/2026-12-07-m18-program-regions.md)),
  and so far hardware has run FW89 only from RAM, so nobody has hit this.
- **The screenshot's claim is right.** Every file over 1022 bytes takes at least one erase
  block (EL71 256 KiB, S75 128 KiB) and every directory two. With 1–10 KiB files the EL71's
  39 MiB `/data` is full after 128 files and the S75's after 281. In the emulator 200 files of
  100–4096 bytes (400 KB) took 20 MiB on the S75 and didn't fit on the EL71 (full after 150).
  No littlefs setting changes this: the inline limit, 1022 bytes, is the most littlefs v2's
  on-disk format allows, a block can't be smaller than an erase unit, and no released littlefs
  lifts the limit (v2.11.3 is the latest; littlefs 3 is "in-progress, unstable").
- **So littlefs on the raw NOR can't meet "many small files".** The stock file sets (548 files
  on the EL71, 709 on the S75) would need 165 and 132 MiB.
- **SmartFS stores small files compactly** (measured: the same 200 files in 504 KiB, 2.5 KiB per
  file) and is Apache-2.0 and already in NuttX, but as it stands it **can't run on the EL71
  either**: it writes each sector's header and data in separate programs and marks sectors
  committed and released by programming their header again, which object mode forbids (12,198
  refused programs in the same scenario). It suits the S75's chips, whose stock firmware also
  programs words again. Its power-loss handling is weaker than littlefs's.
- **JFFS2 is not an option for v1**: GPLv2-or-later (with a linking exception), no NuttX port,
  and a scan of the whole region at mount. It is the one candidate that already handles M18
  program regions (Linux does).
- **The chat's tuning advice:** `metadata_max` of 4–8 KiB would make things worse (more erases,
  fewer inline files); `lookahead_size` ≥ block_count/8 is right and FW89 already has it (64 B
  covers 512 blocks).

**Recommendation for v1** ([Recommendation](#recommendation)): set `prog_size` to 1024 on the
EL71 (mandatory), `metadata_max` to a quarter block on both phones (EL71 64 KiB, S75 32 KiB),
and keep littlefs for v1's own files. For many small user files, run a follow-up spike on a
flash translation layer under littlefs (NuttX's dhara, which writes each 1 KiB page once and so
fits the EL71's regions) against a SmartFS fork that keeps program regions, with the power-cut
test. Decide before `/data` holds users' files: changing the file system later means
reformatting it.

## What FW89 does now

| Setting | Value | Where |
|---|---|---|
| block_size, block_count | EL71 256 KiB × 157, S75 128 KiB × 317 (39.25 and 39.6 MiB) | board TOML via `platform/flashmap`; `fw89_data.c:148-160` (geometry); `lfs_vfs.c:1695-1696` |
| read_size, prog_size | 16 B (MTD block 16, factors 1) | `fw89_data.c:68` (`DATA_PROG`); `data.defconfig:24-25`; `lfs_vfs.c:1691-1694` |
| cache_size | 1 KiB (factor 64) | `data.defconfig:20` |
| lookahead_size | 64 B (512 blocks) | `data.defconfig:21`; `lfs_vfs.c:1702-1705` |
| metadata_max | 16 KiB | `data.defconfig:22`, FW89's patch `os/nuttx/patches/0001-littlefs-metadata-max.patch` (D28) |
| block_cycles | 200 | NuttX default, `lfs_vfs.c:1697` |
| name_max, attr_max | 32, 1022 | `data.defconfig:23`; NuttX default |
| inline_max | littlefs's default: min(cache 1024, attr_max 1022, metadata_max/8 2048) = **1022 B** | `lfs.c:4348-4358`; `LFS_ATTR_MAX` is "Limited to <= 1022" (`lfs.h:60-65`, the tag's 10-bit size field) |

(`data.defconfig` is `os/nuttx/boards/pmb887x/configs/common/data.defconfig`; `lfs_vfs.c` is
`third_party/nuttx/fs/littlefs/lfs_vfs.c`; `lfs.c`/`lfs.h` are in `third_party/littlefs`.)

The file system does know the physical geometry, which was one of the chat's questions:
`fw89_data.c` reports the board's erase block and count from `platform/flashmap`, which checks
them against the chip's CFI data at boot, and NuttX's glue makes littlefs's block exactly one
erase block (`block_size_factor` can only enlarge it).

## What littlefs does with that

- **A directory is a metadata pair**: two blocks that take turns. A fresh `/data` holds the root
  pair (with the superblock); every directory adds a pair: 512 KiB on the EL71, 256 KiB on the
  S75.
- **A file up to 1022 bytes lives inline** in its directory's metadata. A bigger file is a CTZ
  skip-list of whole blocks, never shared with another file: at least 256/128 KiB.
- **metadata_max** ends a metadata block's commit log early (`lfs.c:1991-1992`, `2281-2282`) and
  sets the size at which a compaction splits the directory: min(metadata_max − 40,
  metadata_max/2 aligned to prog_size) (`lfs.c:2160-2167`). A compaction erases the pair's other
  block and writes the directory's *live* entries into it (`lfs_dir_compact`, `lfs.c:1953-1996`);
  it does not copy the whole log. A smaller `metadata_max` means compactions more often, so more
  erases; a bigger one means longer logs that every lookup and commit rereads and checksums.
- **Erases are lazy**: littlefs erases a block when it allocates it (`lfs.c:1996`, `2935`,
  `3278`), so the erase falls on whichever write needs a new block.
- **Wear**: after `block_cycles` (200) compactions a pair moves to new blocks; file blocks are
  copied on write and allocated round the device by the lookahead scan.
- **The lookahead** is a bitmap: `lookahead_size` bytes cover 8 × that many blocks per scan
  (`lfs.c:649-650`).

## How it was measured

`doc/spikes/S-lfs-block-size.assets/`:

- `measure.py` boots a fresh `/data` in the emulator with the NOR trace (`--trace 'FLASH*'`) and
  runs a scenario through the debug console, marking each phase's position in the trace: first
  boot with the samples, 20 volume changes (each rewrites the audio settings file), a wallpaper
  (`/data/settings/wallpaper`), a library rescan, 120 s of playback, a 3,000,000-byte file,
  two files in `/data/apps`, 200 files of 100–4096 bytes in four new directories (removed after),
  and 200 more volume changes.
- `nortrace.py` sums each phase's erases and programs in the data region from the trace and
  replays the EL71's program-region rules on every program (section below).
- `lfsmodel.c` runs FW89's littlefs submodule on a RAM device with `/data`'s parameters on the
  host, for what the emulator run can't reach: filling `/data`, thousands of updates, other
  settings. Its `M18` switch replays the region rules on every program.
- Two debug commands in `services/init/src/data_test.c`: `fw89 fs tree` and `fw89 fs fill DIR N
  SIZE MAX` (sizes between SIZE and MAX).
- `smartfs-trial.patch`: the SmartFS trial ([SmartFS](#smartfs)).

Emulated programs and erases finish at once
([../emu-gaps/2026-12-06-cfi-flash-instant-operations.md](../emu-gaps/2026-12-06-cfi-flash-instant-operations.md)),
so the trace gives counts, not times. Hardware times below are the chips' typical CFI times
([../hw/nor-flash.md](../hw/nor-flash.md) fact 4): a block erase 1024 ms typical, at most four
times that.

## Results in the emulator

**EL71, littlefs as configured** (157 blocks of 256 KiB; "refused" is what a real chip would
refuse, see the next section):

| Phase | Blocks in use after | Erases | Programs (bytes) | Refused |
|---|---|---|---|---|
| first boot | 22 | 7 | 139 (127,008) | 12 |
| 20 settings updates | 22 | 0 | 80 (4,448) | 76 |
| wallpaper, 153,616 B | 23 | 1 | 154 (153,760) | 3 |
| library rescan | 24 | 2 | 8 (4,016) | 4 |
| 120 s playback | 24 | 0 | 56 (8,256) | 48 |
| 3,000,000-byte file | 36 | 12 | 2,932 (3,000,160) | 2 |
| 2 files in /data/apps | 39 | 2 | 9 (2,368) | 6 |
| 200 small files | **157: full after 150** (296,204 B, 113 of them over 1022 B) | 116 | 822 (314,656) | 456 |
| 200 settings updates | 39 | 4, on 2 blocks | 846 (64,128) | 783 |

**S75, littlefs as configured** (317 blocks of 128 KiB):

| Phase | Blocks in use after | Erases | Programs (bytes) |
|---|---|---|---|
| first boot | 29 | 7 | 495 (31,136) |
| 20 settings updates | 29 | 0 | 121 (4,448) |
| wallpaper | 30 | 1 | 731 (46,624) |
| library rescan | 31 | 2 | 66 (4,016) |
| 120 s playback | 31 | 0 | 172 (8,896) |
| 3,000,000-byte file | 54 | 23 | 46,881 (3,000,256) |
| 2 files in /data/apps | 57 | 2 | 41 (2,368) |
| 200 small files | **217**: 160 blocks (20 MiB) for 399,772 B, 152 of them over 1022 B | 162 | 7,140 (424,416) |
| 200 settings updates | 57 | 4, on 2 blocks | 1,575 (64,128) |

Every small file over 1022 bytes cost a fresh block and so an erase: on hardware the 200 files
would take about 2–3 minutes of erasing alone. The settings file (26 bytes) stays inline: 200
updates compacted the directory's pair 4 times, one erase per ~50 updates.

## Results of the host model

`lfsmodel` with `/data`'s parameters; "fill" puts pseudo-random files of the given sizes into four
new directories until `/data` is full; "update" is lib/safefile's update of one 300-byte settings
file (`.tmp` with `O_TRUNC`, write, close, remove, rename), 2000 times.

| Board, settings | Files of 1–10 KiB | Files of 100–4096 B | Files of 100–1000 B (inline) | Erases per update | Bytes read per update |
|---|---|---|---|---|---|
| EL71 as now (prog 16, metadata_max 16 KiB) | 128 (272 KiB each) | 154 | 833 | 0.048 | 50 KB |
| EL71 prog 1024, metadata_max 16 KiB | 128 | 154 | 651 | 0.250 | 80 KB |
| EL71 prog 1024, metadata_max 32 KiB | | 154 | 1,341 | 0.125 | 108 KB |
| **EL71 prog 1024, metadata_max 64 KiB** | 128 | 154 | 2,741 | 0.062 | 174 KB |
| EL71 prog 1024, metadata_max = block | | 154 | 11,292 | 0.016 | 570 KB |
| EL71 prog 1024, metadata_max 8 / 4 KiB | | | 340 / 175 | 0.500 / 1.002 | 60 / 44 KB |
| S75 as now (metadata_max 16 KiB) | 281 (132 KiB each) | 347 | 1,673 | 0.048 | 50 KB |
| **S75 metadata_max 32 KiB** | | 357 | 3,675 | 0.024 | 87 KB |
| S75 metadata_max 64 KiB | | 357 | 7,697 | 0.011 | 160 KB |
| S75 metadata_max 8 / 4 KiB | | | 818 / 400 | 0.100 / 0.200 | 32 / 22 KB |

The M18 replay counts 7,439 refused programs in 2000 updates with prog_size 16 on the EL71 and 0
with prog_size 1024, whatever `metadata_max` is. With prog_size 1024 every commit is padded to
1 KiB, so the logs fill faster: 16 KiB would compact every fourth settings update. Updating a
3000-byte file costs 1.0–1.25 erases every time on either phone, whatever the settings: it gets a
fresh block per update.

## The EL71's program regions

The EL71's chip is the ST M58PR512LE (0020:8819, command set 0x0200, PRI v1.4,
[../hw/nor-flash.md](../hw/nor-flash.md) fact 1), ST's version of Intel's M18 MLC flash. Its
datasheet (STMicroelectronics, September 2007, sections 4.7, 4.9, 5.1, 5.2, 6.1, 6.2):

- Every block has 1 KiB program regions of 32 segments of 32 bytes; each segment has an "A" half
  (bytes 0–15) and a "B" half (bytes 16–31).
- A region whose data is only in A halves is in **control mode**: programmed again any number of
  times, A halves only (a B-half bit fails with SR4+SR9). It holds 512 bytes.
- A region with any data in a B half is in **object mode**: one buffered program that starts on
  the region's first byte, after which it "cannot be re-programmed or have new data added
  without first erasing the entire block" (SR4+SR8).

The chip's CFI data says so too: the main array's erase-block record ends in `0A 00 10 00 10 00`
(region 2^10 bytes, control-mode valid and invalid sizes 16 bytes). Linux's
`cfi_cmdset_0001.c` reads the same record (`ProgRegShift`), sets the MTD's `writesize` to the
region and clears `MTD_BIT_WRITEABLE` so that file systems never program a region twice.

**The stock firmware keeps to the rules.** Replayed on 60 s of stock EL71 traffic from boot
(`tmp`-only trace, 6,054 programs and 2 erases): 5,771 control-mode programs (A halves only) and
283 first programs of object-mode regions, each starting on its region; none breaks a rule. It
programs 1,967 words again (bits only cleared), all in control-mode regions. That matches the
ELKA file system as node-sie-ffs describes it: records up to 512 bytes in control-mode index
slots, bigger ones in 1 KiB data units.

**FW89 doesn't.** With prog_size 16, littlefs appends 16-byte-aligned commits wherever a log ends
and pads file data to 16 bytes, so it programs regions that already hold B-half data and puts
B-half data into regions it started in control mode. On a real chip the first such program fails
with SR8 or SR9, `hal_cfi_program()` returns an error and littlefs reports EIO or tries another
block. The replay counts 1,390 such programs in the scenario above, 12 of them at first boot.

**The fix** is `CONFIG_FS_LITTLEFS_PROGRAM_SIZE_FACTOR=64` (prog_size 1024) for the EL71 only,
with `tools/mklfs` formatting the same way. Then every program is one whole, aligned region,
written once per erase: the host model replays 0 refusals in every scenario. The cost is padding:
each commit takes at least 1 KiB, hence the larger `metadata_max` in the recommendation.

The emulator doesn't model regions, so it can't show any of this
([../emu-gaps/2026-12-07-m18-program-regions.md](../emu-gaps/2026-12-07-m18-program-regions.md)).

## The chat's claims

**"littlefs takes at least one block per non-inline file."** True (measured above). On these
phones a block is 256 or 128 KiB, so a 2 KiB file costs 128–256 times its size.

**(a) "Each directory costs at least a metadata pair, any file that doesn't fit inline costs a
whole block; with many 1–10 KiB files capacity runs out fast (512 blocks ≈ 500 files)."**
True, and worse here: FW89 has 157 (EL71) and 317 (S75) blocks, 22 and 29 of them in use after
first boot. A directory costs 512 KiB on the EL71 and 256 KiB on the S75. With 1–10 KiB files the
EL71 is full after 128 files (272 KiB of flash per file) and the S75 after 281 (132 KiB per
file); with 100–4096-byte files after 154 and 347.

**The inline limit.** FW89 gets 1022 bytes: min(cache_size 1024, attr_max 1022, metadata_max/8
2048) (`lfs.c:4348-4358`). That is already littlefs v2's maximum: `LFS_ATTR_MAX` is limited to
1022 by the tag's 10-bit size field (`lfs.h:60-65`), so a bigger cache or `metadata_max` changes
nothing. lib/settings files (26 bytes for audio) are inline already; mediad's `library.idx` (1,197
bytes with 6 songs, growing with the library), `thumbs.pack` and the wallpaper are not and can't
be.

**(b) "Compaction is slow because the pair is rewritten whole and an erase takes about a second,
so set metadata_max to 4–8 KiB."** Half right. A compaction writes only the directory's live
entries, not the whole log, but it always erases a block, and that erase (1 s typical, up to 4 s)
is the cost. A smaller `metadata_max` compacts more often: 4 KiB means 0.200 erases per settings
update on the S75 against 0.048 now, and on the EL71 with the needed prog_size 1024 a full erase
per update. It also cuts the inline files a directory can hold (S75: 400 instead of 1,673). What
a big log costs is reading: every fetch rereads and checksums it, which is why FW89 set 16 KiB
(D28: in the emulator updates fell from 10 to 1.4 a second with whole-block logs). On hardware the
balance moves towards bigger logs, because the emulator's erases are free: at a quarter block,
the EL71 reads 174 KB and the S75 87 KB per update (an estimated 5–20 ms on NOR with the
checksums) and erases once per 16 and 42 updates.

Measured compaction: in the trace, 200 settings updates compacted twice per block of the
directory's pair (4 erases), on both phones; each is one block erase on hardware.

**Can a ~1 s erase stall the UI?** Yes. Writes to `/data` are synchronous in the caller:

- settings changed in the UI go through `sdk_ui.c` (`sys_store`, lines 608-613) →
  `settings_set_*` → `save()` → `safefile_replace()` (`lib/settings/src/settings.c:265-273`) in
  the UI thread; so does the wallpaper (`ui/appmgr/wallpaper.c:139-143`, a 153,616-byte file
  that takes a fresh block every time it is set);
- audiod saves the volume, equaliser and resume position (`services/audiod/src/service.c:79-95`,
  189, 210), powerd its settings (`services/powerd/src/powerd.c:281`), mediad the library index
  and thumbnails (`services/mediad/src/index_build.c:699-815`, `thumbs.c`), each in its own
  thread;
- the Files app copies in its own thread (`apps/files/fop.c:392`).

All of them share littlefs's mount lock (`lfs_vfs.c:567`) and the MTD lock (`fw89_data.c`), so
an erase in any writer blocks every `/data` user for that second, the UI thread included when it
reads or writes `/data`. Since littlefs erases when it allocates, a settings save stalls once
per 50 updates now in the emulator run (the 26-byte audio file; once per 21 for a 300-byte file in
the model), once per 4 on the EL71 with prog_size 1024 and 16 KiB, once per 16 with the
recommended 64 KiB; the wallpaper and every non-inline file write stall every time. Moving settings saves out of the UI thread (a writer
thread or a delayed save) would hide this from the UI; it doesn't remove it.

**(c) "lookahead_size in bytes should be at least block_count/8."** True, and FW89 has it: 64 B
covers 512 blocks; the EL71 needs 20 B and the S75 40 B. NuttX's default (0) would give
min(alignup(block_count, 64)/8, read_size) = 16 B, 128 blocks (`lfs_vfs.c:1702-1703`), which is
why FW89 sets it (`data.defconfig:21`).

**"Blocks are 256 KB, erased whole, written in any chunk."** On the S75 yes (128 KiB blocks). On
the EL71 the blocks are 256 KiB but programs are not "any chunk": see program regions above.

**"The Siemens FFS packs small files into big sectors."** Yes. The stock file system is a log of
records with an index per block and a spare block for reclaim; a file costs its records, not a
block. The stock fullflashes hold 548 files in 150 directories (14.7 MB; 204 files ≤ 1022 B, 101
of 1023–4096 B, 243 larger) on the EL71 and 709 files in 278 directories (20.7 MB; 313, 129 and
267) on the S75. In littlefs they would need at least 662 blocks (165.5 MiB) and 1,058 blocks
(132.3 MiB): four and three times the whole data region. In SmartFS's 1 KiB sectors they need
14.7 and 20.7 MiB.

## Flash geometries A and B

The chat listed two geometries:

- **A: Intel (0x0089) command set 0x0001, devices 880D and 881C.** That is exactly the S75's
  pair ([../hw/nor-flash.md](../hw/nor-flash.md) facts 2, 3), which bsp gives all boards that
  extend `include/siemens-sg2-x75.toml` (S75, SL75, C81, M81; SK65 and the Panasonic VS7 also have
  881C). FW89's driver handles it; certain.
- **B: AMD/Spansion (0x0001), command set 0x0002, ID 227E:2230:2200, two dies, PMB8876 1B11.**
  A MirrorBit part. The emulator has its CFI tables (`parts.c` `flash_0001_227e_2230_2200`), and
  bsp uses it for the CF75's second flash variant ("D1203 is Intel JZ48F4000L0YTQ0 (V1) or AMD
  (V2)", `bsp/lib/data/board/siemens-cf75.toml`) and the Panasonic 705P, but the CF75 is a
  PMB8875 board, so the PMB8876 phone in the chat isn't one bsp knows. Both stock firmwares
  (EL71v45 at A12E0C84, S75v40lg1 at A13A4368) carry the same table of supported flash IDs, and
  0001:227E2230 is in it, with Intel, ST and Samsung parts
  ([../hw/nor-flash.md](../hw/nor-flash.md) fact 20): SGOLD2 phones with this flash exist and the
  stock firmware supports them. Which model the chat's phone is, is not established.

**FW89 can't run on geometry B.** `hal/src/cfi/cfi.c` accepts only command sets 0x0001 and
0x0200 (`read_query`, lines 253-255): on a test board with the Spansion part (an EL71 with
FLASH0 replaced, `tmp/` only) FW89 boots but `/data` stops at `data: FAIL probe no CFI flash`. Supporting it would need an AMD command-set driver (0x0002:
unlock cycles, write-to-buffer 0x25/0x29, sector erase 0x30, DQ6/DQ7 polling), and the boot
code's burst set-up writes an Intel/ST read-configuration register (`FLASH_RCR` 0x5003 with
commands 0x60/0x03, `hal/src/boot/ebu.c:49-60`, 114-119, 176) that a Spansion chip doesn't have.
Where a second die would sit is not established; the EL71's package already routes a second
flash enable, F2_CE, to CS2 ([../hw/board-el71.md](../hw/board-el71.md) fact 61), which fits an
EL71 variant with two 256 Mbit Spansion dies. The owner can identify his phones' chips without risk with bsp's
`examples/flash_info` (a RAM boot that only reads CFI).

## Alternatives to littlefs

### SmartFS

NuttX's SMART MTD layer (`drivers/mtd/smart.c`, Apache-2.0) with SmartFS on top
(`fs/smartfs`), designed for NOR: the flash is cut into logical sectors, mapped to physical
sectors through a table in RAM, written copy-on-write.

- **Sector size**: a Kconfig option (default 1 KiB), at most 256 sectors per erase block and 65,536
  in all (`smart.c:1119-1215`): 1 KiB sectors work on both phones (EL71 40,192 sectors, S75
  40,576); 256 KiB / 512 B would be too many per block.
- **Per file**: a 40-byte directory entry (with 32-byte names) and ⌈size / 1014⌉ sectors, at
  least one (a sector carries a 5-byte header and a 5-byte chain header). **Per directory**: an
  entry and one sector (25 entries each).
- **RAM**: 2 bytes per sector for the map plus 2 per erase block, about 80 KiB on either phone,
  1 KiB of buffer per open file; `MTD_SMART_MINIMIZE_RAM` trades it for a cache.
- **Wear levelling** (`MTD_SMART_WEAR_LEVEL`, default on): 4-bit wear counts per block in the
  format sector; static data is moved off little-worn blocks.
- **Power loss**: a new copy of a sector is written before the old one is released; at mount the
  higher sequence number wins. Without CRC (the default) a sector is committed by programming
  its status byte again after the data; with `MTD_SMART_ENABLE_CRC` (CRC-8 or CRC-16, help text:
  "increased sector relocation and increased erase block erasures") it is written committed in
  one program, but releases still program the old sector's status byte in place
  (`smart.c:3383-3460`, `5445`). Directory entries are updated in place without CRC. Fitbit, who
  shipped SmartFS on NOR, added a check that "corrupted files are removed at boot-up (power
  loss/crashes)" (NuttX conference 2020, "A bit of SmartFS talk"); NuttX has it as
  `MTD_SMART_FSCK`. littlefs instead guarantees the last committed state.
- **Known issues** (apache/nuttx): fixed a "fatal bug about sector writing after seek" (#16518,
  2025-06) and file-size corruption with `O_TRUNC` (#5257, 2022) and overwrite (#1442, 2020); open:
  no `.`/`..` entries (#1539), not SMP-safe (#13856, irrelevant here). None about power loss or
  garbage collection.
- **Stalls**: garbage collection runs inside the write that runs out of free sectors: it moves
  the live sectors of the block with most released ones and erases it, about 1–1.5 s on hardware
  per collected block. Formatting erases the whole region: 157 erases (EL71) or 323 (S75), 2.5–5.5
  minutes at the typical time, so it would be done by the image tool, not at first boot.
- **Mount**: reads the 5-byte header of every sector, about 40,000 reads; an estimated 0.1–0.3 s
  on hardware (not measured).

**Trial** (`smartfs-trial.patch`: the EL71 debug build with `CONFIG_FS_SMARTFS`,
`MTD_SMART_SECTOR_SIZE=1024`, `SMARTFS_MAXNAMLEN=32`, wear levelling, and `fw89_data.c` mounting
SmartFS on the same MTD, formatting it when the mount fails; never merged). FW89 ran the whole
scenario unchanged: settings, wallpaper, library, playback, the copy, the files.

| Phase | 1 KiB sectors in use after | Erases | Programs (bytes) | Refused (EL71 rules) |
|---|---|---|---|---|
| first boot (with format) | 505 | 157 (format) | 367 (94,480) | 103 |
| 20 settings updates | 506 | 0 | 254 (43,088) | 135 |
| wallpaper | 658 | 0 | 614 (163,584) | 157 |
| library rescan | 658 | 0 | 21 (4,560) | 9 |
| 120 s playback | 660 | 0 | 214 (32,128) | 124 |
| 3,000,000-byte file | 3,620 | 0 | 17,688 (3,253,728) | 8,775 |
| 2 files in /data/apps | 3,624 | 0 | 20 (2,448) | 9 |
| 200 small files | **4,128: all 200 (399,772 B) in 504 sectors** | 0 | 3,604 (468,128) | 1,486 |
| 200 settings updates | 3,624 | 0 | 2,600 (460,800) | 1,400 |

SmartFS stored the small files in 504 KiB against littlefs's 20 MiB (S75) and erased nothing
after the format, since nothing needed collecting yet. It programs more (2.3 KB per settings
update against 320 bytes) and programs words again: 101,420 words in the run, 98,591 of them with
the same value. On the EL71 that is fatal: 12,198 programs would be refused, among them nearly
every sector of the copy, whose header goes in first (control mode) and its data after (B
halves). Making SMART fit object mode would mean a different on-flash format (status kept outside
the sectors, each sector written once whole): a fork of a 6,500-line driver for FW89 to
maintain. On the S75 the in-place updates are what the stock firmware does too (2,800 words
programmed again in its first minute); this trial didn't run the power-cut test.

### JFFS2

- **Licence.** Linux's `fs/jffs2/LICENCE` (Red Hat and others, 2001–2007): GPL "either version 2
  or (at your option) any later version", with the eCos-style exception that linking the files
  into a work does "not by themselves cause the resulting work to be covered by the GNU General
  Public License", though their source must stay available. eCos's JFFS2 is the same code under
  the same dual licence according to its author; its file wasn't fetched here. Under AGENTS.md
  that is GPLv2-or-later code, allowed only when nothing permissive exists and the owner agrees;
  littlefs (BSD-3-Clause) and SmartFS (Apache-2.0) are permissive, so JFFS2 is out unless the
  owner decides otherwise. The Linux kernel helpers it is written against (lists, rbtree, CRC,
  compressors) carry Linux's own licences, partly GPLv2-only, and would have to be replaced.
- **No NuttX port** (`third_party/nuttx/fs` has none). Porting means taking Linux's or eCos's
  JFFS2 (both written against Linux kernel interfaces), writing NuttX VFS glue, a garbage-collection
  thread and an MTD adapter, and replacing the GPLv2-only helpers: several thousand lines kept in
  step with nobody.
- **Small files**: node-based, no block per file: a file costs an inode node (68-byte header plus
  data, optionally compressed) and a directory-entry node (40 bytes plus the name).
- **The EL71's regions**: Linux already handles them: with `writesize` 1 KiB and no
  `MTD_BIT_WRITEABLE` JFFS2 buffers writes per region and never marks nodes obsolete in place
  (`jffs2_nor_wbuf_flash`, `jffs2_can_mark_obsolete`, `fs/jffs2/os-linux.h`). Each sync then pads
  to 1 KiB.
- **Mount**: scans every node header in the region and, before the first garbage collection,
  checks every node's data CRC: for a full 39 MiB region in the order of 1–3 s at an assumed
  20–40 MB/s NOR read rate (not measured); summaries (`CONFIG_JFFS2_SUMMARY`) shorten it.
- **RAM**: 8–12 bytes per node, about 24 per file, plus directory entries when read: some
  hundred KiB for thousands of files, fine with 16 MiB.
- **GC and wear**: a background thread collects; it keeps about five erase blocks in reserve
  (1.25 MiB on the EL71) and picks blocks partly at random, which levels wear.
- **Power loss**: every node has CRCs; the log is safe by design and well proven in Linux.

### SPIFFS, NXFFS, mnemofs

- **SPIFFS** (NuttX's port, BSD-3-Clause; upstream 0.3.7 from 2017, unmaintained): no directories
  ("produces a flat structure", `fs/spiffs/README-spiffs.md`), a scan of the whole medium at mount
  and page flags cleared in place. No.
- **NXFFS**: no directories, one file open for writing, no append, no `O_RDWR`, and its own
  documentation warns that a power cut while it reorganises the flash can damage the file system
  (`Documentation/components/filesystem/nxffs.rst`). No.
- **mnemofs**: "a NAND Flash File System". No.

### littlefs upstream

v2.11.3 (2026-03-25) is the latest release and the one FW89 uses; v2.11.1–v2.11.3's notes say
littlefs 3 is "in-progress, unstable" with a planned on-disk format break. No release changes the
1022-byte inline limit or the block-per-file rule.

### A flash translation layer under littlefs (not tried)

NuttX has two FTLs that present the NOR as a block device of small sectors: `drivers/mtd/dhara.c`
(glue Apache-2.0; dhara itself is MIT and is downloaded at build) and `drivers/mtd/nvblk.c`. With
littlefs on top, a littlefs block could be 2–4 KiB, so a small file would cost 2–4 KiB and a
directory 4–8 KiB. dhara writes each page once and never in place, which fits the EL71's object
mode exactly if a page is one 1 KiB region. The costs: two logs on top of each other (more
programs and erases), dhara's journal metadata (about one page in eight with 1 KiB pages) and RAM
for its caches. It keeps littlefs (D8) and its power-loss guarantees. Untested; this is the
follow-up spike's first candidate.

### Comparison

| | littlefs as now | littlefs tuned (EL71 prog 1024; metadata_max ¼ block) | SmartFS | JFFS2 | SPIFFS / NXFFS |
|---|---|---|---|---|---|
| Licence | BSD-3 | BSD-3 | Apache-2.0 | GPLv2+ with exception | BSD-3 / Apache-2.0 |
| In NuttX | yes | yes | yes | no | yes |
| Directories | yes | yes | yes | yes | no |
| A 2 KiB file costs | 256 / 128 KiB | 256 / 128 KiB | 2 KiB | ~2.2 KiB (EL71: padded to 1 KiB per sync) | |
| A directory costs | 512 / 256 KiB | 512 / 256 KiB | 1 KiB | ~120 B | |
| 200 files of 100–4096 B | EL71 doesn't fit; S75 20 MiB | same | 504 KiB (measured) | about 0.5 MiB (estimate) | |
| Stock file set (EL71 / S75) | 165 / 132 MiB | same | 14.7 / 20.7 MiB | about the same as SmartFS | |
| EL71 program regions | broken (1,390 refused) | **kept** (0 in the model) | broken (12,198 refused) | kept (Linux) | broken |
| Power loss | guaranteed, tested (20/20 cuts) | same | weaker, untested here | guaranteed | weak |
| Erase stalls in the writer | every non-inline file; settings 1 per 50 | settings 1 per 16 (EL71) / 42 (S75) | at garbage collection | in a GC thread | |
| Mount | reads the root; first allocation reads the tree | same | ~40,000 header reads | full scan, ~1–3 s | full scan |
| RAM | ~3 KiB + 1 KiB per open file | same | ~80 KiB + 1 KiB per open file | ~0.1–0.2 MiB | |
| Work | none | two settings and mklfs | mount glue; EL71 needs a fork | a port | — |

## Recommendation

For v1:

1. **EL71: prog_size 1024** (`CONFIG_FS_LITTLEFS_PROGRAM_SIZE_FACTOR=64`, EL71 only, and the
   same in `tools/mklfs`). Without it `/data` fails on the first real EL71 that boots from flash.
   0 refused programs in the host model.
2. **metadata_max a quarter block**: EL71 64 KiB, S75 32 KiB (both 16 KiB now). Model: a
   settings save erases once per 16 (EL71) and 42 (S75) updates instead of once per 4 (EL71 with
   prog_size 1024 and 16 KiB) and 21 (S75 now; 300-byte file); inline files per `/data` 2,741 and 3,675 instead of
   651 and 1,673; 174 and 87 KB read per update. Confirm the update rate on hardware (below);
   if reading turns out to dominate, 32 KiB on the EL71 halves the reads and doubles the erases.
3. **Keep `lookahead_size` 64.**
4. **Save settings outside the UI thread**, so a 1–4 s erase doesn't freeze the screen.
5. **Small user files**: littlefs on the raw NOR can't hold them (128 and 281 files of 1–10 KiB),
   and the owner ruled out packing. Run a follow-up spike before `/data` is opened to user files:
   littlefs on dhara with 2–4 KiB blocks against SmartFS forked for the EL71's regions, both
   through `test/emu/nor_data.py`'s power-cut test, `nortrace.py`'s region replay and the 200-file
   scenario. On the S75 alone, stock SmartFS would already do (504 KiB for the 200 files) at
   weaker power-loss safety. JFFS2 only if the owner accepts GPLv2-or-later code and a port.
6. **Geometry B**: not supported; the owner can identify his phones' chips with bsp's
   `examples/flash_info`.

These change `data.defconfig` and D28's 16 KiB, so they need the owner's decision; this branch
changes neither.

## What needs hardware

- That the EL71 really refuses the programs the replay marks (a RAM-booted test that programs a
  region twice in a spare block of the data region, and reads SR).
- Erase and program times, and the settings update rate with metadata_max 16, 32 and 64 KiB.
- The NOR read rate (for the mount and log-reading estimates above).
- Which chip each of the owner's phones has (`flash_info`).

## Problems found

- `doc/hw/nor-flash.md`'s parameter table says small program units "cost nothing" because the
  write buffer takes any word count; on the EL71 the program regions make that wrong (fact 16–18).
- `doc/architecture.md`, "Storage", says command set 0001 on both phones; the EL71's is 0x0200.
- The emulator models neither program regions nor operation times, so FW89's own /data
  acceptance test (`test/emu/nor_data.py`) can't catch either problem.

## Evidence

```sh
export FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin FW89_FULLFLASH_S75=/workspace/fullflashes/S75v40lg1.bin
A=doc/spikes/S-lfs-block-size.assets
# the scenario with the NOR trace, per phone (about 15 min each)
python3 tools/fw89.py flash --board el71 --debug && cp build/el71-debug/flash.bin tmp/lfs/flash-el71.bin
python3 $A/measure.py --board el71 --out tmp/lfs/el71 --flash tmp/lfs/flash-el71.bin
python3 $A/nortrace.py --board el71 --marks tmp/lfs/el71/marks.json tmp/lfs/el71/trace.log
# stock traffic for the replay (original fullflash, read-only, no --rw)
python3 tools/emu/emu.py start stock-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" \
    --trace 'FLASH*' --trace-time            # stop after about 60 s
python3 $A/nortrace.py --board el71 --whole build/run/stock-el71/trace.log
# the host model
cc -O2 -DLFS_NO_DEBUG -DLFS_NO_WARN -DLFS_NO_ERROR -DLFS_NAME_MAX=32 -DLFS_ATTR_MAX=1022 \
   -I third_party/littlefs $A/lfsmodel.c third_party/littlefs/lfs.c third_party/littlefs/lfs_util.c \
   -o tmp/lfsmodel
tmp/lfsmodel 262144 157 1024 1024 65536 1 set 1 300 2000      # EL71, prog 1024, 64 KiB
tmp/lfsmodel 131072 317 16 1024 16384 0 fill 4 1024 10240     # S75 as now, 1-10 KiB files
# SmartFS: apply the trial to a scratch checkout, then the same scenario
git apply $A/smartfs-trial.patch && python3 tools/fw89.py build --board el71 --debug
python3 tools/fw89.py flash --board el71 --debug --no-samples
```
