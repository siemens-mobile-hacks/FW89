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

## 4. What is worse than littlefs, or not known

- **Many small programs.** Every record is written in the stock's order of five programs, and
  a write into a file rewrites the pieces it touches and the header: the 3 MB copy is 83,770
  programs of 10.6 MB on the EL71 (littlefs: 2,932 of 3.0 MB), 236,440 of 11.3 MB on the S75.
  The bytes are 3.5 times the file's; the time on hardware is not measured (a word program is
  64 µs and a full write buffer 2 ms by the CFI tables on the EL71, so most of it is command
  overhead). The playback position saved every 30 s costs 1,308 programs where littlefs takes 56.
- **Reclaims** were not reached by the scenario (nothing erased): a full volume's reclaim cost
  on hardware is unmeasured, and there is no wear levelling beyond the stock's (the least
  erased block is reclaimed first).
- **Mount** reads every block's index entries once: not timed here, the emulator traces no
  reads.
- **Nothing on real hardware**, as for littlefs in the report.
