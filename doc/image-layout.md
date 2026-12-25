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
   one. New places come first from the free room at the end of the code, so that additions share erase
   blocks, then from the room of what is gone.
4. The final link puts everything there. The tool compares every address with the plan and deletes the
   ELF if one is wrong.

It takes about 4 s. The build needs no earlier build, only the file in the repository. Without a file,
everything is placed in the linker's order.

| Area | What | Free room |
|---|---|---|
| `.boot` | the boot code and the helpers it shares with everything (division, `memset`) | up to the slots, or the second service header |
| `.text` | code in flash, constants, strings | up to the end of its erase block, at least 32 KiB in a new layout |
| `.sdram_text`, `.data`, `.bss` | code that runs from SDRAM, variables | about 4 % |

- **Room to grow:** a section has 1/24 of its size to spare (at least 4 bytes; 1/64 above 4 KiB).
- **What outgrows its room moves,** alone, to a new place; its callers are linked to that. There is no
  jump at the old one.
- **More than the free room:** the area grows by a block. What follows `.text` in the flash (the copies
  of `.sdram_text` and `.data`, about 300 KB) then moves once.
- **Names in the file** are the library, the object and the section, without the numbers GCC gives to
  static variables. A file that goes to another library keeps its places.
- **What changes with every build** (commit, date) is in the image's first block (`ui/include/ui/build.h`),
  and `__FILE__` has no folder of the machine that builds.

### Far calls

A Thumb call reaches 4 MiB, and none reaches from flash to SDRAM. The linker would put detours
between the sections, in an order that changes with every new file. The tool sends such calls through a table
in each area instead (`.fw89.far.*`), whose entries keep their places too. Calls from Thumb to ARM code
switch by themselves (`--use-blx`).

## Recording the places

`scripts/save-layout.sh` builds every image, gives new exports and those that outgrew their slot a slot in
`sdk/slots.txt`, and writes `sdk/layout/`. It runs on main after a merge, and what it changes is
committed. Branches don't touch these files: their builds place what is new by themselves, in the build
folder (`OUT/sdk/slots/layout.txt`).

An image built from a branch is a valid update, but the next one from main may have the branch's
additions elsewhere.

**To lay out an image anew** (after a large removal, or to close gaps) delete its file and run the script.
The next update then rewrites the whole image.

## Measuring

```sh
tools/sdk/layout.py diff OLD.img NEW.img [--block 0x40000]
```

S75 release images of 2026-12-25, one update after the other, 128 KiB blocks:

| Changed lines of code | Blocks written | Without fixed places |
|---|---|---|
| 986 | 15 of 38 | 36 of 36 |
| 2493, GSM, Bluetooth and the package store | 27 of 39 | 36 of 36 |
| 2232, the picture decoders | 19 of 40 | 36 of 36 |
| a few fixes | 4 of 40 | 36 of 36 |

## When the link fails

- **"cannot move location counter backwards" in `layout-boot.ld`:** the boot code no longer ends before the
  slots or the second service header. Make it smaller.
- **The same elsewhere:** the linker added a detour the tool didn't foresee. `OUT/sdk/slots/work/final`
  keeps the link's files; its map names the detour (`*_veneer`, `*_from_thumb`).
- **"a call from … to a label … is out of reach":** an assembly file calls a local label in another section.
  Make the label global.
