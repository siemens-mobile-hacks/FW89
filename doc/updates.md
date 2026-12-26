# Firmware updates on the phone

FW89 on the EL71, E71, S75 and S68 installs firmware updates by itself from an `.upd89` file, from an
installed image and from a RAM boot. Opening one in Files shows its name, version, size and
description; **Install** ends FW89 and starts the updater, which writes the flash and restarts the
phone. Installing by cable is in [install.md](install.md).

## The file

An `.upd89` is a zip (members stored or deflated, no zip64 or encryption) with a text file named
`manifest` and the `.bin` files it places in the flash:

```
Name: FW89
Version: 0.6.0
Description: What is new.
Description: A second line.
Image: 240x320
File: 0x80000 00080000.bin
```

| Key | |
|---|---|
| `Name`, `Version` | one line each, required; at most 63 and 31 bytes |
| `Description` | any number of lines, at most 511 bytes together |
| `Image` | the image ids (`240x320`, `132x176`) or phones (`el71`) it is for; without it the firmware's header alone decides |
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

## From the prompt to the updater

1. `fw89_update_read()` (`ui/sdk/update.c`) checks the manifest, the places and the image's header
   for the prompt. The CRCs are the updater's.
2. `fw89_update_install()` draws the updater's screens in the phone's language and theme, because the
   updater has no fonts (it puts its numbers together from pictures of the digits), and makes the
   request (`platform/updater.h`).
3. powerd refuses below 30 % battery, with a charger too: step 4 stops charging, and the updater
   doesn't charge. Else it does the restart's steps: Bluetooth and the radio off, audio stopped,
   settings and logs written, `sync()`.
4. `updater_run()` (`platform/power/update.c`) stops flash writes, finds where the file lies, stops
   charging, the DSP's audio, the camera and the SIM card, masks every interrupt, stops DMA, and
   jumps. FW89 doesn't run again.

The file isn't copied: the request says where its bytes are. On the card those are sectors
(`FIOC_FATEXTENTS`, NuttX patch 0009); in `/data` flash addresses (`platform_volume_extents()`, patch
0017), with the scattered end of an ELKA file's last record copied into the request. A file anywhere
else is refused.

## The updater

`os/updater` is a program of its own on the bare-metal layer (`os/bare`) and FW89's drivers. The
image carries it as data (`ui/CMakeLists.txt`), and `tools/check_updater.py` fails the build if any
part of it were linked outside RAM.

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
open, and `hal_cfi_apps_open()` only blocks of the `fw` and apps regions. On the S75's Spansion the
sector's volatile DYB is cleared for its write and set again (D38).

## In a RAM boot

The same, and the update replaces the firmware in the phone's flash, the stock's if it is there: the
prompt says so. The RAM image itself still has no code that writes the `fw` region: the writer is in
the updater, which runs only after FW89 has ended (D147). An installed FW89 starts afterwards; the
stock's volumes stay as they are.

## SGOLD

Not supported: opening an `.upd89` says so ([sgold-parity.md](sgold-parity.md)).

## Tests

- `lib.test_upd89` (host): zip, manifest, places, header, damaged files, and what a block needs.
- `tools.test_upd89` (host): the packer, and the updater's link check.
- `test/emu/update_test.py`: an update from the card, larger than the updater's memory, and from
  `/data`; on the S75's Spansion with every DYB set; from RAM boots over the stock; and refused ones. Not tried on a phone yet.
