# S-sieffs-data-fs: sieffs against the `/data` report's findings

*History: written while sieffs was a build option beside littlefs; since D68 it is the only file system on `/data`, and `--data-fs` and `--data-stock` are gone. The findings stand as the record.*

*Agent, 2026-12-09. The question: does the sieffs driver (`third_party/sieffs`, D67), as `/data`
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
sieffs on the EL71, whole scenario: **31,697 programs, 0 refused** by the report's replay
(nortrace.py: 28,133 in control mode, 3,564 first programs of a region, each aligned at the
region's first byte; none of its refused categories) and by the driver's own replay
(`tools/trace-ops.py rules` in the sieffs repository). The layout is the reason, as the report
says of the stock one: index entries and small records in the A halves, data in whole 1 KiB
regions programmed once. The driver's host simulator enforces the same rules over its tests.

## 2. The scenario, phase by phase

EL71 (146 blocks of 256 KiB in use of 157; the rest stays in hand). "Blocks" is `fw89 fs df` after the phase.

| Phase | littlefs: erases / programs (bytes) / refused | sieffs: erases / programs (bytes) | Blocks |
|---|---|---|---|
| first boot (samples) | 7 / 139 (127,008) / 12 | 0 / 566 (98,000) | 7 |
| 20 volume changes | 0 / 80 (4,448) / 76 | 0 / 577 (15,504) | 7 |
| wallpaper, 153,616 B | 1 / 154 (153,760) / 3 | 0 / 926 (167,520) | 7 |
| rescan | 2 / 8 (4,016) / 4 | 0 / 36 (4,688) | 7 |
| 120 s playback | 0 / 56 (8,256) / 48 | 0 / 362 (12,928) | 7 |
| 3,000,000 B file | 12 / 2,932 (3,000,160) / 2 | 0 / **17,586 (3,258,080)** | 19 |
| 2 app files | 2 / 9 (2,368) / 6 | 0 / 47 (3,936) | 19 |
| 200 files of 100–4096 B | 116 / 822 (314,656) / 456; **full after 150** | 0 / 5,791 (552,896); all 200 | 21 |
| 200 volume changes | 4 / 846 (64,128) / 783 | 0 / 5,806 (181,536) | 19 |

S75 (295 blocks of 128 KiB in use of 317; no regions on its chips). One operation is one
write-buffer load of its chip, 32 words:

| Phase | littlefs: erases / programs (bytes) | sieffs: erases / programs (bytes) | Blocks |
|---|---|---|---|
| first boot | 7 / 495 (31,136) | 0 / 548 (26,320) | 11 |
| 20 volume changes | 0 / 121 (4,448) | 0 / 632 (13,040) | 11 |
| wallpaper | 1 / 731 (46,624) | 0 / 1,002 (51,264) | 12 |
| rescan | 2 / 66 (4,016) | 0 / 95 (4,560) | 12 |
| 120 s playback | 0 / 172 (8,896) | 0 / 505 (12,336) | 12 |
| 3,000,000 B file | 23 / 46,881 (3,000,256) | 0 / **63,128 (3,253,264)** | 35 |
| 2 app files | 2 / 41 (2,368) | 0 / 83 (3,168) | 35 |
| 200 files of 100–4096 B | 162 / 7,140 (424,416); 160 blocks | 0 / 12,076 (507,664); all 200 | 38 |
| 200 volume changes | 4 / 1,575 (64,128) | 0 / 6,524 (142,704) | 35 |

An operation is one write-buffer load of the chip, or one single-word program: what
`nortrace.py` counts, and what the stock firmware is counted in below. The driver writes whole
pieces whatever the size of the calls (`sieffs/doc/differences.md`, W3), so these figures do not
depend on how the application writes: before that, a file copied in 512 byte calls cost a record
a call (the 3 MB file 83,770 on the EL71, 236,440 on the S75).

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
  reclaims nothing at boot (its mount writes only what the stock firmware's would after a cut of
  power) and reserves a block's worth of capacity; a volume filled to the end
  refuses the file that does not fit and stays mounted.
- **The report's littlefs settings** (prog_size, metadata_max, lookahead) do not apply.

## 4. The stock firmware, the same files

The stock firmware of each phone, in the emulator on a copy of its dump, with the NOR trace; the
files pushed over OBEX with sieobex into `Data:/Misc`, the trace cut at each phase. FFS_0 only
(the stock firmware also writes FFS_1 at boot and from time to time). One operation is one
write-buffer load (32 words on the S75's chip, up to 512 on the EL71's) or one single-word
program, as in section 2. Not the same as the tables above in three ways: the stock `FFS_0` is
71 blocks on the EL71 and 222 on the S75 where the sieffs volume is 157 and 317; the files
arrive as one OBEX stream, where FW89 writes its own loop; and two rows have no phase in
FW89's scenario, so the driver's figures for them are from the driver itself on a host simulator
of the stock `FFS_0`'s size (`sieffs` `tests`).

| Phase | Stock EL71: erases / operations | Driver EL71 | Stock S75: erases / operations | Driver S75 |
|---|---|---|---|---|
| boot on the dump | 1 / 3,827 | 0 / 566 | 1 / 10,602 | 0 / 548 |
| wallpaper, 153,616 B | 0 / 1,962 | 0 / 926 | 1 / 3,598 | 0 / 1,002 |
| 3,000,000 B file | 1 / **51,075** | 0 / 17,586 | 25 / **74,150** | 0 / 63,128 |
| 2 app files | 0 / 77 | 0 / 47 | 0 / 86 | 0 / 83 |
| 200 files of 100–4096 B | 0 / 13,586 | 0 / 5,791 | 4 / 18,541 | 0 / 12,076 |
| 200 rewrites of a 300 B file | 1 / 7,433 | 0 / 1,217 | 1 / 4,736 | 0 / 1,217 |
| all of it removed | 18 / 19,204 | 0 / 3,903 | 0 / 5,089 | 0 / 3,903 |

- **The driver writes less than the stock firmware in every phase, on both phones**: a third of
  its operations for the 3 MB file on the EL71, 85 % on the S75. The data of a 2,048 byte record
  is 32 write-buffer loads to both; the stock firmware spends about 19 more a piece on the
  record's entry, its part and the records above them, the driver 11.
- **The firmware holds its header back too** (`sieffs/doc/stock-ffs.md`, W3): the header of the
  3 MB file is written 89 times while it is written, about once per 16 pieces, not once per
  request; the driver writes it once per open file.
- **The stock firmware erases while it writes**: 25 blocks for the 3 MB file on the S75, 4 for
  the small files, where sieffs had room in hand and erased nothing. It reclaims when a block
  is full rather than filling the volume first.
- **Free space as the phones tell it.** The stock EL71 reports 17,573,880 B and 6,435,064 B free on
  its dump, the stock S75 27,085,295 and 8,747,819: the driver's `statvfs` gives the same to
  the byte (`sieffs/doc/stock-ffs.md`, F13). The stock firmware counts a deleted file as free at
  once: after the removal on the S75 free space is exactly what it was, with no erase; on the
  EL71 45,772 B less, after 18 blocks erased.
- **First boot on an empty FFS_0.** The stock firmware formats every block and builds its tree:
  EL71 71 erases, 6,825 write-buffer loads, done 10.3 s after reset, 251,764 B in use; S75 228
  erases, 4,186 write-buffer loads, 225,702 B in use. sieffs formats once (157 and 317 erases)
  and keeps an empty root; its first-boot row above is FW89's own files.
- **Boot on a filled disk** costs the stock firmware thousands of operations in its first
  seconds (3,827 on the EL71, 10,602 on the S75: its cleanup of blocks with deleted records),
  and a block now and then; sieffs reads at mount and writes nothing unless a cut of power left something to repair.
- Not comparable: the OBEX transfer itself ran at 10 KB/s (the 3 MB file in 4 min 44 s), which is
  the emulator's serial link and not the file system's speed.

(A first count of the stock firmware's operations, in an earlier revision of this document, took
a merged write of a record for one operation: 48,402 for the 3 MB file on the EL71 and 25,265 on
the S75. The figures above are the write-buffer loads, the unit the driver is counted in.)

## 5. The stock firmware on what the driver wrote

*2026-12-10, sieffs 079a6a9.* Each phone's stock firmware in the emulator, on a copy of its own
dump, with the driver's test tree of 70 files (empty files, 100 B, the 1 KiB boundaries, a
100-unit name, nested directories, 40 files in one directory) put on `FFS_0` by the driver
first; files compared over OBEX with sieobex.

| | EL71 (v45) | S75 (v40) |
|---|---|---|
| driver writes, firmware lists and hands out | 70 of 70 identical | 70 of 70 identical |
| firmware pushes, replaces, deletes; driver reads all three volumes | 710 of 710 identical | 772 of 772 identical |
| listings, driver against firmware | same, plus `/System/Dex/inbox.lst` (the firmware does not hand it out) | same, plus the same file |
| free space, firmware's answer against `statvfs` | 17,573,880 / 1,484,836, then 2,111,436 after its writes: equal | 27,085,295 / 7,223,469: equal (not re-read after its writes) |
| firmware reclaims on blocks the driver reclaimed | yes: 7 blocks erased by the firmware | not measured |

The firmware's own writes went into directories the driver made, including a replace of a
driver-written file; only `/Cache/Browser` refused a delete (the firmware holds it).

Two driver bugs were found this way and fixed before the table: a used disk (the S75's, full to
the last slot of every block) took about 1 MB and then no more, as a reclaim had nowhere to move
a block's records (one block is now kept empty, as the firmware keeps its spare); and a record
whose placing ran a reclaim was written with the bytes the reclaim moved (about every second
small file on the S75). With them fixed, `nor_data.py --data-fs sieffs` passes on both boards
and the figures of sections 2 and 4 are unchanged.

**Power cuts.** 49 images, each a cut after one of the first flash operations of a new file, a
replace, a rename, a delete or a new directory, written by the driver: the stock firmware boots
on all 49 and lists what the driver lists, and its free space after boot follows the driver's.
Two cases differ:

- Where a cut leaves two complete records of one id (between the firmware's own W1 steps 5 and
  6: the new record written, the old one's entry not yet cleared), the firmware read the old
  one and the driver the new one. Four images (a replace, a new file, a rename). The firmware's
  mount keeps the record it finds first, in the order of its block table, and deletes the other
  (`sieffs/doc/stock-ffs.md`, W4); the driver now does the same.
- **Found from the decompilation since, and fixed:** the stock firmware's mount restarts the
  phone, at every boot, on an entry left at FC or F0 with another entry under it, on a second
  id found twice, and on a few more states (W5). The driver counted a cut entry dead and wrote
  the next record under it: after a cut in a record's data, any further write of the driver
  made a volume the stock firmware cannot boot on (77 of the 325 cut points of the driver's
  power test on the EL71's layout, 75 on the S75's). The driver's mount now writes what the
  firmware's boot writes after a cut (W2, W4, B4), and its tests check every volume they leave,
  after first and second cuts, against a model of the firmware's mount.
- **Found by filling volumes, and fixed:** the firmware's mount stops (`0x97`) unless one block
  can take the live records of the block it would reclaim next (W6), and on a record whose id is
  past the volume's index (F14: `0xC400` ids on the EL71's `FFS_0`). The driver filled a volume
  to its limit with its free room spread over many blocks, and gave ids up to `0xFFFE`: the stock
  EL71 stopped at every boot on both (exit codes `0x97` in `fmexecc`, `5` in `ffs_inst_cbf`). The
  driver now keeps a block able to take any other's records, and takes the ids from `ids=`.
- **The stock suite** (`sieffs/tests/stock`, EL71 and S75 in pmb887x-emu): the firmware boots on
  every image cut in a driver operation; booted before the driver it lists a file it cannot open
  after three cuts (a delete after its first program, a rename after its sixth, a move after its
  eighth), which the driver's next mount mends. Roundtrips both ways, free space and the scan
  order pass.
- A rename cut after its sixth operation: both list the new name, the firmware cannot read the
  file, the driver reads it whole. Whether the firmware's own rename cut at that point does the
  same is not checked.

Not yet done: a file of megabytes written by the driver and read by the firmware (only files up
to 2 KiB went through the stock firmware; the 3 MB file only through FW89), and the S75's free
space after the firmware's writes.

## 6. What is worse than littlefs, or not known

- **Many small programs, still.** A record is written in the stock's order, and a write into a
  file rewrites the pieces it touches: the 3 MB copy is 17,586 operations on the EL71 (littlefs:
  2,932 of 3.0 MB; the stock firmware: 51,075), 63,128 on the S75 (littlefs: 46,881; stock:
  74,150). The stock firmware writes 19 operations a piece besides the data's 32, the driver 11: there is room left on the S75, not much. The time on hardware is not measured (a
  write-buffer load is 2 ms by the CFI tables on the EL71). The playback position saved every
  30 s costs 362 operations where littlefs takes 56.
- **Reclaims** were not reached by the scenario (nothing erased): a full volume's reclaim cost
  on hardware is unmeasured, and there is no wear levelling beyond the stock's (the least
  erased block is reclaimed first).
- **Mount** reads every block's index entries once: not timed here, the emulator traces no
  reads.
- **Nothing on real hardware**, as for littlefs in the report.
