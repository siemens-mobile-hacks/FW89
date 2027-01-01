# SGOLD stock file systems

The on-flash format of the SGOLD stocks' three volumes, their sector maps per phone, and how FW89
recognises and repairs them. What FW89 puts where: [../storage.md](../storage.md).

Facts 1–3 were measured on a read-only copy of the owner's 32 MiB Cingular S66 backup dated
2026-08-30 and describe that S66 only. Addresses are file offsets in hex. Add A0000000 for NOR.

1. The table recorded in [sgold-flash.md](sgold-flash.md) has 2C-byte entries.
   At +00 is the pointer to the NUL-terminated volume name, at +14 the block
   count and at +18 the pointer to pairs of 32-bit little-endian NOR address and
   length. Every pair below covers 20000 bytes. Check every pair before use.
   The EXIT pair at 83A450 covers 200000–220000, just before EEFULL.

| Name | Entry | Pairs | Count (decimal) | Ranges, end excluded | Read-only diagnostic mount (normally /data, /cache, /config) |
| --- | --- | --- | ---: | --- | --- |
| FFS | 83A864 | 83A468 | 89 | 4E0000–800000 and 1800000–2000000 | /stock |
| FFS_B | 83A890 | 83A730 | 4 | 260000–2E0000 | /stock-cache |
| FFS_C | 83A8BC | 83A750 | 16 | 2E0000–4E0000 | /stock-config |

2. Each block starts with its name padded to eight bytes and state FFFFFFF0 at
   +0C. Entries descend in 16-byte steps from +1FFF0. Their four little-endian
   words are state, record ID, byte count and offset from block start. The
   observed states are FFFFFFC0 (live), FFFFFF00 (deleted) and FFFFFFFF
   (end). The highest live IDs are 22663, 467 and 1575 decimal. No live ID
   repeats within a volume. The object format differs from the SGOLD2's.

3. The node-sie-ffs SGOLD format description in src/filesystem/sgold.ts,
   checked against the copy, describes 16-bit IDs. The config record ID 0
   at 19FEB69, 2BE322 and 2E0014 respectively has piece size 0400 at +02.
   The root ID is 6 at 19FEB79, 2BE332 and 2E0074, with parent 6 and data ID
   7. The little-endian halfwords at +00, +02, +08, +0A and +0E of a header
   are its ID, parent ID, data ID, attributes (bit 4 is directory) and next
   part ID. The name starts at +10 and ends with NUL. All reachable names
   on this reference are ASCII. Each additional part uses +00, +08, +0C and
   +0E for ID, data ID, previous and next. FFFF ends a chain. All nonfinal
   file pieces are 0400 bytes. Directory pieces are 80 bytes of four-byte
   slots with child ID first, skipping 0 and FFFF. Following and checking
   parent and previous links gives the following counts, including each root.

| Name | Directories | Files | Directory pieces | File pieces |
| --- | ---: | ---: | ---: | ---: |
| FFS | 118 | 539 | 124 | 10426 |
| FFS_B | 10 | 17 | 10 | 67 |
| FFS_C | 17 | 60 | 17 | 768 |

## Stock reader verification

Ghidra 12.1.3 DEV, ARM little-endian v5T, imported the same raw S66 copy at
A0000000. These are virtual addresses. No firmware bytes form part of the driver.

* A112D6C8 uses the partition table at A083A838. A112D934–A112D950 uses the
  +18 block table pointer, eight bytes per address and length pair, counting
  backwards from their sum in sixteen-byte steps.
* A096D518–A096D51C opens root ID 6. A096D290–A096D2AC tests attribute bit 4
  of the halfword at +0A before name lookup. A096D2C0–A096D2D0 reads the
  directory record at the part ID plus one. A096D2EC–A096D320 indexes
  four-byte slots, ignores child IDs 0 and FFFF, compares the hash at +02 and
  opens the child by its 16-bit ID. A096D394–A096D3BC iterates 32 entries and
  follows +0E unless FFFF. A096D878–A096D8C8 independently searches a directory
  by ID with an 80-hex-byte buffer. All observed S66 directory and file pieces
  had +08 equal to part ID plus one.
* A116963C–A11696A0 hashes name bytes until NUL using the 64 halfwords at
  A15A4EDA. The current byte selects the entry with its low six bits. The
  previous byte's low three bits select a shift. The modulus is 64567 decimal,
  a zero remainder becomes one. A096D368–A096D378 compares names after the
  hash matches. The independent read-only implementation compares names directly
  and does not depend on the firmware's hash table.
* Name pointers in descriptor order are A083A99F, A083A9A3 and A083A9A9.
  The split in FFS is at block index 25 (decimal). All three descriptors are
  outside the two SGOLD full image code ranges.
* A15ED8DC–A15ED8F4 checks that an object ID is even and in the range 6
  through FFFC. A15ED910 gets its length and A15ED940 checks against 91 hex.
  A15ED9A0 reads it. A15EDBB0–A15EDBCC reads 80 hex bytes for a directory.
* The SGOLD space estimate in node-sie-ffs src/filesystem/space.ts (CX70)
  uses 16-byte parts, largest record FFFE, no trailing reserve. This is an
  estimate for S66, not a measurement of S66 OBEX behavior.
* A15ED9D4–A15ED9E8 copies 16 bytes and checks the header's own ID.
  On disposable C75 FFS, CX65 FFS_C, M75 FFS and ME75 FFS_C copies, eight
  regular file headers in total have no next part and no live data record at
  ID + 1. The independent node-sie-ffs reader returns length zero on each.
  A missing data record in a multipart file is still an error.
* A15EDAF8–A15EDB1C returns an empty name for lengths up to 16 and takes
  a name from the byte after that fixed prefix otherwise.

## Other SGOLD backups checked

The same descriptor structure was found on these read-only copies. Offsets
are in hex and counts are decimal. Each volume used 128 KiB erase blocks.
A name alone does not establish the correct block order.

| Model | FFS entry | FFS pairs | Count | FFS_B pairs (4) | FFS_C pairs (16) |
| --- | --- | --- | ---: | --- | --- |
| S65 | 83A950 | 83A554 | 89 | 83A81C | 83A83C |
| CX65, CX70 | 83A750 | 83A354 | 89 | 83A61C | 83A63C |
| C75, ME75 | 21D754 | 21D400 | 88 | 21D360 | 21D380 |
| CX75 | 21D8D4 | 21D600 | 72 | 21D560 | 21D580 |
| M75 | 21D800 | 21D52C | 72 | 21D48C | 21D4AC |
| SK65, SK65 RU | 21D774 | 21CD28 | 311 | 21CC88 | 21CCA8 |

## Sector maps of every SGOLD stock

tools/re/stock_volumes.py reads the table above out of each 32 or 64 MiB SGOLD
fullflash (the "BCORE" entry anchors it) and joins each volume's blocks into
runs in the stock's order. Over the owner's 94 distinct SGOLD dumps
(`--check` with the three dump directories) the tables sit at 23 different
addresses, but the sector maps are five, boardgen's SGOLD_MAPS. Offsets in
hex, end excluded, runs in the stock's block order.

4. Map a (S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72, SL65): FFS
   4E0000–800000, 1800000–2000000; FFS_B 260000–2E0000; FFS_C 2E0000–4E0000;
   BCORE 0–20000, EELITE FE0000–1000000, EEFULL 220000–260000 (layout A,
   [sgold-flash.md](sgold-flash.md)).
5. Map b88 (C75, ME75, CF75): FFS 1600000–1D00000, 1400000–1600000,
   1200000–1400000; FFS_B 1F00000–1F80000; FFS_C 1D00000–1F00000; BCORE
   0–20000, EELITE 20000–40000, EEFULL 1FC0000–2000000 (layout B). Maps b72
   (CX75, M75) and b56 (CF75) are b88 without its last one or two FFS runs.
6. Map sk65: b56's FFS followed by 2020000–4000000 on the second die (CS2),
   311 blocks; FFS_B and FFS_C as b88. Its configuration record gives
   0800-byte pieces; every other dump's volumes give 0400.
7. Every block of a dump's three volumes starts with its volume's name (fact
   2), in every dump checked. A b56 stock's blocks also lie inside b72 and b88,
   so FW89 takes the largest map whose every block carries its name. A cut of
   power in a block's erase or format leaves one without it: a map with at most
   one such block per volume is taken too, if the stock's table (fact 9) lists
   exactly that map's blocks.
8. Two CX65 dumps extend FFS (user-patched tables) into 900000–E00000, FW89's
   image window: tools/sgold/full.py refuses to install on them. One SK65 dump
   has no FFS or EEFULL entry and one S66 has a different descriptor: refused
   too.
9. Every table starts at 83A370–83AAB8 (layout A) or 21CED4–21D8A8 (layout
   B) and has eight entries, BCORE the seventh (six on the SK65 dump of fact
   8). Both lie below FW89's body window (840000), so FW89's install keeps the
   table.
10. On an extended CX65 with FW89 installed, map a's blocks still carry their
   names (fact 7): the block headers alone cannot tell that FFS continues in
   the overwritten window. The table (fact 9) still lists those blocks.

11. The stock's drive table gives each volume's id index a fixed size: FFFA ids for FFS, 1000 for
   FFS_B and 4000 for FFS_C, the same in 102 distinct dumps of all 16 SGOLD models
   (tools/re/stock_volumes.py --check). Its rows have 20 bytes: +00 the name in 12 bytes, +10 two
   halfwords whose product is the size, +14 the piece size of fact 6. The S66's is at A0B8A158.
   A record past the end stops the stock at every start, as on the NewSGold phones
   (third_party/sieffs/doc/stock-ffs.md F14). In the emulator, the stock S66 with one file more
   in FFS_B: with ids up to FFF it reached its idle screen as without the file; with ids up to 1003
   it left "D:1, A:0, re4099" from ffs_inst_cbf in EXIT and switched off within seconds, at the
   next start again.

FW89 mounts the map's volumes as /data, /cache and /config only if the stock's own table, found by
its BCORE entry in fact 9's windows and read with every pointer bounds-checked against the flash,
lists exactly the map's blocks for FFS, FFS_B and FFS_C, and none in FW89's windows. Otherwise (an
extended FFS, a table without a volume, no map) nothing of the flash is mounted, the NOR guard stays
closed, the reason is logged and /data, /cache and /config are RAM file systems: the UI starts and
nothing persists. FW89 writes only the mounted volumes' sectors (and, apart from these volumes, its
own disk, the apps area and EXIT: [sgold-flash.md](sgold-flash.md)): hal_cfi_writable()
takes the S66's fixed layout A ranges once the storage found map a, and a layout B map's runs minus
BCORE, both EELITE and EEFULL positions and FW89's windows otherwise. On any flash but one 0089:880D
die of 32 MiB (the CF75's Spansion part, the SK65's two dies) the volumes mount read-only.

FW89's writable mount repairs what one interrupted operation leaves, a block
without its header included (third_party/sieffs/doc/sgold.md lists the cases).
During it the storage driver takes writes from the mounting thread only, for
the volume being mounted only; everyone else's start after all three mounted.
The volumes mount in the order /data, /cache, /config, so one can be repaired
before a later one is found damaged. Damage beyond that is left as it is: the
start reports the storage damaged and offers to replace all drives with one empty
drive. If the flash refuses a repair, FW89 writes nothing more until the next
start and offers no erase in this one.
`test/host/sgold_storage` cuts every program and erase of an update of /cache;
`test/emu/sgold_cut_test.py` does the damage and cut uploads on an S66 copy.

## Stock format sequence

The callback at A1545E94–A1545F80 writes config record 0 (10 hex bytes),
allocates record 1 (50 hex bytes), calls A0AA9A70 to initialize the root,
writes the root via A15EDCB8 and allocates a directory record of 80 hex
bytes at root ID plus one. A15EE1E0–A15EE214 supplies no payload pointer
for a new empty allocation. A0AA9A70–A0AA9AA8 sets the ID and parent to 6,
the time, data ID 7 and attributes 8010. The root name at A110CAF0 is a
single backslash followed by NUL. A15EDE2C–A15EDE80 copies a 16-byte
header prefix and submits the object record to A112F520.

A14A30B4–A14A30EC sets the second configuration halfword to the piece
size and the last to the XOR of the seven preceding halfwords. The first
seven fields on all 30 volumes were version 0300, piece size 0400 (28)
or 0800 (2), then 0020, 0080, 0010, 0050 and 0080. The observed checksums
were 0760 and 0B60 respectively. Acceptance of newly formatted media by
stock and most interrupted transactions remain unverified on stock (one
journal replay was seen, below).
Only a fresh, simulated host volume is a candidate for the builder.

## Stock journal and directory update order

Ghidra on the same S66 image identifies the following boundaries. IDs and
byte counts in this section are decimal, addresses and status values hex.

* A126D074–A126D140 reads record 1, checks length 80 and scans twenty
  four-byte slots. The slot holds a state byte, operation byte and a
  little-endian 16-bit argument. The scanner skips state 00, handles 55
  separately and inspects an FF slot before choosing its recovery action.
  State FF alone does not prove that all four bytes are erased.
* A126D148–A126D1E4 selects a slot at index times four. A126D1B4–A126D1DC
  submits all four bytes with an FF state. A126D1E0–A126D24C changes the
  state to 55 in a separate one-byte operation. A126D250–A126D28C handles
  optional record 2 after that marker. Examples include operation 05 with
  12 extra bytes at A12FA4C0–A12FA4D0 and 0D with two extra bytes at
  A10243D0–A10243E4 and A11D2064–A11D207C.
* A126D294–A126D328 checks for auxiliary record 2 and removes it if present.
  It normally writes 00 to the first byte and advances the cursor. At index
  19 it instead resets the cursor and allocates a new 80-byte record 1.
* A15EE004–A15EE064 writes two bytes at an offset in a record. A15EE0CC
  selects offset four times the directory slot number. With mode 2 it
  writes the child ID first (A15EE128) and hash second (A15EE150). Mode 0
  selects just the ID, mode 1 just the hash. A15EE16C–A15EE1CC removes a
  slot in reverse order, zeroing hash then ID. A12FA3CC–A12FA3FC illustrates
  removal, hashing and insertion. These writes can be interrupted separately.
* Live S66 record 1 occurs at file offsets 1BA247B, 2C1FC9 and 3A2D60 for
  FFS, FFS_B and FFS_C. The counts of 00 slots were 9, 14 and 18
  respectively. Across all 30 volumes, 272 slots had state 00, and 328
  were erased. No 55 slot was present to prove replay behavior in an
  original backup. A read-only mount does not replay or repair transactions;
  FW89's writable one does.

SieFFS 249de53 built a fresh four-block FFS_B snapshot with 45 synthetic
files, including more than 32 root entries and a multipart file with a UTF-8
name. All 45 matched the independent reader. The snapshot replaced only
260000–2E0000 in a disposable emulator copy. Two other runs changed
only the first slot in the synthetic record 1 before starting stock.
All three reached the insert-SIM prompt with no SIM. After stopping each
instance, compare its **build/run/NAME/flash.bin** with the launch input.
Even with `--rw` the launcher creates a separate copy. The simulated
FFS_B result, with offsets relative to the volume and bytes in hex, was:

| Slot before | Slot after | Changed bytes | Other effects in FFS_B |
| --- | --- | ---: | --- |
| FF FF FF FF | 00 FF FF FF | 1 | none |
| FF 04 0A 00 | 00 04 0A 00 | 1 | none |
| 55 04 0A 00 | 00 04 0A 00 | 143 | root directory record 7 replaced |

The slot starts at +20. In the last case the FIT entry at +1FFC0 became
deleted, its replacement at +1EB90 points to +1E960, and its 128 payload
bytes match the previous directory at +82 exactly. No live record ID
was lost or added. SieFFS on each post-run image found all 447 records,
no pending repairs and all 45 expected paths with the same lengths and
FNV-1a checksums. This exercises one recovery case, not the complete
set of operations or power cuts. Stock changed other areas in the
disposable copies.
