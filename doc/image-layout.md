# Where an image has everything

An update writes only the erase blocks that differ from what is in the flash. So that few differ, every
function, constant, string and variable keeps its address from one version to the next. The linker alone
would pack them in order, and one longer function would move all that follow and every call to them.

## How it works

`tools/sdk/slots.py link` runs the image's link; for everything but the packages' slots
([apps-store.md](apps-store.md#fixed-slots)) it calls `tools/sdk/layout.py`:

1. It copies the link's inputs and gives every section a name of its own. Strings are taken out of the
   linker's shared pool, where a new one would move others: about 65 KB.
2. A trial link shows which sections the image needs, and how large they are.
3. Each section gets its place: the one `sdk/layout/<image>.txt` has for it if it still fits, else a new
   one. A growing flash section can extend in place into an adjacent gap. For a new placement,
   the linker minimizes the number of additional blocks among available holes. It tracks blocks
   containing the header, removed or outgrown sections, and new placements. It breaks ties in
   favor of free space at the end. This estimate cannot predict every changed instruction.
4. The final link puts everything there. The tool compares every address with the plan and deletes the
   ELF if one is wrong.

ARM ld adds branch veneers after the last executable input. The final link places an executable
marker after the fixed code and constants in `.text` so those veneers have room in the trailing gap.

It takes about 4 s. The build needs no earlier build, only the file in the repository.

**With an empty file or none,** an image is laid out anew: code in flash and in SDRAM is sorted by how often its source
changed in the last 60 days, what changes most at the end, next to the free room, so that changes and additions
share erase blocks. `sdk/layout-order.txt` has the number of days for each source; `tools/sdk/layout.py
order` writes it from the git history. Normal links also use that snapshot to give frequently edited functions extra
space on their next placement. Refresh it before laying out an image anew.

**Shared string literals.** The compiler collects literals in each object's `.rodata.str1.1`
or `.rodata.str1.4`. Keeping the section's address alone still lets a shorter label shift the
pointers to all later labels. The image link records a `pool` line for each literal in eligible
pools, keyed by the section and a digest of the literal. The offset is relative to the pool.
It retains surviving literals, puts replacements into holes and adjusts the addends of the
ARM ABS32 relocations on the link's private copies. It keeps the compiler's order when the
pool has no record, has unsupported references or cannot fit in its reservation. Pools with
named symbols or interior pointers are skipped. Saving the first build seeds these records.

**Translations.** Each catalog table has its own sorted array of key and value pointers.
A small directory points to those arrays. Lookup searches the directory and then the rows.
Adding a translation no longer shifts the pointer arrays for unrelated tables.

| Area | What | Free room |
|---|---|---|
| `.boot` | the boot code and the helpers it shares with everything (division, `memset`) | up to the slots, or the second service header. It starts at a multiple of 2 KiB, not right after the build's texts, whose length changes |
| `.text` | code in flash, constants, strings | up to the end of its erase block, at least 32 KiB in a new layout |
| `.sdram_text`, `.data`, `.bss` | code that runs from SDRAM, variables | about 4 %, and 32 KiB at the end of `.sdram_text`, 8 KiB at the end of `.data` |
| the fixed slots before `.text` and `.sdram_text` | jumps to the functions that packages call | 32 KiB and 4 KiB for new ones |

- **Room to grow:** a section has 1/24 of its size to spare (at least 4 bytes; 1/64 above 4 KiB).
  Newly placed flash functions with at least eight call sites or whose source filename appears
  on five or more days in the history snapshot get another 1/12 (12 to 256 bytes, rounded up
  to four bytes) when space permits. Existing reservations that still fit are left alone.
- **What cannot grow in place moves,** alone, to a new place; its callers are linked to that. There is no
  jump at the old one.
- **More than the free room:** the area grows by a block. What follows `.text` in the flash (the copies
  of `.sdram_text` and `.data`, about 300 KB) then moves once.
- **`.data` starts where `.sdram_text` ends, `.bss` where `.data` does.** If either outgrew its end by a
  page, every variable after it would move, and with it every piece of code that names one: nearly all blocks.
  That is what the room at their ends is for, and an area that uses it up gets as much again.
- **Names in the file** are the library, the object and the section, without the numbers GCC gives to
  static variables. A file that goes to another library keeps its places.
- **What changes with every build** (commit, date) is in the image's first block (`ui/include/ui/build.h`),
  and `__FILE__` has no folder of the machine that builds.

### Far calls

A Thumb call reaches 4 MiB, and none reaches from flash to SDRAM. The linker would put detours
between the sections, in an order that changes with every new file. The tool sends such calls through a table
in each area instead (`.fw89.far.*`), whose entries keep their places too. Calls from Thumb to ARM code
switch by themselves (`--use-blx`).

A table has room for `FAR_SIZE` / 8 entries (tools/sdk/layout.py; 1536 in `.text`). When it is full the
build stops; a larger size counts at the next build, and only what lay right behind the table moves.

## Packages

A module larger than an erase block, or nearly, is linked the same way: FFmpeg, the Java VM, the video
engine, Archive Manager and the codecs (`fw89_module_layout()` in `sdk/CMakeLists.txt`). `fw89pkg.py elf --layout
FILE` takes the places from FILE, `--layout-out FILE` writes them. The files are
`sdk/layout/<image>.<module>.txt`. Code, constants and variables each have about 2 % of free room at their
end, so the module's parts stay where they are too. It makes these modules 4–6 % larger.

The store then writes a new version over the installed one, only the blocks that differ
([apps-store.md](apps-store.md#updating-in-place)).

## Recording the places

`scripts/save-layout.sh` builds every image, gives new exports and those that outgrew their slot a slot in
`sdk/slots.txt`, and writes `sdk/layout/`, for the images and the large packages. It runs on main after a merge, and what it changes is
committed. Branches don't touch these files: their builds place what is new by themselves, in the build
folder (`OUT/sdk/slots/layout.txt`).

An image built from a branch is a valid update, but the next one from main may have the branch's
additions elsewhere. So `tools/kit.py` makes no install files from an image with places that
`sdk/layout/` doesn't have, except with `--unsaved-layout`, which `BUILD.txt` then says; and
`scripts/check.sh` fails on main (`tools/sdk/layout.py check BUILD…`, D204). A plain build doesn't
stop: the script needs it to save anything.

**To lay out an image anew** (after a large removal, or to close gaps) run `tools/sdk/layout.py order`, empty
the image's file and run the script.
The next update then rewrites the whole image.

**When repacking a module**, `--compact-layout` starts a fresh layout if at least 8 KiB of
previously placed code or initialized data has disappeared. The flag applies to `archives`,
`javavm`, `codecs` and `videoengine`. A repack can rewrite most of that module on the next
update. Saving the new layout restores the usual address reuse for subsequent builds.

**After removing much code from other large packages,** their modules can stay as large as before. Build every image
(`tools/fw89.py build firmware`), run `tools/sdk/layout.py close MODULE`, for example `ffmpeg`, and then
the script. It moves what follows each gap by whole 8 KiB, the size of a cache way, so that the same
functions share cache lines as before. FFmpeg laid out anew decodes H.264 2 to 3 % slower in the emulator.

## Measuring

The save script keeps the last saved build's core images locally in `build/layout-main/`.
On subsequent saves it compares each image with its predecessor. The build tier of
`scripts/check.sh` also compares on branches, reading the main worktree's local reference. Set `LAYOUT_RELEASE` to
a directory containing frozen `fw89-<image>.img` files to compare those too. These binaries
stay out of git. The first run without a reference only seeds the local copy.

```sh
.venv/bin/python tools/sdk/layout.py diff OLD.img NEW.img --detail
.venv/bin/python tools/sdk/layout.py diff A.img B.img C.img --alternative X.img Y.img Z.img
```

Use the same firmware target throughout. The tool recognizes flat SGOLD images and omits the
gap between Start and the body. It assumes 128 KiB blocks and 64-byte buffers, or 256 KiB
and 1 KiB on a 240x320 image. Override the geometry with `--block` and `--buffer`. It models
`os/updater/plan.h` and `os/updater/main.c` with no retries and blank flash beyond the old
image. Changed bytes are the raw difference. The updater counts the update's part of every
touched block as written. Programming includes only the buffers needing a write after any
erase, including restored data in a partially covered block. With `--detail` a sibling
`NEW.map` identifies the new sections at the changed offsets. Padding, removed sections and
unmapped bytes appear as "other".

To evaluate a fresh layout before deciding to switch, replay the same revisions in order in
a separate worktree. Keep a copy of each regular build for the first series. For the other
series, start with an empty directory and carry its placements forward after each build.
For example, for the S75, repeat the build and copies below at each revision, keeping the
same directory across revisions. Use a directory outside `sdk/layout`.

```sh
mkdir -p tmp/candidate
FW89_LAYOUT_DIR="$PWD/tmp/candidate" .venv/bin/python tools/fw89.py build --board s75
cp build/sgold2-132x176/sdk/slots/layout.txt tmp/candidate/sgold2-132x176.txt
cp build/sgold2-132x176/fw89-sgold2-132x176.img "tmp/$(git rev-parse --short HEAD).img"
```

The second diff command compares the two series and includes the initial A-to-X migration
in the alternative's total. Test a representative sequence after major removals or when
the usual updates repeatedly touch most blocks. Only adopt a fresh layout if future savings
justify that migration. Unset `FW89_LAYOUT_DIR` for normal builds and before saving.

Images of 2026-12-25. Without fixed places every update writes every block.

| Changed | S75, 128 KiB blocks | EL71's 256 KiB blocks |
|---|---|---|
| a few fixes, 57 lines in 7 files | 5 of 36 | 5 of 18 |
| 20 commits, 1895 lines in 67 files | 19 of 36 | 12 of 18 |

With images of 2026-12-26: a menu change, the updater and the store (5 commits) change 12 of the
S75's 42 blocks, 7 of them by less than 4 KiB. Two days of work with 226 new functions change 33 of 42, 18
of them by less than 4 KiB.

The same 20 commits change 2 of the Java VM's 8 blocks on the S75, 2 of Documents' 3, and none of
FFmpeg's 14. The EL71's column is the S75's image compared in larger blocks. Sorting by how often sources
change saves 2 and 3 blocks of the larger update and none of the smaller.

The ARM linker can append short branch sequences after the last executable input.
The placement tool keeps the final 4 KiB of the text area free for them when allocating
new sections. Existing section addresses still have priority.

## When the link fails

- **"cannot move location counter backwards" in `layout-boot.ld`:** the boot code no longer ends before the
  slots or the second service header. Make it smaller.
- **The same elsewhere:** the linker added a detour the tool didn't foresee. `OUT/sdk/slots/work/final`
  keeps the link's files; its map names the detour (`*_veneer`, `*_from_thumb`).
- **The image fits, but not with its recorded places** (large changes leave gaps): the tool gives everything a
  new place and says so. The update then writes the whole image.
- **"a call from … to a label … is out of reach":** an assembly file calls a local label in another section.
  Make the label global.
