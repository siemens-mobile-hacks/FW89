# S-sieffs-data-fs: sieffs against the `/data` report's findings

*Agent, 2026-12-09. The question: does the sieffs driver (`third_party/sieffs`, D57), as `/data`
in FW89, answer the problems the report `/data in FW89: littlefs, NOR write rules and the
alternatives` (S-lfs-block-size, D54) found with littlefs? Measured as that report measured: its
own scenario and tools in the emulator, with the NOR trace (`--trace 'FLASH*'`).*

    tools/fw89.py build --board B --data-fs sieffs --debug
    tools/fw89.py flash --board B --data-fs sieffs --debug --out build/sieffs-B.bin
    .venv/bin/python doc/spikes/S-lfs-block-size.assets/measure.py --board B \
        --flash build/sieffs-B.bin --out build/measure-sieffs-B --play 120 --settings 200
    .venv/bin/python doc/spikes/S-lfs-block-size.assets/nortrace.py \
        build/measure-sieffs-B/trace.log --board B --marks build/measure-sieffs-B/marks.json

The littlefs columns are the report's. sieffs here is one volume over the whole data region,
formatted on the host; the emulator executes programs and erases at once, so counts, not times.

## 1. The EL71's program regions

The report's finding: littlefs with prog_size 16 makes 1,390 writes a real EL71 would refuse.
sieffs on the EL71, whole scenario: **88,240 programs, 0 refused** by the report's replay
(nortrace.py: 83,131 in control mode, 5,109 first programs of a region, each aligned at the
region's first byte; none of its refused categories) and by the driver's own replay
(`tools/trace-ops.py rules` in the sieffs repository). The layout is the reason, as the report
says of the stock one: index entries and small records in the A halves, data in whole 1 KiB
regions programmed once. The driver's host simulator enforces the same rules over its tests.

## 2. The scenario, phase by phase

EL71 (157 blocks of 256 KiB). "Blocks" is `fw89 fs df` after the phase.

| Phase | littlefs: erases / programs (bytes) / refused | sieffs: erases / programs (bytes) | Blocks |
|---|---|---|---|
| first boot (samples) | 7 / 139 (127,008) / 12 | 0 / 605 (100,896) | 6 |
| 20 volume changes | 0 / 80 (4,448) / 76 | 0 / 577 (15,504) | 6 |
| wallpaper, 153,616 B | 1 / 154 (153,760) / 3 | 0 / 937 (167,840) | 7 |
| rescan | 2 / 8 (4,016) / 4 | 0 / 36 (4,688) | 7 |
| 120 s playback | 0 / 56 (8,256) / 48 | 0 / 1,308 (75,872) | 7 |
| 3,000,000 B file | 12 / 2,932 (3,000,160) / 2 | 0 / **83,770 (10,641,504)** | 19 |
| 2 app files | 2 / 9 (2,368) / 6 | 0 / 86 (8,800) | 19 |
| 200 files of 100–4096 B | 116 / 822 (314,656) / 456; **full after 150** | 0 / 13,868 (1,451,520); all 200 | 21 |
| 200 volume changes | 4 / 846 (64,128) / 783 | 0 / 5,806 (181,536) | 19 |

S75 (317 blocks of 128 KiB; no regions on its chips):

| Phase | littlefs: erases / programs (bytes) | sieffs: erases / programs (bytes) | Blocks |
|---|---|---|---|
| first boot | 7 / 495 (31,136) | 0 / 768 (38,112) | 12 |
| 20 volume changes | 0 / 121 (4,448) | 0 / 632 (13,056) | 12 |
| wallpaper | 1 / 731 (46,624) | 0 / 1,391 (74,512) | 12 |
| rescan | 2 / 66 (4,016) | 0 / 128 (6,352) | 12 |
| 120 s playback | 0 / 172 (8,896) | 0 / 1,787 (53,408) | 12 |
| 3,000,000 B file | 23 / 46,881 (3,000,256) | 0 / **236,440 (11,260,944)** | 35 |
| 2 app files | 2 / 41 (2,368) | 0 / 190 (8,176) | 35 |
| 200 files of 100–4096 B | 162 / 7,140 (424,416); 160 blocks | 0 / 32,085 (1,410,416) | 39 |
| 200 volume changes | 4 / 1,575 (64,128) | 0 / 6,478 (140,064) | 35 |

## 3. The report's issues, one by one

- **A file over 1022 bytes takes a whole erase block; a directory two.** With sieffs a file costs
  its records: the 200 small files took two blocks on the EL71 (505 KiB on the host's exact
  count) and four on the S75 (443 KiB), against littlefs's 20 MiB on the S75 and not fitting on
  the EL71. A directory is one 30-byte header record and 256 bytes per 32 entries.
- **The EL71 is full after 128 files of 1–10 KiB, the S75 after 281.** On a blank volume of the
  data region's size (host, the driver itself): the EL71's 157 blocks hold 30,909 files of
  1 KiB, 11,419 of 3 KiB or 3,595 of 10 KiB; the S75's 317 blocks 31,768, 12,550 and 3,853.
  In FW89 the record index is sized for 128 records a block (24,576 on the EL71), which caps it
  at about 8,000–12,000 small files; `CONFIG_FS_SIEFFS_RECORDS_PER_BLOCK` raises it.
- **Erase stalls (about 1 s, up to 4 s on hardware), settings save once in 50.** No phase of
  the scenario erased one block: sieffs erases only to reclaim a block when no block has room,
  and, once, to format a blank region at first boot (157 erases on the EL71, then never; a
  `--data-stock` phone is never formatted). A reclaim happens inside the write that needs room,
  as the stock firmware's does, not in a background thread.
- **Power loss.** FW89's power-cut step (8 files rewritten round-robin, the settings saved
  through safefile's .tmp and rename, the VM stopped at a random moment): 20 cuts of 20 on each board,
  every file old or new after every cut, the settings never the defaults, the volume mounted
  without formatting. The driver's host test cuts after every one of 300 flash operations of a
  script. One cut case found and fixed this way: a cut between a rename's new header and its new
  entry left a file listed but not openable (`sieffs/doc/differences.md`).
- **The stock file system's weaknesses** (the report, section 10): cleanup of every block with
  deleted records at boot, minutes of erasing, and a crash when no spare block is left. sieffs
  does nothing at boot and reserves a block's worth of capacity; a volume filled to the end
  refuses the file that does not fit and stays mounted.
- **The report's littlefs settings** (prog_size, metadata_max, lookahead) do not apply.

## 4. The stock firmware, the same files

The stock firmware of each phone, in the emulator on a copy of its dump, with the NOR trace; the
files pushed over OBEX with sieobex into `Data:/Misc`, the trace cut at each phase. FFS_0 only
(the stock firmware also writes FFS_1 at boot and from time to time). Not the same as the tables
above in three ways: the stock `FFS_0` is 71 blocks on the EL71 and 222 on the S75 where the
sieffs volume is 157 and 317; the files arrive as one OBEX stream, where FW89 writes its own
loop; and the sieffs rows for the rewrites are the report's volume changes (the playback position
and the settings), not 200 rewrites of one 300-byte file.

| Phase | Stock EL71: erases / programs (bytes) | sieffs EL71 | Stock S75 | sieffs S75 |
|---|---|---|---|---|
| boot on the dump | 0 / 2,442 (176,186); 1 block erased 20 s later, 1,735 programs | nothing at mount | 1 / 1,597 (213,350) | nothing at mount |
| wallpaper, 153,616 B | 0 / 1,835 (168,264) | 0 / 937 (167,840) | 1 / 1,153 (161,938) | 0 / 1,391 (74,512) |
| 3,000,000 B file | 1 / **48,402 (3,680,548)** | 0 / 83,770 (10,641,504) | 25 / **25,265 (3,269,614)** | 0 / 236,440 (11,260,944) |
| 2 app files | 0 / 75 (3,544) | 0 / 86 (8,800) | 0 / 44 (2,784) | 0 / 190 (8,176) |
| 200 files of 100–4096 B | 0 / 13,116 (560,592) | 0 / 13,868 (1,451,520) | 4 / 9,329 (606,876) | 0 / 32,085 (1,410,416) |
| 200 rewrites of a 300 B file | 1 / 7,248 (295,990) | see above | 1 / 3,578 (92,822) | see above |
| all of it removed | 18 / 18,663 (695,412) | nothing written | 0 / 4,783 (19,408) | nothing written |

- **A big file costs the stock firmware a third of the bytes it costs sieffs**, and on the S75 a
  ninth of the programs (25,265 against 236,440; 3.3 against 11.3 MB), on the EL71 a little over
  half (48,402 against 83,770; 3.7 against 10.6 MB). The stock firmware writes a third more than
  the file's bytes on the EL71 and a tenth more on the S75. sieffs rewrites each piece of a file
  as a new record with its entry, and the header at every update, where the stock firmware
  appends its 2048-byte records in three programs each. This is the widest gap found here; the
  write path is what to work on next.
- **The 200 small files take about the same number of programs** on the EL71 (13,116 and 13,868)
  and fewer bytes on the stock side (560 KB against 1,451 KB); on the S75 the stock firmware
  needs 9,329 programs against 32,085.
- **The stock firmware erases while it writes**: 25 blocks for the 3 MB file on the S75, 4 for the
  small files, where sieffs had room in hand and erased nothing. It reclaims when a block is full
  rather than filling the volume first.
- **Free space as the phones tell it.** The stock EL71 reports 17,573,880 B and 6,435,064 B free on
  its dump, the stock S75 27,085,295 and 8,747,819: the driver's `statvfs` now gives the same to
  the byte (`sieffs/doc/stock-ffs.md`, F13). The stock firmware counts a deleted file as free at
  once: after the removal on the S75 free space is exactly what it was, with no erase; on the
  EL71 45,772 B less, after 18 blocks erased.
- **First boot on an empty FFS_0.** The stock firmware formats every block and builds its tree:
  EL71 71 erases, 6,825 programs (419,838 B), done 10.3 s after reset, 251,764 B in use; S75 228
  erases, 4,186 programs (210,206 B), 225,702 B in use. sieffs formats once (157 and 317 erases)
  and keeps an empty root; its first-boot row above is FW89's own files.
- **Boot on a filled disk** costs the stock firmware 1,600 to 2,400 programs in its first
  seconds, and a block now and then; sieffs reads at mount and writes nothing.
- Not comparable: the OBEX transfer itself ran at 10 KB/s (the 3 MB file in 4 min 44 s), which is
  the emulator's serial link and not the file system's speed.

## 5. What is worse than littlefs, or not known

- **Many small programs.** Every record is written in the stock's order of five programs, and
  a write into a file rewrites the pieces it touches and the header: the 3 MB copy is 83,770
  programs of 10.6 MB on the EL71 (littlefs: 2,932 of 3.0 MB; the stock firmware: 48,402 of
  3.7 MB), 236,440 of 11.3 MB on the S75 (stock: 25,265 of 3.3 MB).
  The bytes are 3.5 times the file's; the time on hardware is not measured (a word program is
  64 µs and a full write buffer 2 ms by the CFI tables on the EL71, so most of it is command
  overhead). The playback position saved every 30 s costs 1,308 programs where littlefs takes 56.
- **Reclaims** were not reached by the scenario (nothing erased): a full volume's reclaim cost
  on hardware is unmeasured, and there is no wear levelling beyond the stock's (the least
  erased block is reclaimed first).
- **Mount** reads every block's index entries once: not timed here, the emulator traces no
  reads.
- **Nothing on real hardware**, as for littlefs in the report.
