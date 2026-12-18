# fw89img

Builds FW89 images and emulator flashes from the user's fullflash (task T1.1). TypeScript, run
with Node 20 or newer through [tsx](https://tsx.is); `scripts/setup-toolchain.sh` installs the
dependencies (`pnpm --dir tools/fw89img install --frozen-lockfile`).

```sh
tools/fw89img/fw89img inspect FULLFLASH [--board B] [--json]
tools/fw89img/fw89img mkimage --board B --elf ELF --out IMG [--version X.Y.Z] [--git-id HEX] [--dirty] [--debug]
tools/fw89img/fw89img build-flash --board B --base FULLFLASH --image IMG [--out OUT] [--data-image LFS.bin]
    [--also BOARD=FULLFLASH ...] [--install-out FILE]
tools/fw89img/fw89img verify --board B --base FULLFLASH --flash FLASH
```

Every command takes `--boards DIR` (default: the repository's `boards/`). In place of `--board`
and `--boards`, every command also takes `--flashmap FILE`: the `flashmap.json` boardgen writes to
`build/<board>/gen/` (T1.2, [../boardgen/README.md](../boardgen/README.md)). It holds the same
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
- `build-flash` without `--out` runs every check and writes nothing.
- `--also BOARD=FULLFLASH` names another phone of the same image (boards/images.toml) and that
  phone's own backup: the backup is checked like the base (step 1), and its accepted audio
  script joins the stock region as a further type 4 entry. FW89 takes the first script its
  board accepts (`platform/dsp/routing.c`), so the stock region serves every phone named. The
  rest of the stock region (DSP stream, NTC table) is the same bytes on the EL71 and the E71.
- `--install-out FILE` writes the image's regions from the start of fw to the end of crashlog
  (on the ELKA image 0xA0080000-0xA0FFFFFF, flash offset 0x80000) as one file to write at fw's
  start; since map version 3 that range erases the apps region between fw and stock too. The
  kit's install is the image and the apps-area file instead (`tools/apps_image.py`, D111). It leaves the data region and the kept regions alone. With `--also` the same file
  installs on every phone named.
- The kept regions (BCORE, EELITE, EEFULL) of every flash written are compared byte for byte with
  the base, after writing.

## Commands

**`inspect FULLFLASH`** prints:
- the size, SHA-256 and bootcore (name and version);
- the model: the board file whose flash size and bootcore match (or `--board`), and the stock
  model record at 0x8FC70 if there is one;
- the firmware slot at 0xA0080000: the pointer at 0x38, `CJKT` at 0x3C, the trampoline at 0x00
  and where the bootcore ends up (both entry forms of architecture §4);
- the FW89 header, if the slot holds a FW89 image;
- the kept regions with their share of non-0xFF bytes, the board's FW89 flash map and the stock
  region's index;
- for information, the stock firmware's own partition table, read with `@sie-js/fw`. FW89
  ignores it (D8), and nothing else in the tool uses that library.

`--json` prints the same as JSON (numbers in decimal).

**`mkimage`** turns an ELF into a flat image: every `PT_LOAD` segment with file data, placed at
its load address (`p_paddr`) relative to the fw region; gaps are 0xFF and the length is rounded
up to 4 bytes. It then fills in 0x00–0xFF (below). The ELF must leave 0x00–0xFF of the image to
mkimage: bytes it puts there must be 0x00, 0xFF or equal to what mkimage writes. The entry point
is the ELF's `e_entry`; it must lie in the image after 0x100. The git id defaults to the
repository's `HEAD` (first 8 hex digits) with the dirty flag from `git status`; `--git-id`
overrides it (dirty only with `--dirty`). The version defaults to 0.0.0.

**`build-flash`**, in order:
1. Loads the board file and checks the base: its size is the board's flash size, its bootcore
   name and version are the board's, and no kept region is blank (all 0xFF). The stock
   partition table is not read.
2. Reads the DSP startup stream (PLOAD/DLOAD records up to the BRANCH, as the bsp's
   `extract_dsp_firmware.pl` does) at the board's `[dsp] stream` address, else the first chain
   anywhere in the base that starts with a PLOAD to P:0000, whose SHA-256 is one of
   `stream_sha256` (as `tools/dsp_bundle.py` does at build time). None accepted is an error.
   With an empty list the stock region stays erased and a warning is printed. The entry is
   kept for the install and readback checks; FW89 doesn't boot the DSP from it: every image
   carries its own copy of the stream (D12, amended 2026-12-14).
   The audio-routing script (D85) likewise: at the board's `[audio] script` address, else
   wherever the base has a script header (format words 2, 22, 1, 4), as one of the
   `script_sha256` hashes over its `script_words` words. None accepted is an error; a board
   without `[audio]` gets no script entry.
3. Checks the image against the board: FW89 header present, header version, board id (the
   image's id for a board that shares one), image size, SHA-256, hardware ID (when the board
   sets one and has its own image), stock address, the flash map and its version, `CJKT` and both
   entry forms. An image larger than the fw region is refused, unless the board sets
   `image_into_apps` (below): then it may fill the apps region after fw too.
4. Starts from a copy of the base, erases every region that isn't kept, writes the image to fw,
   the stock region (index and blobs) and `--data-image` (if given; it must fit) to data. The
   apps regions (D43, D111) are left erased.
5. Checks the kept regions against the base, in memory and again on the written file.
6. Copies the base's ESN sidecar to `OUT.esn`: `BASE.esn` if it exists, else
   `build/cache/esn/<sha256 of base>.esn`, the cache `tools/emu/emu.py esn` fills. Without one it
   warns, prints the `emu.py esn` command, and removes a stale `OUT.esn`. FW89 boots without an
   ESN; the sidecar keeps the emulated phone's identity (doc/research/emulator-audit.md, "ESN").

**`verify`** is step 5 on its own: the flash and the base have the same size, and every kept
region is identical. It reports the first differing address and the number of differing bytes
per region.

## Board files

`boards/<board>.toml`. boardgen (T1.2) reads more keys from the same file (all of them are in
[../boardgen/README.md](../boardgen/README.md)); fw89img ignores keys it doesn't know. Integers
may be written in hex (`0xA0000000`). `flashmap.json` has the same keys, with decimal integers,
plus `"format": 1` and `"board"`, the board name, and `"image"`, the id of the image it shares
with other boards, if it does.

**Shared images (D84).** A board listed with others in an image of `boards/images.toml` (the S75
and S68 share `132x176`, EL71 and E71 share `240x320`) detects the phone at startup.
`--board` reads that file next
to the board files; `--flashmap` the `"image"` key. Such an image's header has the image's id as
board id, hardware ID 0, and the regions the image places (fw, stock, crashlog, apps; the same on
each of its boards), so one image passes the check with any of its boards. Since map version 3 a
one-board image's header lists the same kinds (the S75's eleven regions don't fit ten entries).

```toml
hardware_id = 407              # optional: expected hardware ID, written into the header (0 = unset)

[flash]
base = 0xA0000000              # address of file offset 0
size = 0x4000000               # flash size = fullflash size
block = 0x40000                # erase block; every region is aligned to it
map_version = 3                # bump when the map changes (`/data` is lost otherwise)
image_into_apps = true         # optional (EL71, E71, D111): the image may run into the apps region
                               # right after fw; the apps area then starts at the block after it

[[flash.region]]               # one per region, any order
name = "BCORE"
kind = "kept"                  # kept, fw, stock, crashlog, apps, data or spare (a spare named "EXIT" is the stock's log, with [exit] layout)
start = 0xA0000000
size = 0x40000

[bootcore]
name = "BC85"                  # at file offset 0x870 (SGOLD2) or 0xC70 (ELKA)
version = 0x0300               # 16-bit LE at 0x200 or 0x1200, followed by "LS"

[dsp]
mask = 0x0801                  # DSP mask ROM revision, stored in the stock index
stream = 0xA0C83C18            # where to look first; required when hashes are listed
stream_sha256 = ["e8c1…"]      # accepted SHA-256 of the stream; empty: stock stays erased

[audio]
script = 0xA081112E            # address of the audio-routing script (doc/hw/audio-scripts.md)
script_sha256 = ["c315…"]      # accepted SHA-256 of each script version
script_words = [0x3836]        # and each one's length in 16-bit words, in the same order
```

The loader refuses a map with gaps, overlaps or regions not aligned to `block`, one that doesn't
cover the whole flash, kept regions other than BCORE, EELITE and EEFULL (all three are
required), anything but exactly one fw, stock, crashlog and data region and at least one apps
region, a fw region not at `base + 0x80000`, an apps region out of ARM `BL` reach of the fw region
(more than 32 MiB from one end of the two to the other; D43), `image_into_apps` without an apps
region right after fw, duplicate names, and more than 16 regions. An image whose header would
list more than 10 regions (the header's limit) is refused when it is made.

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
| 0x44 | 1 | header version, 1 |
| 0x45 | 1 | number of regions (at most 10) |
| 0x46 | 2 | flash map version (`map_version`) |
| 0x48 | 4 | firmware version: major << 24, minor << 16, patch |
| 0x4C | 4 | git id: the first 8 hex digits of the commit |
| 0x50 | 2 | flags: bit 0 the tree had changes, bit 1 debug build |
| 0x52 | 2 | expected hardware ID (0 = not set, or a shared image) |
| 0x54 | 8 | board id (`el71`), or a shared image's id (`132x176`), ASCII, NUL-padded |
| 0x5C | 4 | image size in bytes |
| 0x60 | 4 | address of the stock region, where its index starts (the "DSP slot") |
| 0x64 | 32 | SHA-256 of the whole image, computed with these 32 bytes set to zero |
| 0x84 | 10 × 12 | the regions the image places, sorted by address; unused entries 0xFF. RAM-boot images (`tools/ramboot/mkram.py`) have no flash map: there 0x84-0x93 is the page CRC table's descriptor (`tools/ramboot/imgcrc.py`, doc/ramboot.md "Image check") and the rest 0xFF |
| 0xFC | 4 | reserved, 0xFFFFFFFF |
| 0x100 | | code (`head.S` entry) |

A flash map entry: `u8 id, u8 flags (bit 0: kept), u16 0, u32 start, u32 size`. Region ids:
BCORE 0x01, EELITE 0x02, EEFULL 0x03 (kept regions by name); fw 0x10, stock 0x11, crashlog 0x12,
data 0x13, spare 0x14, apps 0x15 (FW89's regions by kind; both apps regions have id 0x15).
Every image lists its fw, stock, crashlog and apps regions: five entries on the NewSGold maps.

## Stock region layout

The stock region (D19) starts with an index; with nothing to store it stays erased.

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
| 0x10 | 2 | type: 1 = DSP startup stream, 2 = MIDI bank, 3 = NTC table, 4 = audio script, 5 = SRT tones (doc/hw/srt.md fact S2) |
| 0x12 | 2 | type-specific: the mask ROM revision (0x0801) for the DSP stream; the instrument table's length in 16-bit words for a MIDI bank; the number of points (110) for the NTC table; the script's version (its header word 0) for the audio script; the number of tones (42) for the SRT tones |
| 0x14 | 4 | offset of the blob from the region start, a multiple of 0x100 |
| 0x18 | 4 | length in bytes |
| 0x1C | 4 | address in the stock firmware it was copied from |
| 0x20 | 32 | SHA-256 of the blob |

The NTC table (`ntc-table`, [doc/hw/battery.md](../../doc/hw/battery.md) fact 33) is the stock's
board temperature curve, 110 falling 16-bit values; `build-flash` always copies it when the base
has one with the accepted SHA-256 (found by shape and hash; the same bytes in every EL71, S75 and
S68 firmware checked), and warns when it doesn't (FW89 then holds the ramp's temperature state at
0).

The audio script (`audio-script`, [doc/hw/audio-scripts.md](../../doc/hw/audio-scripts.md), D85)
is the stock's audio-routing script, copied whole; FW89's interpreter (platform/audio) runs it
for every routing request and checks its hash again at start.

The MIDI bank (`midi-bank`, [doc/hw/dsp-midi.md](../../doc/hw/dsp-midi.md)) is the instrument
table followed by the wave data. `build-flash --stock-midi-bank` copies the stock one from the
base, found by content and checked by its SHA-256; without the option there is no bank entry (D75).

The blobs follow the index, each at the next 0x100 boundary; the rest of the region is 0xFF. The
DSP stream is stored as it is in the stock firmware: PLOAD/DLOAD records and the closing BRANCH.
Since D12's amendment of 2026-12-14 the firmware doesn't read this entry: `tools/fw89.py build`
puts the stream into the image itself (`tools/dsp_bundle.py`, the generated
`gen/fw89_dsp_stream.h`, preceded in the image by the 16-byte marker `FW89-DSP1-<phone>`), and
the DSP manager boots from that copy.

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
- `board`, `header`, `stock`, `flash`: unit tests for each step on synthetic data (a 2 MiB test
  board, a generated DSP stream and ELF; nothing from a real phone).
- `cli`: the command line end to end on synthetic files: the write guard (no `--out` writes
  nothing, `--out` equal to the base, a symlink or a hard link is refused), the negative cases
  (wrong board, wrong stream hash, oversized image, a kept-region byte changed, an image for
  another board), the ESN sidecar, and `--flashmap` giving the same image and flash as `--board`.
- `real`: `inspect` against the layouts in doc/research/flash-and-boot.md and a `build-flash`
  and `verify` round trip with a dummy image, on copies of `FW89_FULLFLASH_EL71` and
  `FW89_FULLFLASH_S75`; skipped when they are unset. The stock region must hold each phone's
  mask 0801 DSP stream (doc/hw/dsp-boot.md) with its accepted hash. The originals' SHA-256 is
  checked before and after.

Temporary files go to `build/host-tests/fw89img/`.
