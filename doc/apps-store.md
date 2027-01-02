# Installed packages and the apps store

How FW89 runs apps, programs and libraries that aren't part of its image: the flash area they live
in, the on-flash format, linking and relinking, the installer, `/app`, what the image ships as
packages, limits and tests. How to build a module or a package is in
[../sdk/guide.md](../sdk/guide.md). The flash maps are in [storage.md](storage.md).

## Overview

A **module** is one relocatable ARM ELF file built with the SDK: a UI app or a console program
(`.elf`), or a library (`.so`). A **package** (`.pkg89`) is a ZIP of prelinked `modules/*.bin` modules and `share/` files,
installed together. A `.pkg89` can also hold packages: installing it installs each of them.

- **Opened** from a file, a module is loaded into RAM, linked and run
  ("Running an .elf from RAM", below).
- **Installed**, it is linked once for a fixed place in the apps area and runs there **in place**.
  Its code takes no RAM, and opening it takes about 0.1 ms.

Installing is needed because code on `/data` or the card can't run where it is: a file's blocks
are scattered and move, and the card isn't memory-mapped. NuttX's own in-place formats don't work
here: NXFLAT and position-independent ELF failed on this port, and both forbid calls from the
firmware into the app, which is all an FW89 app is.

| Part | Where |
|---|---|
| The store: records, install, relink, compaction | `lib/appstore` (POSIX, also built for the host) |
| The ELF linker | `lib/elfload` |
| The spans and pieces of the area, and its writes | `fw89_apps_area.c`, `fw89_apps_flash.c`; `platform/apps_area.h` |
| Page mappings and code protection | `platform/memprot.h` |
| The phone's store: jobs, closing apps, titles | `sdk/src/store.c` (the zip reader: `sdk/src/pkgzip.c`); API `fw89/system/store.h` |
| The packages as a user sees them | `sdk/src/store_packages.c`, host test `test/host/sdk/test_store_packages.c` |
| `/app` | `fw89_appfs.c`, NuttX patch `0012-fw89-appfs` |
| Programs and apps from files | `sdk/src/program.c`, `platform/program.h` |
| Host tools | `tools/sdk/fw89pkg.py`, `tools/appstore/`, `tools/apps_image.py` |

## The apps area

| Phones | Starts at | Default, and the smallest offered | Largest |
|---|---|---|---|
| EL71, E71, S68, C81 | A0800000 | 16 MiB | 24 MiB |
| S75 | A0800000 | 16 MiB | 22 MiB |
| SGOLD layout A (S66, S65, …) | flash offset 1000000–1800000 and on | 8 MiB | 14 MiB |
| SGOLD layouts B (C75, CX75, …) | A0000–200000, 220000–800000 and E00000–1200000 and on | 11.375 MiB | 17.375 MiB |

- It ends where `/data` starts. The user chooses that in Settings → Storage → Erase drives, and with
  the stock's volumes it has all they leave unused
  ([storage.md](storage.md#the-border-between-the-apps-area-and-data)).

- The area lies within ARM `BL` reach (32 MiB) of the core, so installed code calls the core
  directly. boardgen and fw89img refuse a map that breaks this.
- **A module with hot code lies below A1800000.** Its hot code runs at 9F800000 and up and branches to
  the rest of the module and to its veneers, which `BL` reaches up to 32 MiB away. That is the end of a
  16 MiB area, and of the first piece on SGOLD layout A. In a larger one, modules without hot code and
  packages' files move past it when they are in the way of one that has some.
- If the image runs past the fw region, the area starts at the erase block after its end.
- The area is known only once the storage has found where `/data` starts, and on SGOLD the phone's
  layout ([storage.md](storage.md#flash-maps-of-the-sgold-phones)).
- A RAM boot has no apps area: its core isn't the one the packages are linked to. Its packages run from
  memory ([Without installing](#without-installing)).

### Pieces: what the phone may write

Programming or erasing a block makes its whole read-while-write partition return status.
`apps_area_pieces()` therefore cuts the area at partition boundaries, and the boot log prints
each piece (`apps: piece <start>-<end> writable|flasher only`):

| The partition also holds | The piece is |
|---|---|
| nothing else | writable |
| something FW89 reads while it runs: the core, the image's tail, EELITE | "flasher only": the store runs records there but never writes them |
| something another writer changes: `/data`, a stock volume | left out |

EL71, E71, S68 and C81: writable while the image fits the fw region. With the image's tail in partition
1, the EL71 and E71 can still write from A1000000 on; sizes that would leave them nothing to write
aren't offered. S75: all writable with an image. A
image that reaches into partition 4 makes that partition flasher only.

SGOLD layout A: all writable. Layouts B: BCORE, FW89's Start and the stock's table are in the partitions
0–400000, so 400000–800000 is writable ([hw/sgold-flash.md](hw/sgold-flash.md#apps-area)). The part from 1800000 (A) or E00000 (B) is all
writable.

### Writing safely

- Only the store's code calls `apps_area_program()` and `apps_area_erase()`. Neither they nor
  `fw89/system/store.h` are in the SDK's export table, so no package can install, uninstall or write
  the area.
- One erase block at a time: take the flash writers' lock (`fw89_data_hold`, on SGOLD the storage's
  bus lock), map the block uncached and writable (`memprot_flash_open`), open the NOR driver's
  window for that block alone (`hal_cfi_apps_open`), write, then close everything again.
- On a Spansion S75 or C81 the sector's volatile protection bit (DYB) is cleared around the write and set
  again after it. The non-volatile bits are never touched
  ([hw/s75-flash-boot.md](hw/s75-flash-boot.md)).
- The area is mapped cached and read-only, like the core. `memprot_flash_cache()` does this for the
  part from A1000000 on once the border is known, and on SGOLD for all of it.
- Nothing installed runs during a write, because a write may move any record.

## The record format

The area is a set of append-only records. A record starts on a 4 KiB page:

| Offset | Contents |
|---|---|
| +0 | control region, 1 KiB: the commit word at +0 and the dead word at +32, each alone in the first 16 bytes of a 32-byte segment |
| +1024 | header: magic `FW89APP3`, sequence number, sizes, CRCs, core id, addresses, offsets of the tables (`struct hdr` in `lib/appstore/src/record.h`) |
| after it | name, version, bundle and manifest; relocation streams; imports; exports; providers; then code from the next page, hot code, the data image |

This layout satisfies the EL71's 1 KiB program regions
([hw/nor-flash.md](hw/nor-flash.md) fact 16): the state words stay in a control-mode region, and
every other region gets one buffered program from its first byte. **Don't move the state words into
the header's region**: the chip refuses the second program and every uninstall fails.

- **Writing:** header and body are programmed once, one call per 4 KiB page, read back and checked
  by CRC, then the commit word is written. A record without it is garbage that the next install
  erases.
- **The apps file's records win:** a PC's file may end before the area does, so records above its end stay, with
  higher sequence numbers than the file's. Each record therefore has a stamp in its header. The PC tool
  makes the file's from its core and packages; the phone takes over the one of the newest record below
  A1000000, which every file covers, for whatever it writes. Of two records with one name, the one with that stamp is live.
  A phone's own packages above the file so stay installed when a new one is flashed. Records of
  versions without stamps have 0.
- **The newest wins:** among committed records of one name and stamp, the highest sequence number is
  live. A power cut at any write leaves the old module or the new one. Two exceptions: a module
  [updated in place](#updating-in-place); and when packages are
  installed again and a new one finds no free run of pages, the old copies of all packages still to
  come are removed at once (`appstore_replacing()`), except modules just found unchanged. A power cut
  then leaves them to install again. They stay if the new one would have no room without them either,
  for example because its erase blocks hold parts of apps that can't move: the install fails then, and the
  old version still runs.
- **Removing:** the dead word is written. A record in a flasher-only piece can't be written, so a
  tombstone record (kind 5) in a writable piece hides it.
- **Nothing is on a disk,** except while a module is
  [relinked where it lies](#relinking-without-room-for-a-copy). The store's whole state is these records.
  Pages that hold anything else are treated as foreign and erased before use.
- **Pages that read FF** are free only in a block whose last erase is known to have completed
  ([D134](decisions.md), [hw/nor-flash.md](hw/nor-flash.md#skipping-erased-blocks)). That holds for:
  - a block that has a live record at the mount: only blocks without one are erased (a relink in place
    keeps the block's contents in a file meanwhile, and the mount ends it), and none is programmed
    before its erase is known to have completed;
  - a block the store erased itself since the mount;
  - a block that reads all FF and passes the chip's blank check (EL71, E71, S68; about 3 ms, when
    room is first looked for).

  Any other block, also one with only dead records and free pages, is erased once before it is used.
  The store keeps this in RAM only (`appstore.whole`), so it doesn't matter who wrote the area: the
  blocks that flasher89, the updater or the PC tool filled have live records, and the empty ones are
  checked or erased. On the S75, S65 and S66 the first use of an empty block after a start costs an
  erase. No space is lost: a block in doubt has no live record, so it can always be erased.
- **A start sums only what it doesn't know.** The list `/data/fw89var/settings/packages` names the
  records found whole: address, sequence number and body CRC. A start of the same build takes them as
  they are and sums the others; the header's CRC is checked always. The list is written 20 s after a
  start that summed something and after each of the store's jobs, and is deleted before the first
  erase, so a power cut at any point leaves either a true list or none. Another build sums everything,
  since it may have come with an apps area over the cable. An apps area flashed over the cable without
  the firmware, and cut short, isn't noticed. The log says `store: N records summed`.
- **Compaction** runs when an install doesn't fit otherwise: live records move out of the run of
  blocks with the least live data, which is then erased.
- **Packing for a smaller area** (`appstore_evacuate()`): the largest record above the new end goes
  first, if need be into blocks whose smaller records make way for it. What is installed is the same at
  every step.

Kinds: 1 console program, 2 UI app, 3 library, 4 a package's `share/` files, 5 tombstone.

### Relocation streams

A record keeps the relocations that a move or a relink can change, so it needs no `.elf` for either.
The addend stays in the relocated word. Kept are:

- every word that refers to an import;
- pointers (ABS32, TARGET1) into the module's own regions;
- PC-relative words from one region to another or to an absolute address. Code moves with its
  record while hot code and variables stay at their window addresses.

Not kept: PC-relative words inside a region, pointers to absolute addresses, `R_ARM_NONE` and
`R_ARM_V4BX`.

Positions run over the regions as if laid end to end: code (veneers included) from 0, hot code from
up4(code size), data from that plus up4(hot size). Every number is ULEB128.

```
block   := stream*                       keys strictly increasing
stream  := key, count, len, then len bytes of items holding count sites
key     := 2 k + 1                       the sites that use import k (any region)
         | 2 (8 src + 2 tgt + pcrel)     sites in region src (0 code, 1 hot, 2 data) aimed at
                                         region tgt (3: an absolute address), PC-relative or not
item    := q << 2 | t                    a site 4 q bytes after the previous one (the first:
                                         after 0); t: 0 ABS32, 1 CALL, 2 JUMP24
         | q << 2 | 3, byte e [, bitmap] e & 3: added to the position; (e >> 2) & 7: the type
                                         (ABS32, CALL, JUMP24, TARGET1, REL32, PC24, THM_CALL);
                                         0x20: the .elf had a BLX there; 0x40: zero; 0x80: a
                                         bitmap follows, bit i: another site of the same type
                                         4 (i + 1) bytes on (at most 32 bits). The last site
                                         is the next item's previous one.
```

The header gives the block's offset and length and two counts to check it against: `nrel[3]` (sites
per region) and `ncross` (PC-relative sites between regions). FFmpeg's streams are 11 KiB against
409 KiB as a list, and the Java VM's 17 KiB against 655 KiB.

A move or relink changes each kept word in a copy of the record and writes the copy as a new record:

- **Own words** gain the move of their target region; PC-relative ones also lose the move of their
  own.
- **Imports:** the addend is read back from the word using the import's old address and veneer, and
  the word is linked again with `elfload_apply`: through a veneer if out of reach, BLX for
  Thumb.

## Linking and relinking

- **Imports are by name,** with their provider (the core or a library) and an optional minimum
  version. Calls are direct, with no table lookup at run time.
- **Shared structures carry versions.** A module is refused if it was built with a structure version
  the firmware doesn't accept for a function it calls.
- **What makes a record stale:** at each start the store looks up every core function a module
  imports and compares its address with the one in the record's veneer, and the structure versions
  with the manifest's. A record is stale if one differs or a function is gone, or if a library it uses
  has another sequence number than the one it was linked against. The header's core id is the constant
  `APPSTORE_CORE`; records linked by cores that kept a hash of their exports there are relinked once.
- **A new image seldom needs a relink:** the exports keep their addresses ([Fixed slots](#fixed-slots)).
  When something did move, the store relinks the stale records at the first start, as a job
  ("Updating apps 3/8" with a bar). The phone stays usable, but no package opens until it is done.
  Relinking 17 records takes about 15 s in the emulator with the EL71's flash times (3.8 MiB
  programmed).

| State | Meaning |
|---|---|
| ready | linked against what is installed |
| waiting for X | a library is missing or too old; linked when it arrives |
| needs rebuild | an import is gone or a structure changed, or it is for another SDK ("Not for this firmware"); the other modules keep working |
| stale | relinked at the next start, once there is the room that Settings → Apps names for it |

Install order is free, circular dependencies are refused, and the last install of a name wins.

### Relinking without room for a copy

A relink writes a second record and then retires the first. On SGOLD the area has 8 MB, so a large
module such as Agave often has no room for that, even after compaction. It is then changed where it
lies (`rewrite()`, `change_record()`). Its regions keep their addresses, so only the words that depend
on its imports change, and the header: for one function that moved, two or three erase blocks.

1. Every word that changes is worked out, as it will be, and written to
   `/data/fw89var/settings/packages.words`.
2. For each erase block with such words: its new contents, whatever else is in it included, go to
   `packages.block` beside it. Then the block is erased, programmed and compared, and the file removed.
3. The record's CRC is checked and the first file removed.

- **A power cut at any write loses nothing.** The mount writes the block of `packages.block` again,
  also when it reads right, before it looks for records. The module is then stale, opens for nobody and
  isn't given out by `/app`. The relink job goes on with the blocks that still differ. Since the
  file has the new words themselves, writing one twice does no harm.
- **Its neighbours** in those blocks stay where they are. If one is in use, the relink waits for the next
  start. Users of a library stay as they are: what they call keeps its address.
- **The files must belong to the area.** They count only if they make the record whole (its CRCs) and,
  for the block, if the headers of all records outside it are the same as when it was written. After an
  apps file from a PC, an uninstall or an update of the module they don't, and are removed.
- **Room on `/data`:** one erase block and 8 bytes a word. If it isn't there nothing is written, and the
  module stays stale. Opening it names the space that is needed and the other ways: uninstall a large
  app, or install it again, which replaces the old record. That number (`appstore_relink_needs()` and an
  eighth) counts every word that calls out of the module, so it is enough whatever moved. The files are
  never on the card, which may be out at the next start.
- **If the flash refuses a write** the store writes nothing more until the next start, which tries again.
- A record in a flasher-only piece can't be changed and needs room for a copy.

**Firmware-only names.** `sdk/exports-firmware.txt` lists core functions that only FW89's own
packages may import (`fw89pkg.py elf --firmware`, manifest `firmware=1`). They are internal and
change with the core. **Known risk:** a firmware package from another build runs against the new core
if its names are there, and an internal structure that changed between the two builds isn't noticed.
Always flash the core with the packages of the same build.

### Fixed slots

`sdk/slots.txt` gives every function packages link to (the exports, and the stand-ins of
`sdk/src/program.c` and `threads.c`) a slot: a place, a size and an instruction set that stay the same
in every image. `tools/sdk/slots.py link` runs the image's link command and fills the slots:

- **A function that fits its slot lives in it.** Packages call it directly.
- **Any other has a jump in its slot** (`ldr pc, [pc, #-4]`): one that outgrew the slot or changed its
  instruction set, until the next merge gives it a larger one; one over 512 bytes, one the boot code needs at the image's start, and the compiler's
  helpers that share a section. Calls inside the core don't use the jump.
- **The slot of a function that is gone** returns `-ENOSYS`. The store doesn't let a package get that
  far: the name isn't exported, so the package needs a rebuild.
- After the link the tool checks every address in the ELF and deletes it if one is wrong.

| Slots | Start |
|---|---|
| flash, SGOLD2 images | 0x10000 in the image (A0090000) |
| flash, SGOLD images | 0x4000 in `.text` (A0844000) |
| functions that run from SDRAM | the start of `.sdram_text` (A8000000) |

A new slot has half the function's size to spare, at least 32 bytes, for the largest of the builds it
was measured in, and starts on a cache line. RAM boots and the S66 shell have no apps area and no slots.

**After adding an export** there is nothing to do: the build gives it a provisional slot after the others.
`scripts/save-layout.sh` records it when the branch is merged ([image-layout.md](image-layout.md#recording-the-places)),
and gives functions that outgrew their slot a larger one. The packages that call those are relinked at
the next update. The file has a checksum, so a slot changed by hand stops the build.
`slots.py report FILE` lists the functions that outgrew their slots. `assign --relayout` lays all of
them out anew, which is allowed: every package on a phone is then relinked once, as names and
relocations stay in the records.

**What a fixed address doesn't cover:** a function whose parameters or behaviour change needs a new
name; a public structure needs a new version.

## Running an installed module

- **Code and read-only data** run in place from the area, through the cache, like the core.
- **Variables** have a fixed virtual address in 0x9F000000–0x9F7FFFFF. When the module opens, the
  store maps RAM pages there, copies `.data` and clears `.bss`. They are freed when it closes.
- **Hot code** (`.fw89.hot`) has a fixed address in 0x9F800000–0x9FBFFFFF. It is copied to SDRAM
  when the module opens, or mapped from flash if memory is short.
- Packages in memory have their variables in 0x9FC00000–0x9FFFFFFF.
- A second instance of an open module is refused.
- **Libraries** open with the first module that uses them. The core opens some itself:

| Package | Opened by | While |
|---|---|---|
| videoengine, ffmpeg | `services/video/src/shim.c`, `ff.c` | a video is open; without them `video_open` returns `-ENOPKG`, with a package for another image `-ENOEXEC`; Video names each cause |
| ffmpeg-extra | `services/video/src/ff.c` | the same, if the video needs it ([video.md](video.md#two-packages)) |
| vorbisdec (Vorbis) | audiod and Video | each service holds its own handle until its last stream closes |
| codecs (AMR-WB), flacdec, aacdec, mp3dec | audiod's decoders (`services/audiod/decoder/src/dec_library.c`) | a stream that needs it plays ([audiod-decoders.md](audiod-decoders.md)) |
| aacenc | `services/audiod/encoder/src/library.c` | the camera records MP4 sound; Bluetooth encodes AAC, and 0.5 s longer |
| ssh | `services/bluetooth/src/ssh_library.c` | the SSH server is on ([pan-ssh.md](pan-ssh.md)) |
| javavm | `services/java/src/vm_library.c` | a MIDlet runs; it stays open after a VM fault |
| cjkfont, emoji, icons, t9en, t9ru | `fw89_store_pin` | always when installed, except during a store write |

While the CJK font is closed for a write, or isn't installed, its characters draw as boxes and the
UI keeps answering keys (`ui/theme/cjk_font.c`).

In-place code costs nothing measurable. FFmpeg on the owner's EL71, five runs each: H.264 +1.6 % and
MPEG-4 −3.3 % CPU time against the same code built in, with runs of one variant 3–7 s apart. On
SGOLD2 the package keeps a small list of hot functions in SDRAM ([video.md](video.md)).

## Running an .elf from RAM

`sdk/src/program.c` reads a module whole (at most 4 MiB), links it against the export table into a
page-aligned code block and a data block, and makes the code read-only.

- **A console program** is a task of its own at SCHED_FIFO 40, below the services, the UI and the
  Java VM (NuttX has no time slicing). Its stack is 16 KiB unless `FW89_STACK` says otherwise, with
  a guard page below it. stdin and stdout are pipes to the terminal. What it leaves allocated is
  freed when it ends.
- **A fault** in the program's own context ends that program only. It exits with 128 + the signal,
  and the terminal shows the reason. Any other fault stops the phone as usual.
- **Ctrl-C** sends SIGINT and ends the task when it is next seen in its own code, or after 2 s
  wherever it is. That late case can leave a core lock held; the alternative is a stop that never
  comes.
- **A UI app** takes a free app slot and is unloaded at the next UI tick or key after it closes, never
  while a callback of it may still be running.

After start, `memprot_lock_image()` makes the image's code, its SDRAM code, the vectors and the page
tables read-only. There is one address space: a module can still write any RAM.

## Installing, updating, uninstalling

Files asks before it installs and shows the size, then the free space. The size is about what the package
takes in the apps area, not its file's size: `fw89pkg.py` adds up what its modules load and writes it into
the package manifest (`size=`, bytes; within about 1 % for the large packages), as the phone does when it
packs an installed one. For a single `.elf` the phone reads it from the section headers
(`fw89_store_needs()`). A package without the line shows the free space only.

Files installs an `.elf`, `.so` or `.pkg89` on request, the terminal has `install`, `uninstall` and
`packages`, and Settings → Apps lists every package with its size, parts, state and dependencies. There is no
signing and no permission question: install only packages you trust. Nothing installs from the card
by itself. Every package can be uninstalled, FW89's own included.

The phone doesn't go off in the middle: *Switch off* and *Restart* say to wait, and an empty battery's
switch-off waits for the job's end ([powerd.md](powerd.md#alerts-and-switch-off)).

What the phone says about a package names its title; the log and the terminal's `packages` have its name.

The UI does each write as a job (`fw89_store_job_start`), on a thread at priority 55: below the UI,
powerd and the log writer, above the Java VM and programs. A flash program is polled and NuttX
schedules without time slices, so at powerd's priority a long install would starve it until the
watchdog switches the phone off. It would also starve the log writer, which can hold `/data`'s lock
that others wait for (NuttX's priority inheritance is off). The job also sleeps for a tick every
100 ms.

1. **Room.** A package that the apps area can't take, even in place of its installed copy, is refused
   before anything is closed. A file of several packages isn't looked at here: step 3 does it.
2. **Close.** Every installed app and program that runs is closed, then whatever in the core holds
   an installed library is stopped: mediad's playback (the queue and position stay), other audiod
   streams, a MIDlet. Each step waits up to 10 s. Threads that a closed app or program left running
   get up to 30 s. If something doesn't go, nothing is written ("Couldn't close X: nothing was
   changed"). FW89's built-in apps are never closed. An app that starts a job which removes or
   replaces itself is refused.
3. **Check, room, link, write, finish** (`enum appstore_step`). The bar shows time: spent, against
   an estimate from sizes, the chip's typical times and the measured rate of each step. The console
   has one line per step (`store: step write 9120 ms, 0 erases, 2028 KiB programmed`).

Files and Settings say beforehand what will be closed; the terminal prints it afterwards. While a
job runs, the store's other calls answer at once as if nothing were installed, so no thread waits
for the flash. A power cut leaves an uncommitted record, which the next mount skips.

**What hasn't changed isn't written.** The check links the module for the place and variables of its
installed copy. If the record that gives is the installed one to the byte, apart from its sequence
number, the install ends there and the copy stays, also one that a move or a relink wrote. The same
goes for a package's `share/` files. So a file of all default packages writes only those that differ
from the installed ones, and installing a damaged module's package again repairs it. A module whose
library was installed again stays as it is when everything it takes from the library is still at the same
address (`library_stayed()`), else it is written once: it holds those addresses.

### Updating in place

A new version of a large module is written over the installed one if it fits in the record's pages and
that writes less than a new record would, a library's users included (`update_in_place()`). The same goes
for a package's files. Only the erase blocks that differ are written; the header's always is.

- The large packages keep their functions at the same places inside
  ([image-layout.md](image-layout.md#packages)), so few blocks differ. A module over 64 KiB has 1 KiB of
  room before its code for its tables to grow.
- The record keeps its address, its variables' and its size, so a library's users stay as they are.
- Small modules in the blocks to be erased move away first. If one can't (it is in use, a library with
  users, a tombstone), the update takes a new place as before.
- **Order:** the old copy's dead word, the blocks from the last to the first, the check, the commit word.
  **A power cut in between leaves this one module uninstalled,** and what needs it waiting, until its
  package is installed again. No other module is touched: no block with another live record is erased.
- A waiting module moves as it is, so it can't be in the way of the library it waits for.

<a id="over-the-old-version"></a>

### Over the old version

A single package from the Store is written while it arrives (`appstore_part.over`,
`fw89_store_install_stream()`), so there is never a second copy of it:

- It goes over the installed version, whether that came from the Store or from a file, and into the free
  space behind it if it is larger. Smaller neighbours in the same erase blocks move away first.
- When larger neighbours share those blocks, it takes a place of its own, and the old version is retired
  once the new one is complete. Only without room beside it does the old one go first.
- A package that can't fit is refused before anything is written.
- A break leaves that package uninstalled and no other module touched. What had already arrived of a
  package with several parts goes too, except a library that other packages use. After a cut of power the
  next start removes it: `packages.partial` in the settings folder names the package while it is written.

**A damaged `.pkg89`** is refused ("the package is damaged: javavm.so"): each member's CRC-32 is summed
while it is read or unpacked. An install to the flash checks every member before it writes anything, so
nothing of the package is installed. A package that runs from memory is read a member at a time, for
the memory; what was already loaded of it goes again.

**A `.pkg89` of packages** (`fw89pkg.py collect`) is one job over its members, libraries first. Each is
installed as the package it is, and nothing remembers that they came together. If one fails, the
message names it, and those before it stay installed. The file, at most 8 MiB, is never in RAM as a
whole: it is read once to check every package, then each package is read when its turn comes, so the
largest one decides how much memory the job takes. Packages don't nest further.

<a id="one-entry-a-package"></a>

**One entry a package.** Settings → Apps and Files' Apps drive show a package as one thing
(`fw89_store_packages()`, `sdk/src/store_packages.c`): the friendly name, icon and version of its app or
program, and the size of all its modules and files. Its information lists the parts. Entries of their own are

- a package of libraries only (codecs, FFmpeg, fonts, T9, icon packs), with the apps that use it, or the
  phone itself for what the firmware opens (`fw89_store_item.system`), or *not used*;
- a library that another package uses while its own package still has an app: it stays when that is
  uninstalled.

Uninstalling an entry removes all that is its own and nothing shared. The terminal's `packages` lists the
modules.

Uninstall rules:

- `NAME.pkg89` is the whole package, `NAME.elf` or `NAME.so` that module, a bare `NAME` the package if there is
  one.
- With an app or program go its package's libraries that nothing else uses.
- A library that others use: Files and Settings list the apps that use it and offer **Remove all**,
  one job for the library and all of them (`FW89_STORE_JOB_UNINSTALL_USERS`). The terminal prints the
  list and `uninstall -a NAME`, which does it. A library that another package uses stays when its own
  package's app is uninstalled, with its package's files.

Settings → Storage → Erase drives keeps installed packages, also with a smaller area
([storage.md](storage.md#erase-drives)).

## Without installing

Opening a `.pkg89` in Files asks **Run without installing** or **Install**. Running it links the
package into RAM and writes no flash; it is gone after a restart. The terminal has
`load FILE [name]`. A phone without an apps area (a RAM boot) offers only this. A `.pkg89` of packages
asks which one to run. A package of libraries only has nothing to run: Files offers only **Install**.

An app's `.elf` opened from Files takes the place of the phone's app of the same name, installed or
built in, until it closes. That app must be closed first.

- **A second store** (`g_ram` in `sdk/src/store.c`) holds these packages, in the same record format as
  the flash's. Its modules take precedence over installed ones of the same name, so an update can be
  tried before it is installed. It uses the installed libraries too.
- **Libraries.** What the package needs is looked for in memory, in the apps area, then as
  `<library>.pkg89` in the file's folder or in the same collection. `--uses LIB` (`uses=` in the
  manifest) names a library that the package can do without: it is brought along when it is there
  (FFmpeg for the video engine), and its uninstall lists the package.
- **Room.** The heap keeps 512 KiB free. When a package doesn't fit, those in memory that nothing runs
  of leave (`store: j2me left memory to make room`), and it is tried once more. An app that is open in the
  background counts as running: close it first.
- **Uninstall** of a package in memory frees it and touches nothing else. Settings → Apps and `packages`
  mark it as in memory.

## /app: the packages as files

`/app` is a read-only file system over the store:

| Folder | Contents |
|---|---|
| `/app/bin/<name>.elf` | programs and UI apps; on the terminal's PATH by bare name (a built-in command wins) |
| `/app/lib/<name>.so` | libraries |
| `/app/packages/<package>.pkg89` | every installed package, a lone module too |
| `/app/share/<package>/` | the packages' files |

Files shows `/app/packages` as the drive Apps, a row for each package, and `/app` is the OBEX folder Apps over the cable ([obex.md](obex.md)).

**Reading a file gives a package that installs again,** on this phone or another. It is made from
the records as it is read (`lib/appstore/src/emit.c`): any range on its own, the store held for at
most 16 KiB at a time, nothing built in RAM. Its modules are copied as they are linked at their
place, so after a move, a relink or an update meanwhile every further read gives `-EIO` and the copy
has to start again. The result differs from the original module in form only: one section per
region, branches inside a region already linked, pointers into the module relative to their region's
section, no debug sections, and a `.pkg89` stored without compression. Each member's CRC-32
follows its bytes (a data descriptor; the manifest's is in its header) and is summed while they are
read, so a copy starts at once. A zip tool that uses the directory at the file's end reads it, as the
phone does; one that only streams may not.

## What the image ships as packages

The core keeps everything the phone needs to boot, make calls and recover with an empty apps area:
drivers and services, telephony, messages, contacts (the call screen and the dialler use them) and alarms, the UI shell, Settings, Files, the
terminal and logs, the store, JPEG and PNG, and the decoders for ringtones and alerts (MP3,
AAC-LC, AMR-NB, WAV, MIDI). The rest is built as packages (`FW89_PACKAGED_APPS` in `CMakeLists.txt`,
`default`, `none` or a list; output in `OUT/packages/`, whose `packages.txt` lists what this build
made, and so what `flash` and the kit take):

- **Apps:** music, agave, j2me, pictures, video, viewer, pdfviewer, archives, camera,
  calculator, calendar, notes, converter, date_calc, stopwatch, countdown, alarm, gallery, world_time,
  recorder, screenrec, disk_usage.
- **Libraries:** ffmpeg, ffmpeg-extra (not preinstalled on SGOLD), videoengine (in video), javavm (in j2me), codecs (with flacdec, aacdec, mp3dec and aacenc on SGOLD2), cjkfont, t9en, t9ru, icons (the icon packs as its files), ssh (not preinstalled on SGOLD).

RAM boots and the S66 shell have no apps area and keep what they include built in, except that RAM
boots leave out Java and FFmpeg, which would take 2.5 MB of the SDRAM, and Agave, which is never code
in an image ([browser.md](browser.md#agave)).

- **Stubs.** The image keeps a stub of each packaged app (`ui/appmgr/packaged.c`): id, name, icon
  and status line. The menu, the softkeys and `fw89_app_start` see the app as if it were built in.
  Opening it loads `/app/bin/<id>`, or says that it isn't installed; the left softkey then opens the
  App store.
- **Icons.** The Apps menu and Settings → Apps show the icon in the app's `struct fw89_app_def`, which
  the store reads from the installed record (`fw89_store_item`).
- **Hidden apps.** Music, pictures, video, viewer, pdfviewer, archives and j2me open files or have a
  place of their own in the main menu. Their manifests say `hidden=1` (`HIDDEN` in `fw89_app()`)
  and the Apps menu leaves them out. The store also hides these apps and the legacy `documents` package by name.
  Settings → Apps lists them.
- **Packages are built for one image,** with its build conditions (`FW89_DIAGNOSTICS`, `FW89_SGOLD_FULL`).
- **Libraries an app carries** (`PACKAGE_LIBS`) are left out of the image. The archive readers are
  in `archives.pkg89`, so `fw89_archive_*` in the image answers `-ENOSYS`.
- **Notices.** The build leaves `firmware.txt` and one file per affected package in
  `build/<image>/notices/`. These files take no space in the installed packages.
- **Titles** are English only (`FW89_TITLE`). A package without one shows its id.
- **phoneME, FFmpeg and other libraries** are linked with `--gc-sections`, rooted in the entry point
  and exports. C++ needs `--force-group-allocation`, or COMDAT groups exceed the store's section
  limit.

Still in the core: Mbed TLS (257 KiB), used by Agave and the app store through `fw89_tls_*`. Java carries its
own copy. Moving it needs a "tls" library behind a shim, as the video engine has.

### Sizes

Records of the modules in an EL71 image's default packages, without the `share/` records:

| Module | Record | Module | Record |
|---|---|---|---|
| agave | 2280 KiB | disk_usage, pdfviewer | 36 KiB each |
| ffmpeg | 1428 KiB | camera, video, viewer | 28 KiB each |
| javavm | 920 KiB | calculator, calendar, j2me, recorder, world_time | 20 KiB each |
| t9ru | 440 KiB | alarm, converter, notes | 12 KiB each |
| archives | 328 KiB | date_calc, icons, stopwatch, countdown | 8 KiB each |
| cjkfont | 344 KiB | codecs, vorbisdec | 68 and 100 KiB |
| videoengine | 196 KiB | aacdec, aacenc | 152 KiB each |
| t9en | 216 KiB | pictures, music | 32 and 24 KiB |
| gallery, screenrec | 16 KiB each | flacdec, mp3dec | 60 and 48 KiB |
| ffmpeg-extra | 392 KiB | ssh | 188 KiB |

Including the MIDP JAR and icon files, default live records occupy 8,492 KiB on the EL71
and 8,252 KiB on the S75. SGOLD's default set occupies 7,068 KiB. These totals exclude
dead records, free gaps and flash block rounding of the PC installation files.

## Writing the area from the PC

- `tools/fw89.py flash` and `run` install the image's default packages. `--no-default-packages`
  leaves them out and `--package FILE` adds one. `tools/appstore/` does it with `lib/appstore`
  itself, linked against the image's own export table, so the phone finds the records current.
- The kit writes the core (`FW89-<rev>_<PHONES>_From_0008.bin`) and the apps area
  (`…_Apps1_From_<addr>.bin`) for the same build. **Always flash both together.** The NewSGold kits
  also have both in one file, `…_Full_From_0008.bin`. The SGOLD phones have a
  firmware file and, for layout A, an apps file ([sgold-install.md](sgold-install.md)).
- The apps file ends after the last erase block its packages use, on SGOLD2 phones at A1000000 at the
  earliest. Flashing it replaces what is in that part and leaves the packages above it, which are relinked if they need to be. Of a package in both, the file's copy
  is used.

## Limits

| Limit | Value |
|---|---|
| Records tracked, live or not | 96 |
| Module, package and library names | 31 characters |
| Providers per module | 16 |
| Modules / files read back as one package | 8 / 32 |
| Libraries the core keeps open | 4 |
| `.elf` run from RAM | 4 MiB |
| `.elf` or `.pkg89` installed | 8 MiB |
| Variables / hot code of all installed modules | 8 MiB / 4 MiB of addresses |

## Tests and benchmarks

| Test | What it covers |
|---|---|
| `test/host/tools/test_appstore.py` | the store under qemu-arm and ASan: install, waiting, relink, compaction, bundles, tombstones, unchanged modules, updates in place, relinks without room for a copy, conversion of old records, reading back; power cut at every write, of a file too, no program into a block whose erase was cut; refuses any program the EL71's chip would refuse |
| `test/host/sdk/test_pkgzip.c` | the zip reader: one flipped bit in a stored or deflated member, from memory and from a file |
| `test/host/tools/test_elfload.py`, `test_apps_image.py` | the linker with sound and damaged files; the PC's apps image |
| `test/emu/packages_test.py`, `programs_test.py` | install from the terminal and Files, run, uninstall; programs from RAM |
| `test/emu/apps_file_test.py` | the kit's file of all default packages, installed by the phone, and again over them |
| `test/emu/reemit_test.py` | every default package copied out of `/app` and compared |
| `test/emu/ffmpeg_package_test.py`, `cjk_font_test.py`, `erase_drives_test.py` | a large library; the font during a write; packages survive Erase drives with every size |

Debug console: `fw89 app-start-bench [ROUNDS]` times each app from request to first frame (on a
phone without a console, put the number in `/card/fw89/app-start-bench.txt`; results in
`/card/fw89var/logs/app-start.txt`). `fw89 app-relink` relinks everything now, and the next start
does it once more. `fw89 ffbench FILE [RUNS]` compares FFmpeg variants
(`/card/fw89var/logs/ffbench.txt`). `fw89.py flash --package-shift 0x40` makes an area linked
against a shifted core, to test the relink.

## Open

- The start of Java takes about 30 ms longer (114 ms against 83) since records keep
  relocation streams. The cause isn't known.
- Evicting hot code when memory runs short isn't implemented.
- **An internet store** doesn't exist. If it is built: GPRS has carried no traffic on the
  SGOLD phones yet; a file
  from the internet runs with full rights, so an index signed with a key kept off the server is
  needed; firmware packages must match the core's build exactly.
- **Updating the core over the air** isn't possible today. The core can't rewrite the partition it
  runs from; an updater would have to run from the apps area.
