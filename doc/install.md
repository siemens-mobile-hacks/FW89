# Installing FW89 on a phone

How to back a phone up, try FW89 without installing it, install it, update it, and go back to the
stock firmware. Building the files is in [development.md](development.md); how the RAM boot works is
in [ramboot.md](ramboot.md); a first run on hardware follows the checklist in
[hardware-bringup.md](hardware-bringup.md).

| Phone | Way in | Install |
|---|---|---|
| EL71, E71, S75, S68, C81 (SGOLD2) | RAM boot over the cable (the kit has none for the E71 and C81), or from the card on the EL71 v45 and S75 v47 | [one file, or a core and an apps file](#install-sgold2) |
| S66, S65 (SGOLD) | RAM boot over the cable | [the same files for every SGOLD phone](sgold-install.md) |
| SL65 (SGOLD) | RAM boot over the cable, which doesn't write the flash | the same |
| Other SGOLD phones | none | the same; tested in the emulator only |

## Read this first

- **An install never writes BCORE (the bootcore), EELITE or EEFULL (the EEPROM).** The bootcore is
  the way back into a phone whose firmware doesn't start, and the EEPROM holds this one phone's
  calibration and keys. Neither can be recreated without a backup. Running FW89 writes only two
  calibration fields of EEFULL, on SGOLD2 phones, as the stock does
  ([ramboot.md](ramboot.md#what-may-be-written)).
- **Never write a whole fullflash,** not even the phone's own backup, and never an emulator flash
  (`*-emu.bin`). Write only the ranges an install or its undo names.
- **One phone's backup never goes onto another phone.** It holds the IMEI's copies, the calibration
  and the boot key that belong to that handset.
- **Use the web-tools flasher, never flasher89's write command.** Leave "Skip bootcore" ticked.
- An interrupted write can leave a phone that starts neither firmware. Use a charged battery and a
  reliable cable, and let every write complete. On hardware, getting back into a phone whose
  firmware lacked the service hook was done on the owner's EL71 and S66, with a loader that carries
  the phone's own key ([below](#5-when-fw89-doesnt-start)).
- FW89 replaces the stock firmware; there is no dual boot. Private data stays private: backups, undo
  files and built firmware (which carries the stock's DSP stream and tables) are never published or
  committed.

## 1. Back up

Do this before the first RAM boot too: a RAM boot writes the phone's own file system.

1. In the web-tools flasher choose the driver, the phone and the speed, press **Connect**, then tap
   the red key of the switched-off phone. A phone without a built-in driver needs one loaded with
   **Custom .vkd**. For writing, the driver should mark BCORE as `bootcore` and EELITE and EEFULL as
   `nowrite` (`MCUMemAreaNN = name, address, size, bootcore|nowrite`): the flasher then skips them.
   sieflasher's `emulator.vkd` marks none, so it is for reading only.
2. Read the whole flash: From Address `0`, Size `4000000` (64 MiB) on SGOLD2, `2000000` (32 MiB) on
   the S66 and its relatives. **Save File**.
3. Read it a second time and use **Compare with file**. The two reads must be identical. If they
   differ, read again and find out why (cable, speed) before anything is written.
4. Compare the kept regions with every older dump of the same phone. They must be equal; other
   regions differ where the stock firmware wrote its files.
5. Keep two copies on different media, and export the files you need separately.

Kept regions, as offset and size in the flash:

| Phone | BCORE | EELITE | EEFULL |
|---|---|---|---|
| EL71, E71, S68, C81 | 0x0000000, 0x40000 | 0x0040000, 0x40000 | 0x3F40000, 0x80000 |
| S75 | 0x0000000, 0x40000 | 0x0040000, 0x20000 | 0x3FA0000, 0x40000 |
| S66 and layout A | 0x0000000, 0x20000 | 0x0FE0000, 0x20000 | 0x0220000, 0x40000 |

The other SGOLD phones' are in [storage.md](storage.md#flash-maps-of-the-sgold-phones).

The flasher takes a file's address from its name: `_From_` and **two or four** hex digits, in units
of 64 KiB (`_From_0100` is 0x1000000). A dump named with three digits (`_From_100`) is loaded at
offset 0, which is the bootcore: rename it before opening it.

## 2. Try it from RAM

[ramboot.md](ramboot.md#loading-over-the-cable) loads FW89 into the phone's memory over the serial
cable. The installed firmware isn't touched, and taking the battery out starts the stock firmware
again. FW89 does write the phone's own `/data`, `/cache` and `/config` volumes, and the stock
firmware sees those changes.

<a id="install-sgold2"></a>

## 3. Install (EL71, E71, S75, S68, C81)

### The files

The generic image builds from [verified vendor resources](../third_party/stock-resources).
It cannot check your phone's stock firmware or bootcore without a backup.
Keep an original 64 MiB backup before installing. One
image serves the EL71 and E71, another the S75, S68 and C81, and finds the phone at start.

| Model | Firmware build | Core file |
|---|---|---|
| EL71 | `python3 tools/fw89.py build --board el71` | `build/el71/FW89_EL71_From_0008.bin` |
| E71 | `python3 tools/fw89.py build --board e71` | `build/e71/FW89_E71_From_0008.bin` |
| S75 | `python3 tools/fw89.py build --board s75` | `build/s75/FW89_S75_From_0008.bin` |
| S68 | `python3 tools/fw89.py build --board s68` | `build/s68/FW89_S68_From_0008.bin` |
| C81 | `python3 tools/fw89.py build --board c81` | `build/c81/FW89_C81_From_0008.bin` |

The S75's, S68's and C81's files are the same image, and so are the kit's `S75_S68_C81` files below: one
set installs on all three. No C81 has run FW89 yet; [hw/board-c81.md](hw/board-c81.md#not-proven-on-a-c81)
lists what only a phone can show.

**The core file** starts at raw flash offset `0x00080000` (CPU address `0xA0080000`) and holds the
startup block and the body in address order. Only the final erase block is padded with erased bytes.
Its length depends on the build and the phone's erase blocks.

<a id="the-apps-area-file-d111"></a>

**The apps area file** covers the area for installed packages, from the end of the fw region. It
holds the image's default packages already installed (Music, Java, the Agave browser and most other
apps, and FFmpeg; [apps-store.md](apps-store.md#what-the-image-ships-as-packages)) and ends after the
last erase block they use, at `0x1000000` at the earliest.
**With the core file alone those apps are missing.** Agave has code under the LGPL: whoever hands the
file on also offers that source. The source location is in `build/<image>/notices/agave.txt`.
The build leaves firmware and package notices in that directory for distribution outside the phone.

| Phones | Apps area (raw offsets) |
|---|---|
| EL71, E71, S75, S68, C81 | `0x800000`–`0x1800000` |

On the EL71 and E71 the image may be larger than its 7.5 MiB region (`image_into_apps` in the board
files); the apps area then starts at the erase block after the image's end, and the build says how
far over it is. The S75, S68 and C81 image must fit. Make the file with
`python3 tools/fw89.py flash --board el71 --also e71=E71.bin --apps-out 'Apps{n}_From_{from}.bin'`;
the log names its range. `--no-default-packages` leaves the area empty, and the file then ends at `0x1000000`.

`tools/kit.py` ([development.md](development.md#the-hardware-kit)) writes five files per image:

| File | Contents |
|---|---|
| `FW89-<rev>_<PHONES>_From_0008.bin` | the core |
| `FW89-<rev>_<PHONES>_Apps1_From_<addr>.bin` | the apps area with the default packages |
| `FW89-<rev>_<PHONES>_Full_From_0008.bin` | both in one: the core, erased bytes up to the apps area, the apps area file |
| `FW89-<rev>_<PHONES>.upd89` | the core, for the phone to install itself ([updates.md](updates.md)) |
| `FW89-<rev>_<PHONES>_Apps.pkg89` | every default package in one file, opened in Files |

Don't use the emulator's full flash or the output of `flash --install-out` on a phone; the second
has an empty apps area.

### Writing

1. Check `SHA256SUMS`, the phone's model, the battery and the cable.
2. Open the Full file, or the core file. Check From Address (`0x00080000`), the length and file
   offset zero, then **Write Memory**. Don't interrupt it.
3. With separate files, open the apps file next and write it at the address in its name. The two are
   always written together.
4. Read the ranges back and compare them with the files before the first start. A full read must
   equal the backup everywhere outside those ranges.
5. Start the phone. The first start takes longer: with a blank data region (a phone whose drives were
   erased, not one with the stock's files) FW89 formats it first and shows how far it is. That is about
   5 minutes on the S75 and other phones whose flash has no blank check, and seconds on the EL71, E71 and
   S68. Keep the battery in. After it, the phone differs from the backup in
   its data region, in EXIT (the crash and turn-off log, which FW89 keeps in the stock's format) and
   perhaps in the two EEFULL fields above.

The start on the console (115200 baud) is the banner without `ram-boot`, then the lines in
[debug-console.md](debug-console.md#serial-lines-and-the-boot-test).

FW89 keeps the stock's file system and mounts its volumes, which start above everything these files
write, so the phone's files stay. It formats a
data region by itself only when the region is entirely blank. [Erase
drives](storage.md#erase-drives) turns the stock's volumes into one FW89 disk. **It erases every
internal file,** and afterwards only the backup's data region brings the stock's files back.

## 4. Update

Without a cable: put an `.upd89` file on the card or the phone and open it in Files
([updates.md](updates.md)). An SGOLD phone switches off at the end: switch it on again. Then open the matching `_Apps.pkg89` the same way: it
installs the default packages of that build, and leaves the others you installed. Over the cable:

Write the new core and apps files together, or the Full file, the same way. The default packages come
back with the apps or Full file. Packages installed by hand are gone if they lay in the part of the
apps area that the file covers, so copy them from `/app` first. `/data` isn't touched if the
application area is at least 16 MiB, which Settings → Storage → Drive sizes shows. **On a phone with a
smaller application area the apps and Full files overwrite the start of its disk, and every file on it
is lost:** enlarge the area to 16 MiB with Drive sizes first, which keeps the files, or copy the files
off the phone and use Erase drives afterwards. A phone with an older flash map is updated the
same way: FW89 never reads what an older map left in the apps area and erases it before use.

## 5. When FW89 doesn't start

Every FW89 flash image answers the bootcore's service hook, so a flasher's ordinary (keyless) loader
still connects with FW89 installed ([hw/uart-boot.md](hw/uart-boot.md) facts 20–31).

| What happens | What it means | What to do |
|---|---|---|
| Nothing, or off after a few seconds | FW89 didn't get as far as serving the PMIC watchdog | read back, compare, write the file again |
| It restarts every few seconds | the SCU watchdog (3 s after reset) wasn't stopped | the flasher can still connect during a restart; write again or go back to stock |
| `FW89 <image>: Invalid HW: …; switching the phone off` | the image doesn't know this hardware | go back to stock and report the line |
| The flasher gets `No answer from the boot`, `preloader is not responding` | the firmware slot has no valid hook: a half-written slot, a foreign image, or an FW89 older than the hook | a loader with the phone's own key |

**A loader with the phone's own key** works whatever is in the slot. The key is EEPROM block 52
(else 320), 16 bytes at offset 0x40 of the loader (fact 24). It comes from the phone's backup, which
is one more reason to have one; such a driver is private. The install file holds the startup block
first and is written upwards, so a write that stops halfway still leaves a working hook (tested in
the emulator).

If a speed chosen in Settings → Processor keeps an S66 from starting, hold `*` while switching it on
([s66-flasher.md](s66-flasher.md#what-happens-on-startup)).

## 6. Back to the stock firmware

1. Save the files you want to keep from the phone.
2. From the phone's own backup, write back 0x80000 up to where the stock's file system starts:
   0x2040000 on the EL71 and E71, 0x2000000 on the C81, 0x1C00000 on the S75 and S68. That is what the install wrote and what
   packages may have been installed in since. **Write the first erase block (0x80000) last:** the
   stock's service hook needs the stock's body.
3. If Erase drives was used, or the data region was formatted, write the backup's data region back
   too. Everything changed since the backup is lost.
4. Read back, compare with the backup, and check that BCORE and EELITE are unchanged. EXIT may
   differ, and so may EEFULL on an SGOLD2 phone: FW89 appends records there as the stock does. Leave
   both as they are.

If the stock's volumes were kept, the stock firmware starts with its files as FW89 left them. In the
emulator it reads back what FW89 wrote ([ramboot.md](ramboot.md#emulator-tests)); no such check on a
phone is recorded.
The S66's way back is in [s66-flasher.md](s66-flasher.md#return-to-stock).
