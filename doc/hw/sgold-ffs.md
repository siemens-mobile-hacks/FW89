# S66 stock filesystems (P11)

The measurements below used a read-only copy of the owner's 32 MiB Cingular S66
backup dated 2026-08-30. Addresses are file offsets in hex. Add A0000000 for NOR.
This describes the tested S66 only. No card controller, write, erase, recovery or
other model's layout is inferred from these observations.

1. The table recorded in [sgold-flash.md](sgold-flash.md) has 2C-byte entries.
   At +00 is the pointer to the NUL-terminated volume name, at +14 the block
   count and at +18 the pointer to pairs of 32-bit little-endian NOR address and
   length. Every pair below covers 20000 bytes. Check every pair before use.
   The EXIT pair at 83A450 covers 200000–220000, just before EEFULL.

| Name | Entry | Pairs | Count (decimal) | Ranges, end excluded | Read-only mount |
| --- | --- | --- | ---: | --- | --- |
| FFS | 83A864 | 83A468 | 89 | 4E0000–800000 and 1800000–2000000 | /stock |
| FFS_B | 83A890 | 83A730 | 4 | 260000–2E0000 | /stock-cache |
| FFS_C | 83A8BC | 83A750 | 16 | 2E0000–4E0000 | /stock-config |

2. Each block starts with its name padded to eight bytes and state FFFFFFF0 at
   +0C. Entries descend in 16-byte steps from +1FFF0. Their four little-endian
   words are state, record ID, byte count and offset from block start. The
   observed states are FFFFFFC0 (live), FFFFFF00 (deleted) and FFFFFFFF
   (end). The highest live IDs are 22663, 467 and 1575 decimal. No live ID
   repeats within a volume. The SGOLD2 record scanner in SieFFS 8a16ce4
   reports 21102, 156 and 1572 live records but no root children. The object
   format is different.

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

The stock volumes have no writer. Temporary application directories are separate
RAM filesystems. Their contents do not survive reset.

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

## Other SGOLD backups checked

The same descriptor structure was found on these read-only copies. Offsets
are in hex and counts are decimal. Each volume used 128 KiB erase blocks.
A name alone does not establish the correct block order. Only the S66 layout
above is used in FW89.

| Model | FFS entry | FFS pairs | Count | FFS_B pairs (4) | FFS_C pairs (16) |
| --- | --- | --- | ---: | --- | --- |
| S65 | 83A950 | 83A554 | 89 | 83A81C | 83A83C |
| CX65, CX70 | 83A750 | 83A354 | 89 | 83A61C | 83A63C |
| C75, ME75 | 21D754 | 21D400 | 88 | 21D360 | 21D380 |
| CX75 | 21D8D4 | 21D600 | 72 | 21D560 | 21D580 |
| M75 | 21D800 | 21D52C | 72 | 21D48C | 21D4AC |
| SK65, SK65 RU | 21D774 | 21CD28 | 311 | 21CC88 | 21CCA8 |
* A15EDAF8–A15EDB1C returns an empty name for lengths up to 16 and takes
  a name from the byte after that fixed prefix otherwise.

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
stock, interrupted transactions and journal replay remain unverified.
Only a fresh, simulated host volume is a candidate for the builder.
