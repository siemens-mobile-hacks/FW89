# S66 with Siemens web-tools Flasher

How to make the install files for an S66 from its own backup, write them, and go back to the stock
firmware. The flash map and the reasons are in [s66-installation.md](s66-installation.md).

This kit is experimental. It is for the 32 MiB S66 with BC65 0200 and hardware ID 333. The files are
tested in the emulator. An installed FW89 has run on the owner's S66, and a loader with that phone's
own key connected to it again ([hw/uart-boot.md](hw/uart-boot.md) fact 29). Recovery from an
interrupted write on a phone remains unverified. Use a fully charged battery. Keep the original
backup on a second device. Do not use another handset's backup.

## Build outputs

`python3 tools/fw89.py build --board sgold-132x176` publishes
`build/sgold-132x176/flasher/s66/FW89-s66-Flasher.zip`. The archive
contains FW89 (`fw89-s66.img`), its apps (`fw89-s66-apps.bin`), the offline tools, checksums and
instructions. Extract it into a fresh directory and run `sha256sum -c SHA256SUMS` there. The commands
below work there as in the source tree, with those two names for `image` and `apps`.

Set `FW89_FULLFLASH_S66` to the verified stock backup before building. The
firmware then embeds the validated S66 DSP stream and audio routing data.
Use `FW89_AUDIO_S66` to choose a separate S66 stock backup for those resources.
The build fails without either variable: no image reads the stock's audio sectors
(1180000–11C0000), which belong to the apps area.
The installer checks the resource hashes in whichever source the build uses.
The DSP streams of the other SGOLD phones come from further dumps ([sgold-port.md](sgold-port.md)).

Setting `FW89_FULLFLASH_S66` also generates `private/install`,
`private/undo-os-only` and `private/README.txt` beside the ZIP. The backup and
these device-specific buffers stay outside the archive. A configured
but unreadable or incompatible backup fails the build. The next installed
build removes the previous generated kit and private buffers before compiling.
Keep original backups and readbacks outside the build directory.
RAM and diagnostic builds do not replace this kit.

Music, Java, Video, FFmpeg and most other apps are packages
([apps-store.md](apps-store.md#what-the-image-ships-as-packages)). The apps file holds them, linked
to this one image: write both from the same build. Without it the menu says "Not installed" for them.

## Make the buffers

A build with `FW89_FULLFLASH_S66` set has already made them. To make them by hand, use Python 3.10
or later, in the FW89 source tree or the extracted archive. Compare two complete stock reads
from the same phone. If they differ, resolve the differences first. Set
`stock` to that verified original. Keep the output directory private because
the undo files contain part of the original firmware.

```sh
stock=/path/to/original-32MiB.bin
image=build/sgold-132x176/fw89-sgold-132x176.img      # the archive's fw89-s66.img
apps=build/sgold-132x176/apps.bin                     # the archive's fw89-s66-apps.bin
python3 tools/fw89.py flash --board s66 --base "$stock" --apps-out "$apps"  # source tree only
cmp "$stock" /path/to/second-read.bin
python3 tools/sgold/flasher.py --base "$stock" --image "$image" --apps "$apps" --out private
cat private/README.txt
(cd private && sha256sum -c SHA256SUMS)
```

For an emulator trial, the following command assembles a full copy. It
does not use the phone. Select S66 and load the resulting copy in the emulator.

```sh
python3 tools/sgold/full.py --board s66 --base "$stock" --image "$image" --out s66-emu.bin
```

**Never write the .img or emulator .bin as a single buffer.** Both contain
ranges between the firmware pieces that must be skipped. The .img has
padding where the phone keeps user data, calibration and partition tables.

## Flasher fields

Only use files from `private/install`. The filenames encode the raw device
offsets for **Open File**. Verify all three fields after opening each file.
The generated README gives exact hexadecimal sizes for this build. The final
body sector includes any remaining original bytes from the backup.

| Order | File | From Address | Size | Use From Offset |
|---|---|---|---|---|
| 1 | 1-body_From_0084.bin | 0x00840000 | Entire file as listed in README | 0x00000000 |
| 2 | 2-startup_From_0008.bin | 0x00080000 | 0x00020000 | 0x00000000 |

If the backup has stock bytes in FW89's crash log sector, the kit adds
`3-crashlog_From_017E.bin` (one erased sector at 0x017E0000). The apps file comes last:
`3-apps_From_0100.bin`, or `4-` with a crash log file, 0x007E0000 bytes at 0x01000000. The README
lists what this build has.

Do not add A0000000 to the address. Do not include the gaps between the
files. The **last accessed** label is informational. **Size** controls the
write length. Keep power stable. Read back and compare the first range before
writing startup. If the phone already has this Start ([sgold-start.md](sgold-start.md)), `2-startup` changes nothing and
can be left out. Do not boot between writes. If a write is refused or a
comparison fails, stop and keep the original backup. Do not attempt to
unlock the bootcore. Save a complete readback before first boot and check it.

```sh
python3 tools/sgold/flasher.py --base "$stock" --image "$image" --apps "$apps" --verify before-first-boot.bin
```

## What happens on startup

A clean stock layout keeps Data, Cache and Config. A previously created
FW89 disk opens as one drive. If storage is missing or damaged, the UI
explains the condition. Choose Off to preserve the current contents. If a
disk is damaged and files matter, recover them from the backup first. An
I/O error blocks erasure. The firmware also checks for a fresh battery
reading above the gauge’s empty range and checks each erase block for
protection. These checks cannot guarantee sustained voltage during an erase.

To deliberately start over, use **Settings → Storage → Erase drives** or the boot prompt. Continue
to the warning, then press **#** to erase. Cancel before # to keep the files. Wait for completion,
switch off and restart. The single disk uses 139 sectors of 128 KiB each, including space formerly
occupied by stock code, beside the 7.875 MiB apps area. Filesystem overhead reduces the 17.375 MiB
raw capacity. This erases all internal files and settings. It does not migrate files or erase a
removable card. The cable RAM image has no such command.

If a speed chosen in **Settings → Processor** (208 MHz, for example) keeps
the phone from starting properly, hold **\*** while switching on: that start
runs at 104 MHz. The saved speed is kept and applies again at the next
start, so choose another one in Settings during the 104 MHz start.

## Update

An installed FW89 updates itself from `FW89-<rev>_SGOLD.upd89` opened in Files, on layout A and B phones
([updates.md](updates.md#sgold)); the matching `_S66_Apps.pkg89` follows after the next start. If the
update is cut off, the phone switches off at each start until the firmware is written by cable: `1-body` of buffers
made for the new build from the same backup, or its `…_SGOLD_Firmware_From_0084.bin`
([sgold-install.md](sgold-install.md#a-new-version)).

An update can write more of the body range than the first install did, and its undo files then miss
that part. Before a return to stock after an update, take the whole range from the backup and write it
in place of `1-body`, at From Address 0x00840000, size 0x005C0000:

```sh
dd if="$stock" of=stock-body_From_0084.bin bs=128K skip=66 count=46
```

`--verify` and `--recover` compare with one image. After an update give them the new one; they can still
refuse, because bytes of a longer earlier image stay behind the new one's end.

## Return to stock

If the three original disks are still intact, the files in
`private/undo-os-only` reverse the firmware installation. Write all of them in
numerical order: the last one, `apps_From_0100`, puts back the part of the stock OS that
FW89's installed packages replace. If a kit lacks that file, make new buffers
from the same backup before using its undo. Test the
result on a private copy first. Recover newer files before any rollback.

**After starting a format, even if interrupted, OS-only undo is unsafe.**
Use the same original backup, the same FW89 image and a fresh complete
read from the device. The following command checks that the installed
firmware, bootcore, EEPROM and other reserved bytes match the expected
copy before producing separate buffers for the original disk areas and OS.

```sh
python3 tools/sgold/flasher.py --base "$stock" --image "$image" --recover current.bin --out rollback
cat rollback/README.txt
(cd rollback && sha256sum -c SHA256SUMS)
```

This rollback loses all changes since the original backup. Follow the
generated order, verify each range and compare a new 32 MiB read with the
original before booting stock. A mismatch requires investigation. Never
substitute a wholesale write of the original dump.
