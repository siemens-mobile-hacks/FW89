# fw89img

Builds FW89 images from compiled firmware. To create an emulator flash, `build-flash` also
needs a private copy of the phone's fullflash. TypeScript, run
with Node 20 or newer through [tsx](https://tsx.is); `scripts/setup-toolchain.sh` installs the
dependencies (`pnpm --dir tools/fw89img install --frozen-lockfile`).

```sh
tools/fw89img/fw89img inspect FULLFLASH [--board B] [--json]
tools/fw89img/fw89img mkimage --board B --elf ELF --out IMG [--version X.Y.Z] [--git-id HEX] [--dirty]
tools/fw89img/fw89img build-flash --board B --base FULLFLASH --image IMG [--out OUT] [--data-image LFS.bin]
    [--also BOARD=FULLFLASH ...] [--install-out FILE]
tools/fw89img/fw89img verify --board B --base FULLFLASH --flash FLASH
```

Every command takes `--boards DIR` (default: the repository's `boards/`). In place of `--board`
and `--boards`, every command also takes `--flashmap FILE`: the `flashmap.json` boardgen writes to
`build/<board>/gen/` ([../boardgen/README.md](../boardgen/README.md)). It holds the same
keys as the board file, already merged and checked by boardgen, and fw89img checks it again. With
both `--flashmap` and `--board`, the board names must match. Errors print
`fw89img: error: …` and exit 1; usage errors exit 2; warnings go to stderr as
`fw89img: warning: …`.

## Safety

- Inputs are only read. The tool never opens the base, the image or the data image for writing.
- `--out` is refused when it is, or resolves to, an input: the same path, a symlink or a hard
  link (same device and inode).
- Output is written to `OUT.partial-<pid>`, read back and checked, then renamed to `OUT`. On any
  error the partial file is deleted, so a failed run leaves no new output.
- `build-flash` without `--out` and `--install-out` runs every check and writes nothing.
- `--also BOARD=FULLFLASH` names another phone of the same image (boards/images.toml) and that
  phone's own backup: the backup is checked like the base (step 1), and the two boards must
  place the image's regions alike. Nothing is copied from it: the image carries every phone's
  stock data ([D124](../../doc/decisions.md)).
- `--install-out FILE` writes the image's regions, fw and the apps area up to the default
  border (D154), which are one run (0xA0080000-0xA17FFFFF, flash offset 0x80000), as one file to write at
  fw's start: the image, then erased bytes, so the apps area is a fresh store. A map whose fw and apps regions don't touch has no install file. The kit's
  install is the image and the apps-area file instead (`tools/apps_image.py`, D111), or the two
  in one `_Full_` file. It leaves the data region and the kept regions alone. With `--also` the
  same file installs on every phone named.
- The kept regions (BCORE, EELITE, EEFULL) of every flash written are compared byte for byte with
  the base, after writing.

## Commands

**`inspect FULLFLASH`** prints:
- the size, SHA-256 and bootcore (name and version);
- the model: the board file whose flash size, bootcore and model match (or `--board`), and the stock
  model record at 0x8FC70 if there is one. The model comes from the bootcore's tag (0x3E000 on BC85,
  0x210 on BC75) or that record; if the two differ, no board matches;
- the firmware slot at 0xA0080000: the pointer at 0x38, `CJKT` at 0x3C, the trampoline at 0x00
  and where the bootcore ends up (both entry forms of architecture §4);
- the FW89 header, if the slot holds a FW89 image;
- the kept regions with their share of non-0xFF bytes and the board's FW89 flash map;
- for information, the stock firmware's own partition table, read with `@sie-js/fw`. FW89
  ignores it (D8), and nothing else in the tool uses that library.

`--json` prints the same as JSON (numbers in decimal).

**`mkimage`** turns an ELF into a flat image: every `PT_LOAD` segment with file data, placed at
its load address (`p_paddr`) relative to the fw region; gaps are 0xFF and the length is rounded
up to 4 bytes. (`src/sgold-diag.ts` does the same for the body of the SGOLD phones' firmware, whose fw
region it takes as starting at 0xA0840000; `tools/sgold/contract.py` then adds to the header what the
Start piece checks, [../../doc/sgold-start.md](../../doc/sgold-start.md).) It then fills in 0x00–0xFF (below). The ELF must leave 0x00–0xFF of the image to
mkimage: bytes it puts there must be 0x00, 0xFF or equal to what mkimage writes. The entry point
is the ELF's `e_entry`; it must lie in the image after 0x100. The git id defaults to the
repository's `HEAD` (first 8 hex digits) with the dirty flag from `git status`; `--git-id`
overrides it (dirty only with `--dirty`). The version defaults to 0.0.0.

**`build-flash`**, in order:
1. Loads the board file and checks the base: its size is the board's flash size, its bootcore
   name and version and the models it names (bootcore tag, stock record) are the board's, and no
   kept region is blank (all 0xFF). A 64 MiB BC85 dump that names no model is refused. The stock
   partition table is not read.
2. Checks each `--also` phone's base as in step 1, and that its board places the image's
   regions as this one does. Nothing is read from the bases for the image: it carries the
   phones' stock data (DSP stream, audio script, NTC table, MIDI bank, SRT tones) itself,
   bundled at build time.
3. Checks the image against the board: FW89 header present, header version, board id (the
   image's id for a board that shares one), image size, SHA-256, hardware ID (when the board
   sets one and has its own image), the flash map and its version, `CJKT` and both
   entry forms. An image larger than the fw region is refused, unless the board sets
   `image_into_apps` (below): then it may fill the apps region after fw too.
4. Starts from a copy of the base, erases every region that isn't kept, writes the image to fw
   and `--data-image` (if given; it must fit) to data. The apps regions (D43, D111) are left
   erased.
5. Checks the kept regions against the base, in memory and again on the written file.

**`verify`** is step 5 on its own: the flash and the base have the same size, and every kept
region is identical. It reports the first differing address and the number of differing bytes
per region.

## Board files

`boards/<board>.toml`. boardgen reads more keys from the same file (all of them are in
[../boardgen/README.md](../boardgen/README.md)); fw89img ignores keys it doesn't know. Integers
may be written in hex (`0xA0000000`). `flashmap.json` has the same keys, with decimal integers,
plus `"format": 1` and `"board"`, the board name, and `"image"`, the id of the image it shares
with other boards, if it does.

**Shared images.** A board listed with others in an image of `boards/images.toml` (the S75,
S68 and C81 share `132x176`, EL71 and E71 share `240x320`) detects the phone at startup.
`--board` reads that file next
to the board files; `--flashmap` the `"image"` key. Such an image's header has the image's id as
board id, hardware ID 0, and the regions the image places (fw and apps; the same on each of its
boards), so one image passes the check with any of its boards. A one-board
image's header lists the same kinds.

```toml
hardware_id = 407              # optional: expected hardware ID, written into the header (0 = unset)

[flash]
base = 0xA0000000              # address of file offset 0
size = 0x4000000               # flash size = fullflash size
block = 0x40000                # erase block; every region is aligned to it
map_version = 5                # bump when the map changes (`/data` is lost otherwise)
image_into_apps = true         # optional (EL71, E71): the image may run into the apps region
                               # right after fw; the apps area then starts at the block after it

[[flash.region]]               # one per region, any order
name = "BCORE"
kind = "kept"                  # kept, fw, apps, data or spare (a spare named "EXIT" is the stock's log, with [exit] layout)
start = 0xA0000000
size = 0x40000

[bootcore]
name = "BC85"                  # at file offset 0x870 (SGOLD2) or 0xC70 (ELKA)
version = 0x0300               # 16-bit LE at 0x200 or 0x1200, followed by "LS"
```

The `[dsp]` and `[audio]` tables (the stock DSP stream and audio script the build bundles, D124)
are boardgen's and `tools/dsp_bundle.py`'s and `tools/embedded_audio.py`'s; fw89img ignores them.

The loader refuses a map with gaps, overlaps or regions not aligned to `block`, one that doesn't
cover the whole flash, kept regions other than BCORE, EELITE and EEFULL (all three are required),
anything but exactly one fw and one data region and at least one apps region, a fw region not at
`base + 0x80000`, an apps region out of ARM `BL` reach of the fw region (more than 32 MiB from one
end of the two to the other; D43), `image_into_apps` without an apps region right after fw,
duplicate names, and more than 16 regions. An image whose header would list more than 10 regions
(the header's limit) is refused when it is made.

The bootcore offsets come from web-tools' and node-sie-ffs' fullflash readers and were checked in
EL71v45 (BC85 v0300) and S75v40lg1 (BC75 v0202).

## Image layout (0x00–0xFF)

All values little-endian.

| Offset | Size | Contents |
|---|---|---|
| 0x00 | 4 | 0xE51FF004, `ldr pc, [pc, #-4]` |
| 0x04 | 4 | entry address (ELF `e_entry`: 0xA0080110 in flash images, after the service header at 0x100; 0xA0080100 in RAM-boot images) |
| 0x08 | 0x30 | 0xFF |
| 0x38 | 4 | fw region start, 0xA0080000: the bootcore jumps through it to the trampoline at 0x00 |
| 0x3C | 4 | `CJKT` |
| 0x40 | 4 | magic `FW89` |
| 0x44 | 1 | header version, 2 (fw89img refuses a version 1 image: rebuild it) |
| 0x45 | 1 | number of regions (at most 10) |
| 0x46 | 2 | flash map version (`map_version`) |
| 0x48 | 4 | firmware version: major << 24, minor << 16, patch |
| 0x4C | 4 | git id: the first 8 hex digits of the commit |
| 0x50 | 2 | flags: bit 0 the tree had changes, bit 1 reserved for legacy images |
| 0x52 | 2 | expected hardware ID (0 = not set, or a shared image) |
| 0x54 | 8 | board id (`el71`), or a shared image's id (`132x176`), ASCII, NUL-padded |
| 0x5C | 4 | image size in bytes |
| 0x60 | 4 | reserved, 0xFFFFFFFF |
| 0x64 | 32 | SHA-256 of the whole image, computed with these 32 bytes set to zero |
| 0x84 | 10 × 12 | the regions the image places, sorted by address; unused entries 0xFF. RAM-boot images (`tools/ramboot/mkram.py`) have no flash map: there 0x84-0x93 is the page CRC table's descriptor (`tools/ramboot/imgcrc.py`, doc/ramboot.md "Image check") and the rest 0xFF |
| 0xFC | 4 | reserved, 0xFFFFFFFF |
| 0x100 | | code (`head.S` entry) |

The body of the SGOLD phones' firmware lists one region and uses 0xE0–0xE7 and 0xFC
([../../doc/sgold-start.md](../../doc/sgold-start.md#the-bodys-header)); its hash counts them and its last 16 bytes
differently.

A flash map entry: `u8 id, u8 flags (bit 0: kept), u16 0, u32 start, u32 size`. Region ids:
BCORE 0x01, EELITE 0x02, EEFULL 0x03 (kept regions by name); fw 0x10, data 0x13, spare 0x14,
apps 0x15 (FW89's regions by kind; both apps regions have id 0x15). 0x11 and 0x12 belonged to older
maps and are not reused. Every image lists its fw and apps regions:
three entries on the EL71/E71 map, two on the S75/S68/C81 maps.

## Stock data index

The phone's stock data the image carries (D124, `tools/embedded_audio.py`, read through
`dsp_bundled_entry()` in `platform/dsp/stream.c`) starts with this index.

| Offset | Size | Contents |
|---|---|---|
| 0x00 | 4 | magic `F89S` |
| 0x04 | 2 | index version, 1 |
| 0x06 | 2 | number of entries |
| 0x08 | 4 | index size, 0x10 + 0x40 × entries |
| 0x0C | 4 | reserved, 0xFFFFFFFF |
| 0x10 | 0x40 each | entries |

An entry:

| Offset | Size | Contents |
|---|---|---|
| 0x00 | 16 | name, ASCII, NUL-padded (`dsp-stream`) |
| 0x10 | 2 | type: 1 = DSP startup stream, 2 = MIDI bank, 3 = NTC table, 4 = audio script, 5 = SRT tones (doc/hw/srt.md fact S2), 6 = drum pans (doc/hw/dsp-midi.md fact 11) |
| 0x12 | 2 | type-specific: the mask ROM revision (0x0801) for the DSP stream; the instrument table's length in 16-bit words for a MIDI bank; the number of points (110) for the NTC table; the script's version (its header word 0) for the audio script; the number of tones (42) for the SRT tones; the first key (35) for the drum pans |
| 0x14 | 4 | offset of the blob from the region start, a multiple of 0x100 |
| 0x18 | 4 | length in bytes |
| 0x1C | 4 | address in the stock firmware it was copied from |
| 0x20 | 32 | SHA-256 of the blob |

The NTC table (`ntc-table`, [doc/hw/battery.md](../../doc/hw/battery.md) fact 33) is the stock's
board temperature curve, 110 falling 16-bit values (found by shape and hash; the same bytes in
every EL71, S75, S68 and C81 firmware checked).

The audio script (`audio-script`, [doc/hw/audio-scripts.md](../../doc/hw/audio-scripts.md), D85)
is the stock's audio-routing script, copied whole; FW89's interpreter (platform/audio) runs it
for every routing request.

The MIDI bank (`midi-bank`, [doc/hw/dsp-midi.md](../../doc/hw/dsp-midi.md)) is the instrument
table followed by the wave data, found by content and checked by its SHA-256.

The blobs follow the index, each at the next 0x100 boundary. The DSP stream is stored as it is
in the stock firmware: PLOAD/DLOAD records and the closing BRANCH. The DSP manager boots from
the image's own copy (`tools/dsp_bundle.py`, the generated `gen/fw89_dsp_stream.h`, preceded in
the image by the 16-byte marker `FW89-DSP1-<phone>`).

## Tests

`tools/fw89img/test/*.test.ts` (`node:test`), run by `scripts/check.sh host` through
`test/host/fw89img/` (one ctest per file, plus `tsc --noEmit`). By hand:

```sh
cd tools/fw89img
pnpm test                                       # all files
node --import tsx --test test/flash.test.ts     # one file
```

- `board` also loads boardgen's `flashmap.json` for both boards and checks it gives the same
  board as the TOML (it runs `tools/boardgen/boardgen.py`).
- `board`, `header`, `flash`: unit tests for each step on synthetic data (a 2 MiB test board and
  a generated ELF; nothing from a real phone).
- `cli`: the command line end to end on synthetic files: the write guard (no `--out` writes
  nothing, `--out` equal to the base, a symlink or a hard link is refused), the negative cases
  (wrong board, oversized image, a kept-region byte changed, an image for another board), the
  ESN sidecar, `--install-out`, and `--flashmap` giving the same image and flash as `--board`.
- `real`: `inspect` against the layouts in doc/hw/flash-and-boot.md and a `build-flash`
  and `verify` round trip with a dummy image, on copies of `FW89_FULLFLASH_EL71` and
  `FW89_FULLFLASH_S75`; skipped when they are unset. The apps area must come out erased where
  the stock had data. The originals' SHA-256 is checked before and after.

Temporary files go to `build/host-tests/fw89img/`.
