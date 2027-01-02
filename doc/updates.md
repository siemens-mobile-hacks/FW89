# Firmware updates on the phone

FW89 installs firmware updates by itself from an `.upd89` file: on the EL71, E71, S75, S68 and C81 from an
installed image and from a RAM boot, on the SGOLD phones from an installed image ([SGOLD](#sgold)). Opening one in Files shows its name, version, size and
description; **Install** ends FW89 and starts the updater, which writes the flash and restarts the
phone. If the firmware's SDK is older than the phone's, the question begins with a warning: apps made for the newer
firmware don't open until the phone is updated again. Installing by cable is in [install.md](install.md).

## The file

An `.upd89` is a zip (members stored or deflated, no zip64 or encryption) with a text file named
`manifest` and the `.bin` files it places in the flash:

```
Name: FW89
Version: 0.6.0
Description: What is new.
Description: A second line.
SDK: 1.2
Image: 240x320
File: 0x80000 00080000.bin
```

| Key | |
|---|---|
| `Name`, `Version` | one line each, required; at most 63 and 31 bytes |
| `Description` | any number of lines, at most 511 bytes together |
| `SDK` | the version of the firmware's SDK; the packers take it from the tree. Firmware without the line is taken to be older than any that knows the key |
| `Image` | the image ids (`240x320`, `132x176`) or phones (`el71`) it is for; without it the firmware's header alone decides |
| `Layout` | the flash layouts of the SGOLD phones it is for, any number of lines or names ([SGOLD](#sgold)). An SGOLD phone refuses a file without its layout, the other phones one that has the key |
| `File` | the offset from the flash's start, then the member's name; 1 to 16 of them |

The keys' case doesn't matter, unknown keys and lines that start with `#` are skipped, the text is
UTF-8. `tools/upd89.py` makes one:

```
tools/upd89.py pack --name FW89 --version 0.6.0 --description "What is new." -o fw89.upd89 \
    0x80000=build/el71/FW89_EL71_From_0008.bin
```

`lib/upd89` reads the file and refuses it unless every `File`

- lies whole in the `fw` and apps regions (0x80000 to the lowest place `/data` can start, `apps_min`), clear of BCORE, EELITE,
  EEFULL and EXIT, at an even offset, and over no other file;
- belongs to an update that has the start of the firmware, if it writes into the `fw` region at all.
  What is written at 0x80000 must be a FW89 image with this phone's image id in its header.

An update of the core alone is enough: installed packages keep working as they are, and the store
relinks those that call something that moved ([apps-store.md](apps-store.md#fixed-slots)). Their new versions come in a `.pkg89`:
`tools/kit.py` writes one with every default package beside the `.upd89`. A block that a file covers in part keeps the rest of
its contents.

## RAM uploads over ADB

[Plain adb](adb.md#install-firmware-directly-from-the-pc) sends a file to
`fw89 install -` through raw shell v2. FW89 reads until stdin closes. It
holds an `.upd89` archive as received. For a firmware `.bin` it checks the
image header, SHA-256 and any SGOLD Start checksum while compressing the
stream with raw DEFLATE. Only the compressed image has to fit in RAM.

On SGOLD2 use the core `_From_0008.bin`. On SGOLD use
`_Firmware_From_0084.bin` with an installed compatible Start. The phone
chooses the destination and leaves Start in place for a body-only update.
Use a regular `.upd89` to update Start too. Full dumps, combined core and
apps images, standalone apps areas and Start-only binaries are unsupported.

The packed upload limit is 6 MiB on SGOLD and 14 MiB on SGOLD2. Actual space
depends on the largest free heap block, which must also fit the request and
progress screen (384 KiB on SGOLD, 1 MiB on SGOLD2). If allocation fails, restart FW89 and retry.
The normal phone, layout, battery and pre-erase CRC checks still apply.

The upload runs in FW89. Before the first erase, FW89 stops other flash
writes, interrupts and DMA, then jumps to a separate program in RAM.
[The updater](#the-updater) runs from RAM throughout the write and verification.
Only then does it restart the phone. Power loss during programming may require
[cable recovery](install.md).

### Optional framed protocol

Clients that compress on the PC or show transfer progress can open
`adb shell -T -e none fw89 install-ram` with binary stdin.
Each reply is a line ending in LF. After `FW89-INSTALL/1`, send four little-endian
32-bit words giving packed length, packed CRC32, unpacked length and unpacked
CRC32. Set the last two to zero for a ZIP. Send up to 128 KiB after `READY`
and each `NEXT` (a full chunk except at the end). After `RECEIVED` confirms
the transfer CRC, send exactly `GO!\n` to request installation. Idle reads
time out after 30 seconds. Disconnecting before the commit discards the buffer.
`install: FAIL` reports rejection. `install: update starting` confirms handoff.
The updater moves the payload to its cache before reusing FW89's heap,
checks the contents, writes flash and restarts.

## From the prompt to the updater

1. `fw89_update_read()` (`ui/sdk/update.c`) checks the manifest, the places and the image's header
   for the prompt. The CRCs are the updater's.
2. `fw89_update_install()` draws the updater's screens in the phone's language and theme, because the
   updater has no fonts (it puts its numbers together from pictures of the digits), and makes the
   request (`platform/updater.h`). The pictures come from `ui/sdk/update_page.c`: on a small screen
   the name gives way to the messages, and the last one (done, refused, failed) takes the place of
   all but the title if it needs it.
3. powerd refuses below 30 % battery, with a charger too: step 4 stops charging, and the updater
   doesn't charge. Else it does the restart's steps: Bluetooth and the radio off, audio stopped,
   settings and logs written, `sync()`.
4. `updater_run()` (`platform/power/update.c`) stops flash writes, finds where the file lies, stops
   charging, the DSP's audio, the camera and the SIM card, masks every interrupt, stops DMA, and
   jumps. FW89 doesn't run again.

For **Install directly** in the [App store](market.md#downloads), the store
checks the archive in its download buffer for the prompt and again at
confirmation. The updater receives the same buffer and request layout as
an ADB upload. No file needs to survive shutdown.

For a disk update, the request says where the file's bytes are. On the card those are sectors
(`FIOC_FATEXTENTS`, NuttX patch 0009); in `/data` flash addresses (`platform_volume_extents()`, patch
0017), with the scattered end of an ELKA file's last record copied into the request. A file anywhere
else is refused.

## The updater

`os/updater` is a program of its own on the bare-metal layer (`os/bare`) and FW89's drivers. The
image carries it as data (`ui/CMakeLists.txt`), and `tools/check_updater.py` fails the build if any
part of it were linked outside RAM. The updater uses libnor’s synchronous program
and erase wrappers. Both CFI state machines use Thumb instructions to fit the SRAM
budget. The bus code uses ARM instructions for access to the processor status register.
Only the normal disk driver schedules work during an erase.

| Memory | Use |
|---|---|
| SRAM 0x80000 | page table, program, stack |
| SDRAM, first 14 MiB | the update file, if it fits; a larger one is read as needed. After it the files unpacked, if they fit too |
| SDRAM 0xA8E00000, 1 MiB | the request |
| SDRAM 0xA8F00000, 1 MiB | buffers, exception vectors |

The console says at the end how long reading the file, checking it, and comparing and writing took.

Nothing can interrupt it: it is the only program, with one thread; the only interrupts on are the
card's and the display's DMA; keys aren't read. It serves the PMIC's watchdog. Taking the battery out
is the one thing that stops it.

1. Everything is checked before anything is written: the places again, every file's CRC, the image's
   header. An error here says so on the screen and restarts the phone as it was. What was unpacked
   for the check is kept in SDRAM, so an ordinary update is unpacked once.
2. From the lowest address up, each erase block that holds the wanted data already is left alone. The
   others are unlocked, erased if they aren't blank where they change, programmed, compared and
   locked again, with three tries each. The flash is read for this through a second, cached mapping
   (`FLASH_CACHED`), where 32 bytes are one burst; commands and programming keep the uncached one.
   The screen counts how much of the update is done, and how much of that was written and how much
   was already there (`tally_count()`). "Already there" is small between two builds: code that
   moves changes nearly every erase block.
3. If the card is taken out it asks for it, for up to 30 minutes, and goes on with the same card.
4. The phone restarts. After an error in step 2 the screen says that the phone may not start; the
   cable then writes the firmware ([install.md](install.md), "When FW89 doesn't start").

The NOR driver's guard holds in the updater too: `hal_cfi_writable()` allows only the block that is
open, and `hal_cfi_apps_open()` only blocks of the `fw` and apps regions. On the S75's and C81's Spansion the
sector's volatile DYB is cleared for its write and set again (D38).

## In a RAM boot

The same, and the update replaces the firmware in the phone's flash, the stock's if it is there: the
prompt says so. The RAM image itself still has no code that writes the `fw` region: the writer is in
the updater, which runs only after FW89 has ended (D147). An installed FW89 starts afterwards; the
stock's volumes stay as they are.

## SGOLD

One file updates every SGOLD phone: they share the image `sgold`, and its parts lie at the
same offsets on every flash layout. `tools/kit.py` writes it as `FW89-<rev>_SGOLD.upd89`; by hand:

```
tools/sgold/update.py --image build/sgold/fw89-sgold.img --version 0.6.0 -o fw89.upd89
```

It has two `File` lines, 0x80000 (the [Start](sgold-start.md), one sector) and 0x840000 (the firmware's body), and names
the layouts it is for: `a`, `b88`, `b72` and `b56`. The stock's data between the two isn't in it. Both must be
there, the Start whole. The body's header has to fit its file and must not ask for a newer Start than the one beside it. The
Start is the same in every build, so the updater finds it in place and doesn't erase it. A file from before the
Start (its first part is another one in each build) is still taken, to go back to such a version. The packages come in a `.pkg89`, because the apps area differs by layout; an
`.upd89` that writes it has to name the layout. That is what
`tools/full_update.py` makes ([below](#with-the-apps-area)).

**What it may write**, flash offsets:

| Layout | Phones | Firmware | Apps area |
|---|---|---|---|
| `a` | S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72, SL65 | 80000–A0000, 840000–E00000 | 1000000–1800000 |
| `b88`, `b72`, `b56`, `sk65` | C75, ME75, CF75, CX75, M75, SK65 | the same | A0000–200000, 220000–800000, E00000–1200000 |

Nothing else, whatever the file says: BCORE, EELITE, EEFULL, the stock's EXIT and partition table, its
volumes and FW89's disk are outside. The phone's layout is the one FW89 found in its
flash at the start, not its name. The updater gets it in the request, takes the ranges from its own copy
of the board data (`platform/power/updater_runs.c`), and the NOR driver has a list of its own
(`hal_cfi_sgold_update()`). `flashmap.updater_sgold` compares the two for every sector. A block the
chip has locked down is found before the first erase, and ends the update. On the CF75's Spansion flash
the updater opens each sector by its volatile DYB and protects it again, as on the S75. The SK65's
second die is outside: it holds only a volume.

**Refused, with a message:**

- a flash FW89 only reads, and a phone FW89 has no board for;
- a RAM boot. The cable install keeps the stock's bytes for the way back
  ([s66-flasher.md](s66-flasher.md#return-to-stock)); an update over the stock would not, and a RAM
  boot doesn't know the battery's level. Install by cable first;
- below 30 % battery on the S66, S65 and CX70. On the others FW89 can't read the battery
  ([sgold-parity.md](sgold-parity.md)): the prompt says so and asks to charge it fully first.

**The end is a restart,** also after a refusal by the updater, with the stock's own steps
([hw/sgold-s66-power.md](hw/sgold-s66-power.md#restart)). It is proven on no phone yet: the screen says to
switch the phone on if it stays off, and stays for 8 seconds.

| Memory | Use |
|---|---|
| SRAM 0x80000 | program, stack: the page table is in SDRAM, the drivers need its room |
| SDRAM, first 6 MiB | the update file and what is unpacked, as above |
| SDRAM 0xA8600000, 1 MiB | the request |
| SDRAM 0xA8700000, 1 MiB | buffers, exception vectors, page table |

The display goes on as FW89 set it up, the CPU at FW89's clock.

**After a cut in the middle** the Start finds the body incomplete at the next start and switches the phone off, which
looks like a dead phone. Write the build's `FW89-<rev>_SGOLD_Firmware_From_0084.bin` by cable
([sgold-install.md](sgold-install.md#a-new-version)), or the `.upd89`'s own 00840000.bin (it is a zip) at 0x840000. The
cable gets in as before, because the updater left the Start alone. Only an update that brings another Start, such as the
first one of an FW89 from before it, has a moment in which a cut leaves the phone without its service hook: the
first sector, about a second. Then a loader needs the phone's own key.

**Proven so far:** in the emulator only. S66 and S65 from the stock's `/data` and from FW89's own disk,
C75, CX75, CF75 (Spansion flash) and SK65 from the stock's `/data`, the last two from FW89's disk too; an FW89
from before the Start to one with it (S66), and an update cut in the middle and repaired with the firmware
file (S66, C75). From a memory card the S66 and CX75, in an emulator with a model of their bridges' card
controller; the usual one has none ([gap](emu-gaps/2026-12-13-s66-mmc.md)), so the test is skipped there.
The other phones share the code and the ranges, but no install of
FW89 on them has been tried on a phone either ([sgold-port.md](sgold-port.md)).

## With the apps area

A new SDK major stops every installed app until it is rebuilt, and the Store replaces only apps that are
marked as its own. For a phone with older ones, `tools/full_update.py` makes updates of the firmware
and the default apps together, from a kit's core-only `.upd89` with the release files beside it:

```sh
tools/full_update.py -o first-update kit/flasher/*/*.upd89
```

There is one file for layout A, one for layouts B and one for each SGOLD2 image.

- **Every installed app is replaced** by the default ones. `/data` isn't touched.
- **SGOLD2:** the file ends at 0x1000000, above which the user's `/data` may start, and leaves out
  `ffmpeg-extra`, which the Store then offers. An app of another name above that address stays as it was. On
  the SK65 the same goes for apps above 0x1200000.
- **The file is larger than an SGOLD's updater memory,** so it is installed from Files, not over ADB. It
  needs about 8 MB free in `/data` or on the card.
- **Keep it out of the kit and of the Store's uploads,** where every `.upd89` has to be a release.

## Tests

- `lib.test_upd89` (host): zip, manifest, places, header, damaged files, and what a block needs.
- `tools.test_upd89` (host): the packer, and the updater's link check.
- `test/emu/update_test.py`: an update from the card, larger than the updater's memory, and from
  `/data`; on the S75's and C81's Spansion with every DYB set; from RAM boots over the stock; and refused ones. Not tried on a phone yet.
- `flashmap.updater_sgold` (host): the ranges of every SGOLD layout, and files in a volume of parts.
- `test/emu/sgold_update.py` (update_test.py's `s66`, `s65` and `--phone c75`, `cx75`, `cf75`, `sk65`): compares the whole flash
  byte by byte with what it was when the updater took over, and the blocks the chip saw unlocked with
  those that changed: never the Start. The CF75 starts with every DYB set and may see no PPB, lock register or
  password command. `--case cut` kills the phone in the middle of the body.
