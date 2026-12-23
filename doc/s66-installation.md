# Installing FW89 on the S66

What an installation changes in the S66's flash, what must never be written, and what the optional
single disk replaces. The steps with the flasher are in [s66-flasher.md](s66-flasher.md); the
general rules for every phone are in [install.md](install.md#read-this-first).

## Recommendation

Try the emulator fullflash with the original three stock volumes first. Use the phone's own backup
for each installation and keep a separate untouched copy. Creating one larger disk is a separate,
destructive choice. An installed FW89 has run on the owner's S66; the disk reset and the rollback
have been tested in the emulator only.

The target is the 32 MiB S66, BC65, hardware ID 333. The map below is specific
to the checked S66 layout. Other phones, including S68, require their own maps.
All offsets are raw file offsets, hexadecimal, with **exclusive** end addresses.
The S66 maps this device at A0000000. Do not enter these offsets as CPU addresses.

## Map before the optional disk reset

| Contents | File range | Treatment |
|---|---|---|
| Stock bootcore | 000000–020000 | Never write |
| FW89 startup | 080000–0A0000 | One 128 KiB sector |
| EEFULL | 220000–260000 | Never write either sector |
| FFS_B, cache | 260000–2E0000 | 4 sectors, 512 KiB |
| FFS_C, configuration | 2E0000–4E0000 | 16 sectors, 2 MiB |
| FFS, user data | 4E0000–800000 and 1800000–2000000 | 89 sectors, 11.125 MiB |
| FW89 body | 840000–E00000 maximum | Use only the image length and retain the tail of the last sector |
| EELITE | FE0000–1000000 | Never write |
| Every other byte | All gaps and unused sectors | Preserve, including partition tables and stock-derived resources |

[Flash evidence](hw/sgold-flash.md) and [volume tables](hw/sgold-ffs.md)
identify the source descriptors. Never treat 080000 through E00000 as a
single writable span. Its middle contains calibration, data and stock tables.
The fullflash emulator file includes private information and **must never be
written wholesale to a phone**.

## Preflight on the host

Run these commands in the FW89 tree with a verified stock S66 dump and a
private output directory. The first command validates the model, EEPROM and
block tables, then emits a read-only map and reference hashes. The rehearsal
uses temporary copies and deletes them on exit.

```sh
python3 -m tools.sgold.layout_plan "$FW89_FULLFLASH_S66" > s66-map.json
make -C third_party/sieffs img build/sgold-pack
python3 -m tools.sgold.rehearse_volume "$FW89_FULLFLASH_S66"
```

1. Obtain two complete reads from the same handset, with a power cycle between
   sessions if needed. Compare all bytes and reconcile any differences before
   proceeding. Keep both backups and their SHA-256 values off the device.
2. Validate model, chip, region descriptors and every block address. Export
   files and metadata from all three filesystems. For preservation, check the
   journal and export a complete readable tree. If a volume is damaged, retain
   the raw backup for recovery. Missing filesystems can be initialized later.
   Reject unknown hardware and partition layouts.
3. Prepare a private package and its reverse from this exact base. Check the hashes for both
   complete images and every individual Flasher buffer. Rehearse both directions offline and in the
   emulator.
4. Verify an independent recovery connection with the BSP RAM diagnostic.
   Retain the stock bootcore and an offline restore path. Use stable power.

## A. Replace the OS while keeping the stock volumes

The default package changes the startup sector and the firmware body, and erases the crash log
sector (17E0000) if the stock has bytes there. The Flasher tool copies untouched bytes into the last
partial sector. Validate the stock table at 83A458–83A9BF, both runs of the 89-block Data volume,
cache, config, bootcore and both EEPROM areas byte for byte before the first boot.

Program and verify the body before switching
the startup sector. This ordering does not guarantee a bootable intermediate
state. An interruption can require the independent cable recovery path.
On cold boot check image integrity, board ID, display and keypad. Check that
/data, /cache and /config mount with the expected counts and no unexpected
repairs. Save, reopen and delete a temporary test file on each volume. Reboot
without the cable and verify persistence, settings and clean shutdown. Check
the changed-sector list against the package and the three volume maps.

For rollback preserve any newer user files first. With verified stock-format
volumes, restoring the original OS sectors can keep those files. Test the
result on a disposable copy under stock firmware first. If an exact return
to the backup is required, separately restore the original volume sectors,
which discards later changes. Verify every changed sector. Never overwrite
bootcore or EEPROM as part of rollback.

## B. Opt in to one shared disk

**Erase drives destroys the original files and settings.** Keep the untouched
fullflash and separately export files you intend to use later. The reset
creates a fresh FW89 filesystem on the internal chip. It leaves the removable
card alone. See [startup and confirmation](s66-flasher.md#what-happens-on-startup)
for the user interface.

The disk uses **139 × 128 KiB = 17.375 MiB raw** ([D116](decisions.md)). This includes the 109
original filesystem sectors and 30 more sectors (3.75 MiB) of obsolete stock code. The spare block,
record tables, configuration and cache reduce usable file space. The runs appear in order in
`maximum_runs` from `layout_plan.py`; every layout A phone (S65, S66, SP65, CX65, CX70, M65, C65,
C6V, C72, SL65) gets the same disk (boardgen's `SGOLD_DISK`).

| Raw offset range | Logical sectors | Previous use |
|---|---:|---|
| 020000–080000 | 3 | Before the startup sector |
| 0A0000–220000 | 12 | Between startup and EEFULL, EXIT included |
| 260000–800000 | 45 | Cache, Config and the first 25 Data sectors |
| E00000–FE0000 | 15 | Beyond the last FW89 code bank |
| 1800000–2000000 | 64 | The final 64 Data sectors |

The last logical sector at 1FE0000 spans four physical 32 KiB erase blocks.
No separate flag sector is needed. FW89 identifies the disk by its
volume signature. An interrupted format can leave the layout incomplete.

### What stays out of the disk

* Bootcore, startup, EEFULL and EELITE take five sectors in total.
  The startup stub transfers control to the body before storage starts.
* The three 2 MiB banks from 800000 to E00000 contain the partition tables
  and the firmware executing directly from NOR. Even the unused gap before
  the tables and any space at the end of the body share banks with running
  code. All 48 sectors are reserved. The linker and image tools enforce the
  exclusive E00000 limit.
* 1000000–17E0000 (62 sectors, 7.875 MiB) is the apps area (D111), on the stock layout and with the
  disk alike. It includes the two sectors 1180000–11C0000 that hold the stock's [DSP routing table
  and boot stream](hw/sgold-s66-dsp.md) (119D838–11A04DE, 11A8886–11AAC6E). Every SGOLD image and
  RAM payload carries both, taken from the donor fullflash at build time, so nothing on the phone
  reads these sectors. The apps area holds most apps and FFmpeg as packages (D131). The install
  files don't include them: install `build/sgold-132x176/packages/*` from Files or Terminal. Until
  then the menu says "Not installed" for them, and without `ffmpeg.pkg89` a video says "Install
  FFmpeg (ffmpeg.elf) to play videos".
* 17E0000–1800000 is FW89's crash log (D117).

The firmware saves the [EELITE battery calibration](hw/sgold-s66-power.md)
before mounting. If that check fails, the firmware blocks storage and drive
reset.

### The disk from before 2026-12-18

Old builds made a 201-sector disk (25.125 MiB) that also took the apps area's
range. FW89 recognises it by the FW89 tag in those sectors, mounts it read-write
as before and leaves the phone without apps area. At start it says so ("Phone
memory has the old layout…"), and Erase drives offers to replace it ("…in the
new layout?"). The replacement erases all 201 sectors and formats the
139-sector disk. A cut while it erases leaves a disk FW89 reports as damaged
(tags left in the apps area's range, or too few in the new disk), never one
mistaken for either disk, and Erase drives starts over. It never happens without
that confirmation. Back up the files first: the replacement erases them.

### Verification and rollback

Use `full.py --verify --after-run --pooled` to check an emulator image
after starting the reset. This allows changes in the disk's runs, the apps area
and the crash log only (`CHANGED_RANGES`, which also covers the old disk). It
checks the firmware and all other reserved bytes against their expected
contents. Verify the filesystem separately by saving files, rebooting,
reopening them and comparing their contents.

**Even a partially completed erase invalidates OS-only rollback.** The disk
replaces parts of the original OS. Use the [full recovery
procedure](s66-flasher.md#return-to-stock) with the same handset's original
backup. Recover the contents of the five changed runs (`CHANGED_RANGES`) and the
firmware windows before booting stock. Verify the entire 32 MiB readback against the backup. This
discards changes since the backup.

### What the offline rehearsal covers

`rehearse_volume.py` tests a smaller 109-sector arrangement using only the
three original volumes (`proposed_single_volume` in the JSON). It copies every
Data, Cache and Config file, checks paths and hashes and restores the original
image. It omits proprietary metadata,
timestamps, attributes and record IDs. Its output is unsuitable for the
139-sector disk. Physical power-loss recovery remains untested.
