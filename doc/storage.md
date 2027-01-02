# Storage: flash map, `/data`, and the memory card

What FW89 puts where in the phone's flash, how it mounts and writes its file systems, and the rules
that keep the phone's calibration and the user's files safe. The chips and their commands are in
[hw/nor-flash.md](hw/nor-flash.md), installed packages in [apps-store.md](apps-store.md), and what
differs in a RAM boot in [ramboot.md](ramboot.md).

## Rules

- **FW89 owns the flash layout** ([D8](decisions.md)). Each board file defines FW89's map. The stock
  partition table, TEGIC and the language and resource areas don't define FW89's regions; the stock
  FFS volumes inside the data region are mounted in place.
- **Never written: BCORE, EELITE and EEFULL.** BCORE is the stock bootcore. EELITE and EEFULL hold
  the phone's own EEPROM blocks (calibration, settings, identity), which can't be recreated if
  lost. The image tool checks that the three are byte-identical to the base and refuses to write
  otherwise. Only the owner allows an exception. There are two, both in EEFULL and saved the stock's
  way at run time ([hw/eefull-write.md](hw/eefull-write.md)): the E71's AFC sub-range, block 5436
  +0x12 (D130), and the AFC learning's sums, block 5439 +0x34, 16 bytes (D137), in the NSG layout
  (EL71, E71, S68, C81) and the S75's SG layout (D132), never on the S66.
- **A write must not stall code.** Programming or erasing a block makes its whole read-while-write
  partition return status instead of data. The regions are laid out so that `/data` never shares a
  partition with code FW89 runs in place.
- **The map is frozen per board.** Changing it needs a migration step, or `/data` is lost.
- **Files FW89 rewrites go through `lib/safefile`** ("Updating a file safely", below).
- **FW89's own files live under `/data/fw89var`** and nowhere else on `/data`, `/cache` or
  `/config` ("FW89's own files", below).
- **FW89 never formats a stock volume without the user's yes.** Only an entirely erased region is
  formatted automatically ("A format that was cut", below).
- **Paths are POSIX.** `/data` and `/card`; there are no drive letters.

What the stock regions hold, checked in EL71v45 and S75v40lg1 (share of bytes that aren't FF):

| Region | EL71 | S75 | Contents |
|---|---|---|---|
| EELITE | 23 % | 35 % | phone-specific EEPROM blocks: calibration, settings |
| EEFULL | 23 % | 27 % | phone-specific EEPROM blocks: calibration, identity |
| EXIT | 28 % | 22 % | the stock's crash and turn-off log ([hw/exit-crashlog.md](hw/exit-crashlog.md)); FW89 writes its own there in the same format |
| unnamed region | empty | empty | – |
| S75 UNUSED | – | empty | – |

EEFULL shares a partition with the end of the data region, and on SGOLD phones with layout B EELITE
shares one with the disk and the apps area. Once the storage is up, every read of either holds the
flash (`eeprom_hold()`, `platform/power/eeprom_region.h`), so that it waits for an erase or program
under way instead of getting the chip's status. Nothing that holds the flash may wait for a reader
(layer 1, powerd, Bluetooth, the audio). The calibration is then kept in RAM. A block that wasn't
found without the hold is looked for again at the next use.

## Flash maps of the NewSGold phones

The maps are flash map version 5, in `boards/*.toml`; boardgen and fw89img check them. The regions
start at the same addresses on the phones that share an image. Addresses are CPU addresses,
inclusive.

The tables show the default border. Where `/data` really starts differs
from phone to phone ([The border](#the-border-between-the-apps-area-and-data)).

### EL71 and E71

256 KiB erase blocks; one 64 MiB chip with eight read-while-write partitions of 8 MiB (the owner's
EL71 and other phones may have a different part: [hw/flash-chips.md](hw/flash-chips.md)).

| Region | Range | Use |
|---|---|---|
| BCORE | A0000000–A003FFFF | kept |
| EELITE | A0040000–A007FFFF | kept, read for calibration |
| fw | A0080000–A07FFFFF | the image, 7.5 MiB, partition 0 |
| apps_low | A0800000–A0FFFFFF | apps area, partition 1 |
| apps | A1000000–A17FFFFF | apps area, partition 2; one run with apps_low |
| data | A1800000–A3F3FFFF | `/data` and the stock FFS volumes, 157 blocks at the default border |
| EEFULL | A3F40000–A3FBFFFF | kept, read for calibration |
| EXIT | A3FC0000–A3FFFFFF | crash and turn-off log, shared with the stock |

`image_into_apps = true` in the two board files lets an image run past the fw region with a build
warning. The apps area then starts at the erase block after the image's end.

### S75

128 KiB erase blocks; two 32 MiB dies, the second at A2000000. Die 1 has sixteen partitions of
2 MiB. The Intel die 2 declares none, so FW89 never runs code from it.

| Region | Range | Use |
|---|---|---|
| BCORE | A0000000–A003FFFF | kept |
| EELITE | A0040000–A005FFFF | kept, read for calibration |
| spare | A0060000–A007FFFF | the stock's empty UNUSED region. It shares the first partition with code; FW89 leaves it erased |
| fw | A0080000–A07FFFFF | the image, partitions 0–3 |
| apps_low | A0800000–A0FFFFFF | apps area, partitions 4–7 |
| apps | A1000000–A17FFFFF | apps area, partitions 8–11; one run with apps_low |
| data | A1800000–A3F9FFFF | `/data` and the stock FFS volumes, 317 blocks at the default border; includes both groups of 32 KiB parameter blocks (A1FE0000–A201FFFF) |
| EEFULL | A3FA0000–A3FDFFFF | kept, read for calibration |
| EXIT | A3FE0000–A3FFFFFF | crash and turn-off log, shared with the stock |

### S68

256 KiB erase blocks; BCORE, EELITE, EEFULL and EXIT as on the EL71
([hw/board-s68.md](hw/board-s68.md)).

| Region | Range | Use |
|---|---|---|
| BCORE, EELITE | A0000000–A007FFFF | kept |
| fw | A0080000–A07FFFFF | the image, partition 0 |
| apps_low | A0800000–A0FFFFFF | apps area, partition 1 |
| apps | A1000000–A17FFFFF | apps area, partition 2; one run with apps_low |
| data | A1800000–A3F3FFFF | `/data` and the stock FFS volumes, 157 blocks at the default border |
| EEFULL | A3F40000–A3FBFFFF | kept |
| EXIT | A3FC0000–A3FFFFFF | crash and turn-off log |

On the S75, S68 and C81 a firmware image over 7.5 MiB may extend into the apps
area (`boardgen.py --image-into-apps`).

### C81

The S68's regions on the S75's two 32 MiB Intel dies: partitions of 2 MiB, two 128 KiB erase blocks to
each 256 KiB block of `/data` ([hw/board-c81.md](hw/board-c81.md) facts 1–4).

### The border between the apps area and /data

`/data` starts at a border that the user can move ([D154](decisions.md)). The board files give its
range, `[flash] apps_min` and `apps_max`, and the default, the data region's start:

| | Lowest | Default | Highest | Step |
|---|---|---|---|---|
| EL71, E71 | A1000000 | A1800000 | A2000000 | 8 MiB |
| S68 | A1000000 | A1800000 | A2000000 | 8 MiB; 2 MiB with two Intel dies |
| C81 | A1000000 | A1800000 | A2000000 | 2 MiB |
| S75 | A1000000 | A1800000 | A1E00000 | 2 MiB |

- A border is the start of a read-while-write partition, so code in the apps area runs while `/data`
  is written. Below it lie whole erase blocks only, which is why the S75 ends at A1E00000.
- **Nothing records the border.** `flashmap_init()` finds it at every start, from what the flash
  holds:
  1. With all of the stock's volumes there, it is the highest one that isn't above the lowest volume.
     The apps area so has what the stock leaves unused: up to A1C00000 on the S75, A1800000 on the
     S68 (A1C00000 with two Intel dies) and A2000000 on the EL71, E71 and C81.
  2. Otherwise it is the highest one that isn't above the lowest block with a volume's label.
  3. Without any label (an erase that a cut of power stopped, a blank phone) it is the first one, from
     the default up, above which everything reads erased, or the highest one if only the block at it
     doesn't. What is installed is then never taken.
- The NOR driver's guard is closed until then, and `hal_cfi_data_open()` opens it from that border on
  only, inside `apps_min` to `apps_max`. The installer's window ends there.
- The page tables map everything from `apps_min` as a data bank. The storage makes what is the apps
  area's on this phone cached, read-only code (`memprot_flash_cache()`).
- FW89 offers no border below the default. A phone that has one keeps it, and can move it up.
- The PC's files may reach the default border, but end after the last erase block that a package uses,
  at `apps_min` at the earliest. No stock volume starts below the default border, so they never touch
  one. **They overwrite the start of a `/data` that begins lower.**
- The updater ends at `apps_min`, below every `/data`.

With the stock's volumes, `fw89_data.c`'s `writable()` allows only the volumes' own blocks.

#### Moving it without losing files

Settings → Storage → Drive sizes ([D155](decisions.md)) moves the border on a phone that has FW89's
own disk. With the stock's volumes there is nothing to move: the apps area already has what they leave.
`fw89_disk_resize.c` works on the unmounted volume's blocks, on every phone the same way. It relies on
two properties of a sieffs volume: a record is found by its id, wherever its block lies, and an empty
block with a label is as good as any other.

- **A smaller disk:** `fw89_storage_pack()` first reclaims blocks of the mounted volume, until the
  rest of it has an empty block for each one with files in the part that goes, and two more. If it
  can't, nothing changes. Then each such block is copied to an empty one: erase the target, copy all
  but the header, set the old block's state to "being reclaimed" (`C0`), write the target's header,
  erase the old block and give it an empty one's header. Last the partitions go, the lowest first.
- **A larger disk:** the store packs the packages below the new border as for Erase drives. The blocks
  are erased, and then get an empty block's header, partition by partition from the top.
- **A mark decides whose a partition is.** A block with the state 0 and the text `FW89: not /data` at
  offset 32 (`platform/disk_release.h`) says that its partition isn't the disk's, whatever labels the
  other blocks have. One mark releases a partition; one erase, of the marked block, adds one.
- **After a cut of power** the border is where it was or at a partition already done, every file is
  there, and at most one block is unfinished, which sieffs's mount repairs like a cut reclaim. At the
  start `disk_finish_release()` marks the blocks that still have a label in a released partition: the
  store may erase the marked one, and the border must not come back over what is installed.

#### A chip that starts protected

A Spansion chip of an S75 or C81 may start with every sector protected
([hw/nor-flash.md](hw/nor-flash.md) facts 32–35). FW89 clears the volatile bits (DYBs) of the disk's sectors;
elsewhere it opens one sector at a time, around a write to it ([D38](decisions.md)):

- **With the stock's volumes** it clears theirs at the mount. The gaps between them stay protected.
- **FW89's own disk** is the whole data region from the border up. `flashmap_prepare_disk()` clears it at
  the mount and checks every sector. If one stays protected (a PPB), the others are protected again and
  `/data` mounts read-only.
- **Erase drives and Drive sizes** do the same, after unmounting and before the first erase, with the
  region from the lower one of the two borders up. If a sector stays protected, the border goes back, the
  volumes mount again and the screen says that nothing was erased. The sizes that would need that
  sector are then no longer offered until a restart.
- **What the apps area gets** is protected again before the border moves (`flashmap_protect_again()`),
  and only if FW89 had unprotected it.
- **After a cut of power** every sector is protected again, and the next start clears those from the
  border it finds. To finish an interrupted change it opens only the partitions that have a mark.

**Older versions of FW89 don't know a border other than the default.** After installing one on a phone
with another size, `/data` isn't mounted, and its Erase drives erases the apps area's larger part.

### Reflashing from an older map

Map 5 has no migration. A phone with an older map is reflashed with the core and the apps file
together, or with the kit's one `_Full_` file
([apps-store.md](apps-store.md#writing-the-area-from-the-pc)). `/data` isn't moved. Region ids 0x11
and 0x12 belonged to regions that no longer exist and are not reused.

## Flash maps of the SGOLD phones

An SGOLD image picks its map at start from the stock's partition table. The maps are
`SGOLD_MAPS`, `SGOLD_APPS`, `SGOLD_EXIT` and `SGOLD_DISK` in `tools/boardgen/boardgen.py`, checked against every
local dump by `tools/re/stock_volumes.py --check`. Offsets are from the start of flash, end
excluded; sectors are 128 KiB. The evidence is in [hw/sgold-flash.md](hw/sgold-flash.md) facts 8
and 9 and [hw/sgold-ffs.md](hw/sgold-ffs.md).

| | Layout A | Layouts B |
|---|---|---|
| Phones | S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72, SL65 | C75, ME75, CF75, CX75, M75, SK65 |
| Kept: BCORE | 0–20000 | 0–20000 |
| Kept: EELITE | FE0000–1000000 | 20000–40000 |
| Kept: EEFULL | 220000–260000 | 1FC0000–2000000 |
| Kept: stock partition table | 800000–840000 | 200000–220000, 800000–840000 |
| FW89's windows | 80000–A0000 (the [Start](sgold-start.md), once per phone), 840000–E00000 | the same |
| Apps area, at least | 1000000–1800000 (8 MiB) | A0000–200000, 220000–800000 and E00000–1200000 (11.375 MiB) |
| Apps area, more of it | from 1800000 up to 1E00000 | from 1200000 up to 1800000 |
| The stock's EXIT, the [crash log](logs.md#where-a-panic-writes) | 200000–220000 | 1FA0000–1FC0000 |
| FW89's own disk | 20000–80000, A0000–200000, 260000–800000, E00000–FE0000, 1800000–2000000: 138 sectors, 17.25 MiB | 40000–80000, 1200000–1FA0000: 111 sectors, 13.875 MiB; the SK65 also 2020000–4000000 (366 sectors, 45.75 MiB) |

- A0FE0000 is EELITE on layout A and a sector of the apps area or the disk on layouts B, so the page
  tables map it writable at start and the storage makes it read-only unless it finds a layout B. The
  NOR driver's guard refuses the kept regions of the phone's layout by itself.
- FW89 writes an SGOLD phone's flash if its dies are known (`hal_cfi_sgold_die()`): 0089:880D or
  0001:227E:2230 at A0000000 and, on the SK65, 0089:881C at A2000000. On any other flash the stock's
  volumes mount read-only, FW89's own disk isn't mounted and Erase drives isn't possible (`ENOTSUP`).
  A cut Erase drives on the SK65 can leave the smaller map b56 whole on the first die: the stock's
  table decides then, not the largest map whose blocks are labelled.
- **The border** ([D154](decisions.md)) lies in the disk's last run on the first die, in steps of 2 MiB.
  What is below it in the run is apps area, and the disk is smaller by as much. `find_border()` finds
  it at every start: below the run's lowest sector with FW89's label; without one, below the stock's
  first volume (nothing more on layout A and map `b88`, 1200000 up to 1400000 or 1600000 on the others); with
  neither, above everything that isn't erased, or at the highest place if only the sector there isn't.
  A flash FW89 can't write has no such part.
- FW89's disk is recognised by the stock's table (which stays in flash) together with a last sector
  that carries FW89's label. Once it is there, the NOR guard allows its runs only, no longer the
  stock's volumes.

**The layout check is the only gate on writing an SGOLD phone's flash** ([D110](decisions.md),
[D124](decisions.md)). A map is mounted only if the stock's partition table lists exactly its
blocks and none lies in FW89's windows. Otherwise nothing in flash is mounted or written, the NOR
guard stays closed and the reason is logged. `/data`, `/cache` and `/config` are then RAM file
systems (`FW89_STORAGE_RAM`): the UI starts normally, offers no setup or format, and nothing
persists.

## File systems

| Mount | File system | Contents |
|---|---|---|
| `/data` | sieffs (stock volume `FFS_0`, on SGOLD `FFS`, or one FW89 volume over the whole data region) | the user's files and `/data/fw89var` |
| `/cache`, `/config` | sieffs (stock `FFS_1`, `FFS_2`; on SGOLD `FFS_B`, `FFS_C`) when the stock's volumes are there | the stock's; FW89 keeps nothing there |
| `/card` | FAT with long UTF-8 names | the memory card |
| `/rom` | ROMFS | only in a RAM boot, which has no apps area: FW89's MIDP classes and the icon packs, else in the packages `j2me` and `icons` |
| `/app` | `fw89_appfs.c` | installed packages, read-only ([apps-store.md](apps-store.md#app-the-packages-as-files)) |
| `/tmp` | tmpfs | temporary files |

`/rom` is made by `tools/romfs.py` and mounted by `fw89_rom.c` over the image's own bytes, so
nothing is copied to `/data`: copying a file to a nearly full stock volume at start costs far more
than its size, and could fail.

### What the data region holds

This is for the NewSGold phones; for SGOLD see the layout check above. `flashmap_identify()` decides
before anything is mounted:

| Result | When | Then |
|---|---|---|
| Stock volumes | every labelled block carries its own volume's label, in state `F0` (valid) or `C0` (a reclaim a power cut stopped), and each of the three volumes has at least one such block | the three are mounted in place, read-write |
| FW89's disk | every labelled block of the region is `FFS_0` (or the older label `FFS`) in those states, and for `FFS_0` at least one lies outside the stock FFS_0 volume | one volume over the whole region |
| Erased | every byte is FF | formatted as FW89's disk |
| Unknown | anything else | nothing is mounted or written; the log names the block and the rule (`data: not stock: … at 0x… (FFS_0): "…" state …`) |

Any number of blocks may be on their way to a label: a blank header, a header that a cut format
left part-written (every bit of the label still set, state neither `F0` nor `C0`), or no header
and single 0 bits in the body, which a power cut inside an erase leaves. (Seen in the field on an
S75: one FFS_0 block with 1,299 such bytes up to +0x12BFC and valid neighbours.) The mount erases
and formats those blocks, as the stock firmware does. A volume whose root record was in a lost
block mounts read-only, so nothing overwrites what is left.

## sieffs: the phones' own file system

`third_party/sieffs` is a C library without operating-system dependencies that reads and writes the
Siemens FFS in the stock's layouts (ELKA on the EL71, E71, S68 and C81; SGOLD2 on the S75; SGOLD on the
SGOLD phones) and in the stock's order of flash operations. Its facts are in
`third_party/sieffs/doc/stock-ffs.md`, its differences from the firmware in
`third_party/sieffs/doc/differences.md`. NuttX's binding is patch `0005-sieffs.patch`.

**Why sieffs:** the stock firmware and FW89 can use the same volumes. The layout keeps to the EL71's
program regions by itself ([hw/nor-flash.md](hw/nor-flash.md) fact 16). A small file costs its
bytes and one 32-byte index entry, not an erase block. littlefs doesn't suit this flash: with small
programs a real EL71 chip refuses its writes, and every file over about 1 KB takes a whole erase
block.

### Mount options

| Option | Value |
|---|---|
| `ids=` | ids the volume's index holds in the phone's drive table: EL71, E71 and C81 `0xC400`, `0x3000`, `0x2000`; S75 and S68 `0xFFFA`, `0xC00`, `0x1800` (FFS_0, FFS_1, FFS_2); every SGOLD `0xFFFA`, `0x1000`, `0x4000` (FFS, FFS_B, FFS_C; [hw/sgold-ffs.md](hw/sgold-ffs.md) fact 11). New records stay below it, because the stock firmware stops at boot on one past it. A volume that has such a record mounts all the same; it goes with its file |
| `chunk=` | piece size; 2048 by default, 1024 for SGOLD volumes (2048 for the SK65's `FFS`). The phones' `FFS_2` has 4096-byte pieces. A volume with larger pieces than `chunk=` doesn't mount (`sieffs: <name> has larger pieces than chunk=<n>`) |
| `records=` | records per erase block the index has room for. Without it, what the volume holds when it is full of whole pieces: two for each `chunk=`, or for each 2048 bytes if pieces are larger |
| `first=` | the block the scan starts at: 32 for the S75's stock FFS_0, as in the phone's block table |

If the scan fills the index, the mount is retried with twice the slots, up to 131,072, which hold
every id there is. When there is no memory for the index, or `/data` doesn't open for another reason,
nothing is formatted, the phone starts without it and says so once
(`ui: storage settings.drive_unopened`, `ui/port/sgold_format.c`).

sieffs doesn't write to a volume whose records contradict each other: one bad entry in one block is
enough. `sieffs: <name> READ ONLY: <n> read errors, journal <clear|pending>, block <n>` names the
reason (a block other than -1 is a reclaim that doesn't finish; with none of them it is a record or
a file's chain), `sieffs: <name> went READ ONLY while in use` the same after the mount. The phone
says once a start that `/data` is read-only, and `statfs` has 1 in `f_fsid.val[1]`.

### Behaviour applications see

- **Names** fold case; the case last given is kept. sieffs takes up to 126 UTF-16 units
  (`FW89_NAME_MAX_DATA`, `fw89_name_units()`), and a name has at most 255 bytes. A whole path has at
  most 511 bytes on every drive (`CONFIG_PATH_MAX`); a file further down is listed without its size. On a card with names that differ only in
  case, as Linux can make them, the one written the same way is taken.
- **A new file is written at its first `fsync` or its close.** Until then `stat` and `readdir` don't
  find it, though its name is taken. An existing file's new size is likewise visible only after
  `fsync` or close. The number of flash writes doesn't depend on how small the application's
  writes are.
- **One handle writes a file at a time,** and at most 25 files are open for writing. Another is
  `EBUSY`. `umount` is refused while files are open.
- **A file open for writing can't be deleted** (`EBUSY`), as on the stock.
- **A write-protected file** (attribute read-only; `stat` shows no write permission) isn't opened for
  writing (`EACCES`), on `/data` and on `/card`. It can be renamed and deleted; Files says first that
  it is protected. `chmod()` sets and clears the protection on `/data` only. A PC sees such a file as
  read-only over USB, and one it changes anyway is kept beside the PC's
  ([usb.md](usb.md#the-phone-writes-too)).
- **`rename()` never replaces a taken name** (`EEXIST`, `EISDIR`, `ENOTDIR`), on `/data` and on
  `/card`. Files asks for another name. Renaming a file to another case of its own name works.
  NuttX patch 0007 leaves this to the file system.
- **`statfs` counts 1 KiB blocks** and estimates the file data that still fits, after the driver's
  reserves. Metadata, fragmentation and index limits can reduce what one write fits.
  On the stock's volumes the reserves include 3/4 of the stock's own (about 300 KiB on the EL71's
  FFS_0): the stock stops, or logs an error, with less.
  `sieffs_obex_space` gives the stock's own calculation.
- **Low space:** while the screen is lit, the UI asks storaged once a minute for the room on `/data`
  (`ui/sdk/space.c`). Under 256 KiB, an erase block of the EL71, it shows one notice, because writes
  then wait for reclaims and soon fail. The next one comes only after there were 512 KiB free again,
  also over a restart (setting `space_low`). A read-only `/data` isn't reported.
- **A full `/data` can always delete.** Every other write leaves room for the directory record a
  delete writes, or is refused with `ENOSPC`. On a fragmented full volume, writes are therefore
  refused a little earlier. A volume that an older driver filled may still refuse a delete until
  something else frees a gap.
- **Folders** cost no erase block of their own.

### Compatibility with the stock firmware

The driver keeps the conditions the stock firmware checks at boot:

- One block always has room for the live records of the block the firmware would reclaim next.
  Without it the firmware stops with exit code `0x97`.
- No record's id is past `ids=`.
- The mount repairs what a power cut left, and only then writes: a cut entry is deleted, so is the
  second of two records with one id, and a cut format or reclaim is finished. The mount line says
  how many repairs it made.
- The driver uses the stock's operation journal for renames and moves. A writable mount completes a
  rename or move the journal still holds, undoes an uncommitted write, and finishes the stock's
  other operations when the files on the volume prove what was left to do. An operation they
  contradict, or a write whose data was complete, leaves the volume read-only, and it isn't
  formatted. All other cut operations are repaired from the tree.
- On SGOLD a writable mount repairs what one interrupted operation explains. After a cut in a
  truncation the old file comes back. At most one unlabelled block per volume is formatted, and only
  inside the stock's partition table. A flash error during a repair stops all writes until the next
  start, and that start offers no erase. A volume that can't be mounted counts as damaged.
- A volume whose root can't be read, or whose repair the flash refuses, mounts read-only. `format`
  never formats over it.

Checked in the emulator with the EL71v45 and S75v40 firmware: both boot on volumes FW89 wrote, list
and read all 70 test files, and FW89 reads back everything the firmware then wrote (710 and 772
files). Both report the free space the driver computes. The firmware boots on every image of an
interrupted driver operation in the test. After three kinds of cut (in a delete, a rename or a move)
it lists a file it can't open, which the driver's next mount repairs.

### Cost

Capacity of an empty volume (host, the driver alone; EL71 157 blocks, S75 317 blocks):

| File size | EL71 | S75 |
|---|---|---|
| 1 KiB | 30,909 files | 31,768 |
| 3 KiB | 11,419 | 12,550 |
| 10 KiB | 3,595 | 3,853 |

That is what the flash holds. The record index, in RAM, has room for a drive full of whole pieces.
A piece takes two records, so a file of up to 2 KiB takes two and a 20 KB file twenty. Three quarters
of the index's slots may be used, their number is a power of two, and a slot is 8 bytes:

| Drive | Records of a full drive of large files | Index | Room for |
|---|---|---|---|
| EL71, E71, S68, C81: 157 blocks of 256 KiB | 38,100 | 65,536 slots, 512 KiB | 49,152 records |
| S75: 317 blocks of 128 KiB | 39,800 | 512 KiB | 49,152 |
| S66: 138 or 143 blocks of 128 KiB, 1 KiB pieces | about 36,000 | 512 KiB | 49,152 |

Files of a few hundred bytes use up the index before the flash, after about 24,000 of them. The free
space `statfs()` gives counts the index and the ids as well as the flash, so the phone, USB and
Bluetooth show what can still be written. `sieffs.binding.*` in `test/host/sieffs` fills a drive of
each phone's size and mounts one with more records than its index was made for.

Flash operations against the stock firmware, in the emulator (one operation is one write-buffer
load or single-word program):

| Work | Stock EL71 | FW89 EL71 | Stock S75 | FW89 S75 |
|---|---|---|---|---|
| a 3,000,000-byte file | 51,075 | 17,586 | 74,150 | 63,128 |
| 200 files of 100–4096 bytes | 13,586 | 5,791 | 18,541 | 12,076 |
| 200 rewrites of a 300-byte file | 7,433 | 1,217 | 4,736 | 1,217 |

None of these made FW89 erase a block. sieffs erases to reclaim a block when no other has room,
inside the write that needs it. To spare writes that wait, powerd reclaims blocks of `/data` ahead
while the screen is off and nothing plays (`services/powerd/src/io.c`, log line `powerd: /data: N
blocks reclaimed ahead`). A buffer program is about 2 ms on the EL71 and an erase about 1 s by the
chip's tables. A write into a nearly full stock volume costs far more than its size.

Wear levelling: a reclaim takes the block with the most dead bytes (the stock, on its own accord, the
one with dead bytes and the fewest valid ones), and the lower erase counter breaks a tie. Both level
statically too, the stock at a difference of 16 erases. sieffs: after a reclaim, when a block's erase counter lags the highest by more than 64
(`wear_spread`), its records move so that the block is used again.

### Reading without the lock

Every program and erase of the data region (and EXIT's erase, through `fw89_data_hold()`) runs under
one lock, and a counter is odd while anything holds it. A read copies from the uncached data banks
without the lock if the counter is even before the copy and the same after it, and no NOR operation
is in progress. Otherwise it reads beside a program or erase, as below, or under the lock.
A mount makes about 200,000 reads on the S66, and
a mutex on ARMv5 is software atomics, so the lock would dominate the mount.

| | Counter, lock | Mount time, without against with the lock (emulator, memory timing on) |
|---|---|---|
| SGOLD2, `fw89_data.c` | `g_seq`, the MTD lock; also checks `hal_cfi_busy()` | EL71 143 against 173 ms, S75 366 against 452, S68 331 against 401 |
| SGOLD, `fw89_sgold_storage.c` | `bus_seq`, `bus_lock` (also covers pool switches) | S66: the lock cost 0.7 s of a 2.3 s mount |

The crash writer masks interrupts for each operation and leaves every partition in read-array mode,
so it needs no count.

### Reading while a block is programmed

See [NOR validation](nor-validation.md) for supported phones, timing measurements and test commands.

On both phone families `flash_program_range()` starts a command and publishes it after the
buffer confirm or the single-word write. The writer gives a ready thread at its priority a turn
and polls with interrupts enabled. A normal program takes less than the OS tick (10 ms).
The writer sleeps between polls only if a command takes over 4 ms. It withdraws the command
before verifying or loading another. The caller keeps the write lock, the source buffer and
the block until the last readback and relock. The updater, apps installer and EEPROM
windows use libnor’s synchronous program and erase wrappers. The panic writer has a
separate SRAM-only path so it can interrupt either scheduler without reusing its state.

The scheduler uses libnor's `nor_program_start_in_parts()`, `nor_poll()` and
`nor_get_read_access()`. Each command describes the current partition and excludes the
whole physical block, including bytes outside the buffer. A read in another partition
or on another die needs no command. The same-partition path requires the CFI program
suspend bit. On Spansion it also requires the S29WS256N ID, including word 0x0E.
An unprotected replacement die can suspend on any phone. The rules for changing
the sector's volatile protection (D38) still apply independently. See the
[command sequences](hw/nor-flash.md#reading-beside-a-program).

The reader asks libnor to suspend, copies up to 2 KiB and resumes before letting another
task run. IRQs run during the wait and copy. Only one pause is allowed per command.
If the chip does not confirm within 200 µs, the reader takes the ordinary lock path and no
more programs are suspended until restart. The writer handles a late acknowledgement.
Only time spent running counts toward the program timeout. The crash writer also handles
a suspended program before writing EXIT.

This is an MTD read path. Separate mounted volumes can use it while sharing a chip.
The file system still serializes access to a volume's changing indexes and scratch buffers.
The debug command `fw89 rww program` checks a known file extent directly at the MTD layer
while another thread writes, then checks the files through sieffs.

### Reading while a block is erased

An erase takes about a second by the chips' tables. A reader has two things in its way: the file system, whose
tables a write is changing, and the chip, whose busy partition returns status instead of data.

**The file system.** A reclaim is two halves (`sieffs_gc_begin()`, `sieffs_gc_end()`). The first
moves the block's records to other blocks and marks its header (state 0). The erase follows, done by
the caller, and the second half writes the new header. Between the halves nothing in the volume's
tables leads to the block, no other operation is under way and the driver's buffers are free, so
every reading call works as always. A changing call is refused (`SIEFFS_ERR_BUSY`), and the caller
keeps it out with a lock of its own.

The NuttX glue (`fs/sieffs/sieffs_vfs.c`) does this before each changing call: while the next record
would need a reclaim, it reclaims in halves and lets the volume go for the erase; readers still wait
while the first half moves records. A change to an almost full volume can need several reclaims.
After each the volume is whole again, and the change of a more urgent thread that waits goes first. A
reclaim that is only found necessary inside a call, such as one that replaces a large file in a single
write, still erases inside it, with the volume held.

**The chip.** `flashmap_erase()` publishes the block it erases and polls it. A read of `/data` then
goes one of three ways (`flashmap_read_beside()`):

| The bytes are in | The read |
|---|---|
| another partition, or the other die | copies at once: read-while-write |
| the partition being erased, erase suspend on | suspends the erase (`0xB0`), copies, and leaves it suspended for the reads that follow |
| the partition being erased, erase suspend off or not supported | waits for the end of the erase |

The erase owner resumes after 1 ms without a read and stops accepting work 8 ms
after suspension. Each resume gives the erase at least 4 ms of running time before the
next suspension. Intel resumes with D0 and Spansion with 30. A write admitted during
the interval can extend it through the write’s own completion and relock.

### Programming during an erase

With `erase_suspend` on, a disk writer may borrow the pause or request one itself.
The PRI table must also allow programming during erase suspend. The write must fit in
one buffer, in another physical and logical block of the same partition. A writer
arriving too early, a larger write or a different partition takes the ordinary lock.
This applies to the SGOLD stock and pooled disks and the SGOLD2 data disk. A volume's
own change lock still serializes writes within that volume.

The erase owner keeps its locks and the storage sequence stays odd. The second writer
reserves the bus with preemption held, then releases preemption for the write. It
verifies the bytes, restores the Intel block lock and immediately resumes the erase.
Spansion uses the protection checked at mount, with no DYB changes during a pause.
No other writer can join. On a nested timeout with unresolved chip state, further
commands are blocked until reset.

Readers always exclude both target blocks. During an Intel program a reader in a
third block can suspend the program once if supported, copy its data and resume the
program. A Spansion reader in that bank waits because a `0x30` after a program completion
race could restart the erase. Other partitions remain readable during a confirmed
program. A panic drains the inner program before resuming the outer erase and writing
EXIT. See [NOR commands](hw/nor-flash.md#reading-beside-a-program).

### Locking and recovery

Opening a file reads the
records of its directory, which every change in the directory writes anew somewhere else.

The lock order is the same for both paths. An admitted nested writer uses the erase
owner’s reservation and never acquires the MTD or flash locks a second time.

| Lock | Held by | For |
|---|---|---|
| the volume's change lock (`change`) | every call that can write | the whole call, erases included |
| the volume lock (`lock`) | every call | the call, but not an erase between the halves |
| the MTD's lock (`fw89_data.c`) | programs, erases, `fw89_data_hold()`, reads that have to wait | each operation |
| the flash lock (`flashmap.c`) | programs and erases of `/data` and of the apps area | each operation |

The program and erase states share a counter. A reader and the writer change them with preemption
off, and each change counts up. A reader copying with preemption on checks the count after at most
2 KiB. If it changed, the operation may have ended under the copy. After four tries the read
waits like one that can't go beside. A read that waits for the MTD's lock looks again every 10 ms.

**What can go wrong:**

- *Power fails in the erase, suspended or not.* The flash holds what a cut reclaim always left: the
  records are in their new places and the block's state is 0, so the next mount formats it. Readers
  write nothing. A simultaneous write on a second volume can also be interrupted.
  Recovery of that volume follows its own record state.
- *The chip doesn't confirm a suspend within 10 ms.* The read waits for the end of the erase like one
  without suspend, and suspend stays off until the next start (`data: erase suspend failed`). If the
  chip suspends late, the thread that erases sees that in the status register and resumes it.
- *The erase itself exceeds its limit.* Only the time it ran counts, not the time it was suspended.
  Then the rule for every timed-out operation holds: no command and no read of the flash until the
  chip is known to be ready.
- *A crash during a suspended erase.* The crash writer resumes it and waits for its end, as for one
  that runs, before it touches the flash.
- *A change is under way (an update of a file, an installation).* It waits at the change lock for
  the erase to end, as before. Readers see the volume as it was between two changes.
- *Code.* `/data` never shares a partition with code that runs in place, and the functions that
  suspend, copy and resume the erase run from SRAM or from the partitions of the code.

**The switch.** Erase suspend is off unless powerd's setting `erase_suspend` is 1, because no phone
has proven it. `fw89 powerd set erase-suspend 1` on an image turns it on at once and for later
starts, those of an image too, and `0` turns it off. Reads of other partitions don't depend on
it.

To test on a phone (EL71 or an S75 with Intel chips): fill `/data` to about 90 % with music, play a
song from it, and delete and copy files over USB for some minutes, first with the switch off and then
on. The log has a line for each erase that was suspended (`data: block N erased in … ms, suspended …
times`). With the switch on the music must not stop, the copied files must read back the same, and no
`data:` error may appear. Then pull the battery a few times during a copy: the next start must mount
`/data` read-write. `data: erase suspend failed` means the chip doesn't do it FW89's way: turn it off.

`flashmap.cfi_intel` runs a writer and two readers against a model of the EL71's chip, switched at
any point and in the middle of copies, and the faults above; `sieffs.binding.erase.*` reads the volume
during each erase of a full drive, and `sieffs.binding.turns.*` replaces a file between the erases of
another thread's change. In the emulator `nor-data` reads a file while a block is
erased, with erase suspend both on and off. It checks the bytes, independently of whether
the file and the erase happen to share a partition.

The SGOLD phones share this code (`platform/flashmap/flash_ops.c`): a read of another partition, or on
the SK65 of the other die, goes beside the erase, and otherwise waits for `bus_lock`.

## Updating a file safely

A power cut must leave the old file or the new one. `lib/safefile` does it, on `/data` and `/card`:

1. Write `<name>.tmp`, `fsync`, close.
2. Remove `<name>` and rename the `.tmp` to it.
3. A reader that finds `<name>` missing and a complete `<name>.tmp` finishes the rename. A stale
   `.tmp` next to a valid `<name>` is deleted.

Never rewrite a file in place with `O_TRUNC`. The format of a file must let its reader tell a
complete `.tmp` from one that was cut short (a size, a checksum or an end mark such as mediad's
`#FW89-QUEUE-END`). The caller passes that check to `safefile_recover()` or `safefile_open()`. If
the rename fails after the target was removed, commit tries once more and otherwise keeps the
complete `.tmp`.

## FW89's own files

Everything FW89 writes for itself is under `/data/fw89var` ([D113](decisions.md)), on every board.
The folders are the `FW89_VAR_*` macros in `platform/include/platform/paths.h`; apps use
`FW89_DIR_VAR` in the SDK's `fw89/fs.h`. The lint rule `fw89var-path` refuses the path spelled out
anywhere else. What each folder holds is in
[debug-console.md](debug-console.md#fw89s-own-files-on-the-phone).

- The user's folders (`Java/<Game name>`, music, pictures, sounds, documents) stay where the user
  sees them. FW89 creates only the ones it needs.
- Files shows `/data/fw89var` like any other folder.
- **Without a mounted `/data`,** the system log goes to `/card/fw89var/logs/dmesg.log` and returns
  to `/data` as soon as that mounts. Otherwise only debug commands put FW89's files on the card (the
  benchmarks' results in `/card/fw89var/logs`). `fw89 dmesg` and Developer's System log page show
  the last 16 KiB from RAM with no disk at all.

## A format that was cut

A volume with no root and no records (its format was cut by a power loss) mounts empty and
read-only. FW89 doesn't format it by itself ([D125](decisions.md)):

- Once a boot, after the boot screen and the PIN, the UI asks about each such drive: **Format** or
  **Not now**. Not now leaves it read-only until the next boot. Settings → Storage has a "Finish
  format" row while such a drive exists.
- The press that lights a dark screen isn't an answer. A call, an alarm, an error or a system dialog takes the
  question away, and it is asked again afterwards. Erase drives is cancelled by them instead, until
  the erase starts.
- This covers `/data`, `/cache` and `/config`, the stock's volumes and FW89's own, on NewSGold and
  SGOLD. A drive that is read-only for another reason isn't offered.
- `fw89_storage_cut.c` keeps each drive's mount options. `fw89_storage_format_cut()` formats it
  through a second mount, while the empty one stays in its place, and then mounts it again. A drive in
  use isn't formatted (`EBUSY`).
- An entirely erased data region on NewSGold mounts the same way, and the UI formats it at once,
  without a question, before anything reads `/data` (`ui_format_first()`). If that fails, the
  question comes as after a cut. An image without the UI formats it at the mount.
- Both formats show their progress: the drive's blocks, erased or found blank.
- The log has one line per drive found and one per decision, for example
  `storage: /cache: its last format was interrupted, read-only until formatted`.
- **Limit on SGOLD:** the question comes only if every block of the volume (at most one excepted)
  already has the volume's label and none has a finished header. After any other cut the storage
  counts as missing or damaged, and the next start shows the setup screen, which offers to replace
  all drives with one empty drive.

## Erase drives

Settings → Storage → Erase drives turns the whole data region (on SGOLD, FW89's disk) into one empty
FW89 volume, on every installed image ([D96](decisions.md)). RAM boots and the S66 shell don't have
it. After it, only a full backup brings the stock's files back.

- Nothing is erased unless every volume unmounts, and no data block may stay protected by the chip
  ([above](#a-chip-that-starts-protected)) or share a read-while-write partition with code FW89 runs.
- **The user chooses the sizes** ([D154](decisions.md)): ←→ goes through what the phone's flash allows,
  application area and drive side by side. It starts at the present sizes, and on a phone with the
  stock's volumes at the default ones. `fw89_storage_splits()` lists them, on SGOLD2 none with an
  application area below the default but the phone's own; those with a sector in the drive that is known
  to stay protected or no partition for the installer are left out.
- **It never erases installed packages.** For a smaller application area the store first closes what
  runs and packs every record below the new border (`sdk_store_evacuate()`). If they don't fit, the
  screen says so, nothing is erased, and the choice comes back.
- **It needs a charged battery:** a level of 0 % or a failed reading refuses it with *Check the battery*.
  On a phone whose battery FW89 can't read at all ([hw/sgold-generic.md](hw/sgold-generic.md)) the
  question asks to charge the phone fully first and then goes on, as an update does
  ([D147](decisions.md)). Drive sizes does the same.
- `/data` is always erased, also when it only gets larger.
- It erases from the top down, the application area's former end last, and moves the border before the
  format. A cut of power at any point leaves every package, and the border where it was or at a
  place above them; Erase drives then finishes the job, perhaps with the sizes chosen again.
- SGOLD2 phones never offer it at start; they format an erased region without a question. With an unknown
  layout nothing is mounted until the user chooses Erase drives.
- The screen shows blocks done, the time left, then "Formatting…" and "Checking…". The UI holds a
  powerd inhibit for the whole time.
- It ends with one console line, `storage: erase timing blocks=… erased=… … result=…`
  ([hw/nor-flash.md](hw/nor-flash.md#not-established)).
- A block is skipped only if its erase is known to have completed
  ([hw/nor-flash.md](hw/nor-flash.md#skipping-erased-blocks)).

## Memory card

`hal/mmci` (or the S66's bridge driver) and `platform/sd` give the block device `/dev/mmcsd0`.
`services/storaged` probes the card at boot, at every card-detect edge and when the card stops
answering, mounts it at `/card` and
publishes `BUS_TOPIC_STORAGE` events. The UI must not assume a card.

| | EL71, E71, S75 | S66, S65, SP65, CX75, M75 |
|---|---|---|
| Controller | PL180 with DMA ([hw/mmci.md](hw/mmci.md)) | the display bridge ([hw/sgold-s66-card.md](hw/sgold-s66-card.md)) |
| Cards | SD, SDHC, MMC, RS-MMC, MMCmobile | MMC sequence first, then SD; byte and sector addressing |
| Card detect | EL71 active high and needs card power, so `MMC_VCC_EN` stays on while the slot is empty; S75 active low | active low |
| Writes | yes | yes; not yet seen on a phone ([hw/sgold-s66-card.md](hw/sgold-s66-card.md#fw89-driver)) |
| Power | the clock stops between transfers | card and bridge sleep 5 s after the last access; another card, or one changed meanwhile, counts as removed |

**Which FAT a card has** is told as PCs and the stock tell it (NuttX patch 0041): a boot record without root
entries or without a 16-bit FAT size is FAT32, however few its clusters; of the others FAT12 has up to 4084 clusters
and FAT16 up to 65524. A wrong limit writes entries of the wrong width and loses files. The free count and the next
free cluster of a FAT32 card's info sector are believed only if all three of its marks are right. A card without
such a sector is mounted all the same: its free clusters are counted at the first `statfs`, which reads the whole
FAT, the search for a free one starts at the front, and that sector is never written. A card whose info sector
can't be read isn't mounted, as in the stock.

The S68 has no slot. A card whose CSD marks it write-protected mounts read-only (NuttX patch 0003).
Names on `/card` are up to 255 bytes. File times on the card are local time, as the stock and PCs
write them (NuttX patch 0039; `rtc_local()` and `rtc_utc()` in `platform/rtc.h`); on `/data` they are UTC,
as on the stock. `stat` gives UTC on both. Each time is converted with the offset of its own day, as the
apps show it, so a file of January keeps its time and its `st_mtime` when summer time begins. After a
change of the time zone the card's files have another `st_mtime`: what keeps one to find a changed file
keeps `rtc_local()` of it (mediad does, so it doesn't read every song again). Bus speed, DMA and the
identification sequence are in [hw/mmci.md](hw/mmci.md#sequence).

**A card with sectors that can't be read or written** loses what is in them, and nothing else (NuttX patch
0045). A read of a file fails with `EIO` at that place. In a folder the entries before it are listed and can be
opened; what depends on the rest, as the end of the listing, a name that isn't found before it or a new
entry, fails with `EIO`. So does a folder whose clusters lead back into themselves (patch 0046). Data that
couldn't be written is an error of the next access to the file, at the latest of `close()`. A rename or move
that fails leaves the file or folder under one of the two names (patch 0047).

### Formatting a card

Settings → Storage → Format card asks, then gives the card one partition with a new file system. The
stock does the same with a partition table, two cleared FATs and the type by size. `lib/cardfat`
plans and writes it, `storaged_format()` runs it on a thread of its own:

| Card | FAT | Cluster | Cluster 2 starts on a multiple of |
|---|---|---|---|
| up to 64 MiB | FAT12 | 8 or 16 KiB | 8 or 16 KiB |
| up to 1 GiB | FAT16 | 16 KiB | 32 or 64 KiB |
| up to 2 GiB | FAT16 | 32 KiB | 64 KiB |
| up to 4 GiB | FAT32 | 16 KiB | 4 MiB |
| up to 64 GiB | FAT32 | 32 KiB | 4 MiB |
| over 64 GiB | FAT32 | 64 KiB | 16 MiB |

- **Refused:** without a card, on a write-protected one, while a PC has the USB drive, while paged
  code is read from the card. What still
  has a file open gets the `STORAGED_EVT_LEAVING` event and 3 s to close it, as for USB; after that
  the format is refused and the card stays as it was.
- **Order:** the partition table is cleared first and written last. After a power cut or a pulled
  card in between, the card has no file system rather than half of one, and it can be formatted again.
  Settings says so after a pulled card, and until then the phone says "Can't read the card".
- A cable plugged in during a format shows the PC an empty slot until the format is done.
- Folders aren't made in advance: each app makes its own when it first saves to the card.

To test on a phone: format an MMC card up to 1 GB and an SDHC card in Settings, on battery; write
photos and music from the phone and over USB; look at the card on a PC (`fsck.vfat -n` or Windows'
error check finds nothing) and in the stock firmware, which has to list and play the files.

Also: a 64 MB card (FAT16 near its lower limit) and a 2 GB one, formatted in Settings, then written to by the
phone and checked on a PC (`chkdsk`, `fsck.vfat`); and how long the first look at the free space takes on a
large FAT32 card without a usable info sector, when the whole FAT is read (the emulator's card is too fast
to tell).

## Tests

| Test | What it covers |
|---|---|
| `test/emu/nor_data.py` | `/data` on the image: preloaded volume, persistence, overhead, read-while-write proof, power cuts, `fw89img verify`; `--only rate` prints updates per second |
| `test/emu/ramboot_test.py` | a RAM boot's three stock volumes, a nearly full FFS_0, filling to `ENOSPC` |
| `test/emu/erase_drives_test.py` | Erase drives with the largest and the smallest application area, and Drive sizes both ways, each with a reset during it; packages, and with Drive sizes files, survive; `--spansion`: the same on a chip that starts protected, with the sectors unprotected at each start |
| `test/emu/sgold_format.py` | the same on the S66, and its setup at start |
| `test/host/sgold_storage` | cuts of power at many points of Erase drives and of Drive sizes, on layouts A and B; a disk too full for the size; blocks moved within the rule of the EL71's chip for programs |
| `test/emu/cut_format_test.py` | a cut format: the question, Not now, Settings, Format (EL71, S75, S66) |
| `test/emu/sgold_noffs.py` | an SGOLD stock whose layout doesn't match: RAM file systems |
| `test/emu/card_test.py` | the card: none, directory, image, hot plug, long names, formatting |
| `test/host/fat/test_fat.c`, `run_fat_test.py` | NuttX's FAT driver with the patches on FAT12, FAT16 and FAT32, `fsck.vfat` after each case: sizes, names, moved folders, listings, a full or pulled card, sectors that fail, damaged folders |
| `test/host/fat/test_cardfat.c`, `run_cardfat_test.py` | a formatted card's layout for every size, a cut at each write; the FAT driver writes into the first and last clusters or fills the card, `fsck.vfat` before and after, 64 MiB and 2 GiB exactly |
| `test/host/fat/run_limits_test.py` | the same on cards on both sides of 4084 and 65524 clusters, small FAT32 cards, and FAT32 cards with a damaged info sector or none |
| `test/host/flashmap`, `test/host/sieffs` | identify rules, the border, chip models, the driver's rename and power-cut rules |
| `test/host/lib/test_safefile.c` | every cut point of a safe update |

Tests start with an empty, formatted `/data`: `tools/fw89.py` makes it once per layout
(`build/data-empty/`). `--blank-data` leaves the region erased instead. A format of an erased region
takes about 2.4 s on the emulated EL71 (its chip has a blank check) and about 270 s on the S75.
`tools/fw89.py mkdata` makes an image with files in it.

## Not established

- `/data` was verified in the emulator and on the host. The time a large write or a reclaim takes on
  a phone isn't measured.
- The stock firmware has read only files up to 2 KiB that FW89 wrote; a file of megabytes hasn't
  been tried.
