# Siemens web-tools Flasher for @BOARD@

This experimental firmware package requires a matching original **64 MiB stock
backup from the same phone**. Keep the backup and any generated buffers private.
Only emulator testing has been performed. A failed or interrupted write may
prevent startup. Confirm independent cable recovery before installing.

A build with embedded audio carries the verified DSP, routing and MIDI
resources inside the firmware. It needs only the two firmware buffers.
A build without a configured donor also prepares a stock resource buffer
from the backup. In either case, use exactly the files listed by the tool.
The stock backup is required for identity, verification and restoration.

## Prepare the files

Extract this ZIP on a computer with Python 3.10 or newer. Compare two complete
reads of your stock phone. Stop if they differ. Keep an untouched copy elsewhere.
Run the following from the extracted directory, substituting your file paths.

```sh
sha256sum -c SHA256SUMS
python3 flasher.py --board @BOARD@ --base original.bin --image fw89-@BOARD@.img --out private
```

## Install

Only open files from the generated **private/install** directory in Flasher.
**Never write the .img, an emulator fullflash or a backup as one buffer.**
Follow the numerical order and check every field against private/README.txt
after opening each file. From Address is the hexadecimal raw flash offset.
Use From Offset is zero. Size is the entire selected file. Keep power stable.
Verify each range by reading it back before moving on, and do not boot between
writes. Stop on any failed comparison or protection error.

Save a complete readback before the first boot and verify it.

```sh
python3 flasher.py --board @BOARD@ --base original.bin --image fw89-@BOARD@.img --verify before-boot.bin
```

The install buffers leave the bootcore, EEPROM and data area untouched.
Running FW89 can change user files. Inspect the mount log before using the
phone. If a disk cannot mount, retain the backup and investigate.

## Restore

Only use the matching **private/restore** files from this installation. Check
the generated instructions, read back each range and verify the full result
before starting stock. Restoring the OS alone does not undo later filesystem
changes. Recover newer files first. If other regions have changed unexpectedly,
stop and investigate before booting.
