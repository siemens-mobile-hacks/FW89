# USB: the phone as a disk

How FW89 uses the phone's USB port: when it takes the connector from the serial port, which disks a
PC sees, how the phone's own file system is shown as FAT, and what the log says. Hardware facts, the
stock's sequence and the traces are in [hw/usb.md](hw/usb.md). The serial side of the same connector
is in [obex.md](obex.md). The rule in force is [D145](decisions.md).

USB runs on installed images only. RAM boots don't start the worker.

| Phone | Status |
|---|---|
| S75 | works on the owner's phone (build 00c272d3) |
| E71 | works on one phone (hwid 413, build b65c2d6a) |
| EL71, S68, C81 | emulator only |
| the SGOLD phones | emulator only (S66), the stocks' own order on all 16 ([hw/usb.md](hw/usb.md#sgold-phones)) |

## Code

| Part | Source |
|---|---|
| Cable detection, session, handing the disks over | `services/storaged/src/usb_worker.c` |
| SCSI commands | `services/storaged/src/msc.c` |
| The FAT view of an internal volume | `services/storaged/src/usb_files.c` |
| The PC's snapshot while the phone writes | `os/nuttx/boards/pmb887x/src/fw89_usb_snapshot.c`, called by NuttX patch 0016 |
| USB device transport shared by ADB, storage and the controller | `lib/usb/include/usb/device.h` |
| Controller, serial switch, line samples | `hal/src/usb/usb.c` |
| PMIC supply bits | `hal/src/pmic/pmic.c`, `hal/src/i2c/sgold_light.c` on the SGOLD phones |
| Connector inputs | `platform/accessory/accessory.c`, `accessory_sgold.c` on the SGOLD phones |
| The screen and its actions | `apps/usb/usb.c`, [ui/README.md](ui/README.md#usb-drive) |
| Ending the serial session | `services/obexd/src/obexd.c` (`obexd_serial_detached()`) |

The worker is a kernel thread of priority 80, below the UI and powerd: building a view reads
thousands of folder entries, and at powerd's priority it froze the screen.

## Taking the connector

USB and the serial port share the connector's pins through a switch
([hw/usb.md](hw/usb.md#s75-attach-path)).

1. The worker starts looking when powerd reports USB power.
2. It waits for the inputs of a USB cable and no received serial data for 200 ms in a row, or a
   second while a PC's OBEX session is open. The check
   goes on as long as there is power, so a cable swap without a new charger event still starts USB,
   and a powered serial adapter keeps the serial port.
   - On connectors where RX follows TX, a USB plug can feed the phone's own log and
     terminal echo back into the UART. If reads keep interrupting detection, the worker
     pauses console output and idle line editing echo for at most 750 ms per attempt.
     File logging and AT/OBEX replies continue. Any received data still restarts the quiet
     interval. Disconnect, confirmation or timeout releases only the worker's pause.
   - **S75 and the SGOLD phones:** RX, CTS, RTS and DCD all low, the stocks' code 77. After 2 s of other
     levels the log has them (`usb: a PC's power, lines=…: no USB cable`), and the wait goes on.
   - **EL71, E71, S68 and C81:** CTS, RTS and DCD low and RX following TX, the stock's code 0x5D. A serial
     cable reads the same while TX is high, so once the line is quiet the worker holds TX low for
     10 ms, as the stock does ([hw/accessory.md](hw/accessory.md) fact 12). RX low is a USB cable. RX
     high is a serial one: it keeps the port, sees one break, and isn't asked again until it is
     pulled.
   - Lines that fit no cable at all start USB after 2 s, and the log has them. The stock wouldn't; the
     codes haven't been checked on real phones, and a PC's power is there.
3. It ends the OBEX/AT session: the reader drops partial input and goes back to the startup baud
   rate.
4. It isolates the serial switch, enables the PHY and the controller, prepares endpoint zero and only
   then asks for the pull-up, the stock's order on every phone
   ([hw/usb.md](hw/usb.md#connector-order)). The S75 and the SGOLD phones also release the console pins
   before, and DCD goes low, then high, as the stock's cable driver has it. The other accessory pins stay inputs,
   because a cable may ground them.
5. It waits for the host to choose a configuration. **Until then the phone keeps its disks**, so a
   charger doesn't take them away.

If the bus stays silent at address zero for 3 s, the EL71, E71, S68 and C81 try once more. The S75 and the
SGOLD phones keep the pull-up on until the cable goes, as their stocks do. A configured session survives host
resets. It ends when the cable is pulled, or 1 s after the PC has ejected every disk or dropped the
configuration (Linux's *Safely remove*).

**A PC that goes to sleep** suspends the bus. The session, the disks and what the PC has written
stay, and the PC goes on where it was, also when it resets the port on waking. If it switches the
port's power off instead, that is a pulled cable: what it had sent is saved, and it finds the disks
anew.

**Serial number.** The PC sees 12 hexadecimal digits that are the same at every connection and
differ between phones, so it knows two phones apart and the same one on another port
(`platform_usb_serial()`): the start of a SHA-256 over the phone's Bluetooth address and the chip's
unique ID. Neither these nor the IMEI, which isn't in it, can be got back from it. A phone without a
factory address has no serial number.

During the session the worker vetoes the SCCU sleep ([D86](decisions.md)). The USB clock is phase 4
of the PLL. On SGOLD2 phones it is shared with the card and the camera: phones other than the S75 switch
it to 48 MHz under the card lock, which limits the card to 12 MHz; the S75 keeps 96 MHz divided by
two. An SGOLD phone runs it for USB alone. Only the USB
bits of SUPPLY_ENABLE_2 change, so the SIM's supply isn't touched.

## The disks

A PC sees one removable disk for each mounted sieffs volume (data, and cache and config where present)
and then one for the card slot (phones with a slot; an empty slot reports no medium). Their numbers (SCSI
LUNs) follow the [order of the drives](ui/README.md#drives), so data is disk 0 and the card the last one;
Windows gives drive letters and Linux names in that order. Nothing in FW89 or its tools keeps a disk's
number. All are writable unless there is a logged reason.

**The card** is unmounted and handed over as raw sectors. `STORAGED_EVT_LEAVING` first tells everyone
to let go of it: mediad ends its scan and stops a song from the card where it is, playing or paused,
whoever opened it (the queue keeps its songs and the position), and the apps see no card. Pictures
closes its file as the USB screen comes in front, and opens it again when it returns. The viewer
closes its file and opens it again at the same place. A copy, move or deletion in Files and
an archive being read, made or extracted there keep the card until they end. mediad scans
again once the card is back. It is read-only for the PC if the card driver reports write protection,
if a file or folder on it is still open 3 s later (the log names it, the phone shows a message), or
if the pager runs code from it.

The phone takes the card back when the PC ejects it or drops the USB configuration (Linux's "Safely
remove", with the cable still in), on Disconnect or Sync now, and when the cable is pulled.

**An internal volume** is claimed: the PC works on a snapshot of its files, and the phone goes on
reading and writing them ([below](#the-phone-writes-too)). A busy claim is retried for half a second; an open writer or a read-only mount makes the disk
read-only. Each disk decides separately.

A disk returns to the phone on eject, or when the cable is pulled. Pulling it without ejecting saves
what the PC had already sent, but the PC may still hold unwritten data: eject first.

The system log's ring is written to `/data` just before the hand-over, after each eject and at the
end ([logs.md](logs.md)).

## Ending and synchronizing

- **Eject on the PC** is answered at once. The phone saves afterwards, with progress on its screen.
  While one disk is saved the others go on, except that a synchronize has to wait.
- **Disk sharing** turns the drives on or off independently of **ADB**. Both default to on.
  The phone remembers both switches across cable changes and restarts, including changes
  made during listing. The USB worker saves the pair together in `/data/fw89var/settings/usb`
  once the PC's disks have been released. Ejecting every disk pauses sharing only until
  the next connection. The screen stays in the
  switcher so either function can be turned back on. See [USB ADB](adb.md#usb).
- **Sync now** detaches, saves and attaches again: a FAT host has no other way to learn of changes.
- Mode changes and Sync now first wait until the PC has not written for 1.5 s. The phone can't know what
  the PC still holds in its own cache: eject there first.
- What a save lost is an error dialog on the phone, with the names of the files.
- A switch-off or restart ends the connection and waits up to three minutes for the save.

## The FAT16 view of a sieffs volume

A PC can't mount sieffs, and it never gets raw access to the internal flash. The worker builds a
sparse FAT16 image:

- FAT tables and folders are made up from the volume's folders; file sectors are read from the
  phone's files when the PC asks.
- The view is larger than the volume (1.25 times, at least 128,000 sectors), because clusters round
  up thousands of small files. The surplus clusters are marked bad, so the PC sees the volume's own
  free space, less 128 KiB for the folders, names and moves of a save. What the PC is told fits is saved,
  with the exceptions [below](#the-phone-writes-too).
- Every file has a long name and a counted short name (`~000001A`). Entries FAT can't represent and
  dangling ones are skipped, logged, and stay on the phone.
- The folders are written directly, not through FatFs, which searches a folder again for every new
  file. Sizes come from the directory read (`usb_volume_entry()`), not from a `stat()` per file.
- Building runs after the host has configured the device and once the phone has started. Meanwhile
  the disk answers "becoming ready"; Linux gives up on a disk that doesn't answer at all after about
  20 s.

- **A write-protected file** has the read-only mark ([storage.md](storage.md#behaviour-applications-see)).

**Writes** are kept in RAM (up to 4096 sectors, 2 MiB). Larger transfers spill to the same volume,
each run of sectors into its own `.fw89-N.t`. On synchronize, eject or unplug the worker checks the
cluster chains, stages the changed files, then applies renames and deletions:

- A new file that fills one temporary file is trimmed and renamed, so it needs no room twice.
- A write the volume refuses costs only the files it belongs to: they stay as they were, the others
  are saved. A synchronize reports the error to the PC, a save after an eject shows it on the phone.
  The same goes for a file whose size doesn't fit its clusters, as while the PC is still writing it,
  and for a file or folder the volume can't take: a name over 126 UTF-16 units, a path over 511 bytes,
  folders more than 32 deep. Nothing is saved if such a file holds data of one the PC renamed or
  deleted, or if two files share clusters.
- If the refused write was to a folder, the part of it from there on can't be read. What the volume
  has in that folder stays, and so does a file the PC moved and that no other folder has, as it may be
  in there. All other files are saved, and the error is reported in the same way. Once the PC writes
  the folder again, the next save takes it as it is.
- A folder can take the name of a file, and a file that of a folder, in one save. What the phone put
  into that folder meanwhile stays, in `name (phone)`.
- What the PC deletes frees room only at the next synchronize or eject. If a deletion fails, the
  save can retry it while the disk is connected. A folder with only hidden or unlisted files can
  stay on the phone.
- Replacing several files isn't atomic, but each file has its old or its new contents after a power
  cut. While one is replaced its old contents are `/.fw89-N.b`, and `/.fw89-put.o` says whose they
  are. The next connection finishes the replacement, or takes it back if the new file is gone, and
  deletes the other temporary files. A backup that nothing tells the owner of becomes `USB backup N`
  in the volume's root.
- Reformatting these disks from the PC isn't supported.

## The phone writes too

A FAT host assumes that nobody else changes the disk, so the PC sees the files as they were listed
until it connects again. What the phone does meanwhile goes to the flash at once, and the snapshot is
kept in its way:

| The phone | The PC's version |
|---|---|
| creates a file or folder | the PC doesn't see it |
| adds to the end of a file | stays, being the start of it |
| deletes, replaces or empties a file | moves to `/.fw89-N.o` |
| renames a file | is read under its new name |
| changes a file in place | is copied to `/.fw89-N.o` first; refused (EBUSY) over 64 KiB, which would lock the volume for too long |
| renames a folder the PC knows | refused (EBUSY) |

Deleting a file the phone has open for writing is refused too. The hidden files are not listed on the
phone. They go when the disk is back, so what the phone deletes frees room only then. After a power
cut they are deleted at the next connection. At most 512 files can differ at a time, then changes are
refused.

A save applies only what the PC changed, one file at a time under the volume's lock:

- **Changed on one side:** that side's version stays. A file the PC deleted and the phone changed
  stays, as does a folder with something new of the phone's in it.
- **Changed on both sides:** the PC's has the name, the phone's becomes `name (phone).ext`, and the
  phone says so. A file the phone has open for writing counts as changed.
- **`fw89var`, `System/SMS` and the volumes other than `/data`:** the phone's version wins, as two
  versions of a setting are of no use.

**Write-protected files.** The phone can't enforce the mark on a PC, and Linux replaces a marked file
without a word:

- The PC writes one anyway: both stay, as when both sides changed it, in every folder and on every
  volume. The PC's has the name and is protected too, the phone's becomes `name (phone).ext`, and the
  phone says so. What the PC wrote itself since it connected isn't kept a second time.
- The PC's user takes the mark off: the protection goes, and the PC may then change the file as any
  other. Only the listed directory entry counts, known by its short name: most programs save into a new
  file without the mark, which says nothing, so that one is protected again.
- The PC's user puts the mark on a file: it is protected on the phone.
- A file the PC renames keeps its protection. One the PC deletes is deleted; Windows and `rm` ask first.

Once a disk is back, `STORAGED_EVT_FILES` has mediad look for music again.

The phone's writes and the PC's share the free space, which the PC was told at the start. A save that
finds no room leaves out what doesn't fit, and the phone names the files as far as 56 bytes go
(`STORAGED_REQ_USB_UNSAVED`). Besides what the phone wrote meanwhile, a nearly full volume has no room for:

- several files of over 2 MiB in all that the PC writes at the same time, and a large file it changes
  in place: both need a second copy during the save;
- more than about 1,500 new files of a few hundred bytes that fill the volume completely: sieffs needs more
  for each than the clusters the PC counts.

## Speed

| What | Time | Where |
|---|---|---|
| First listing of all disks, 10,506 files on `/data` | about 32 s, 27 s of it `/data` | owner's S75, before the two changes below |
| The same with folders written directly | 10–12 s down to 4 s | emulator |
| 8,000 files in one folder, without a `stat()` per file | 21 s down to 1.3 s | emulator |
| Eject after writing 4.8 MB | 74 s | emulator, whose flash takes about 25 KB/s |

Two megabytes from RAM take longer to save than the 30 to 60 s a PC gives a command, which is why an
eject doesn't wait for the save.

## Log lines

| Line | Meaning |
|---|---|
| `usb: pull-up requested, waiting for host` | the PMIC bit was written and read back; not that the PC saw it |
| `usb: host configured N disks` | the PC chose a configuration |
| `usb: <label> <sectors> sectors rw\|ro` | a disk is ready |
| `usb: <root> read-only: claim <n>` | why a disk is read-only |
| `usb: <label> saved in <n> ms`, `sync failed in <n> ms` | a disk's changes written to the flash, or not |
| `usb: a serial cable with power, not taken` | the cable keeps the serial port |
| `usb: unknown cable, lines=<hex>` | the lines fit no cable; USB starts unless AC_RX stays high while AC_TX is low (then `a serial cable with power`); bits RX 1, CTS 2, RTS 4, DCD 8, TX 10 |
| `usb: suspended by the PC`, `in use again` | the PC went to sleep, or let the port rest, and is back |
| `usb: retry attach`, `retry failed` | no request from the PC within 3 s; one new attempt, not on the S75 |
| `usb: start failed (<n> disks)` | the controller didn't start; the phone keeps its disks |
| `usb: missing …`, `cannot represent …`, `cannot save …` | an entry skipped, a file not saved |
| `usb: detached` | the session is over, the phone has its disks |
| `usb: waiting`, `history`, `configured`, `idle`, `unconfigured detach`, `clock`, `serial` | attachment diagnosis, explained in [hw/usb.md](hw/usb.md#diagnosing-a-stalled-attachment) |

`usb: history` shows whether the line ever idled at J, was reset and saw a SETUP.

## Tests

`test/emu/usb_test.py --board <b>` checks enumeration, reads, writes, eject, reconnecting, the
read-only mark and the phone's writes during a connection. The host test `usb.both` runs the snapshot on
the sieffs driver with a volume in RAM: the PC and the phone change files at random, also during the
listing and the save, and nothing of either may be lost. It also has write-protected files that the PC changes in place,
replaces, renames, deletes and marks, and a power cut at each step of such a save. `hal.test_usb_bus_<board>` runs the driver on simulated
registers: the connector order, the second attempt, and the PC's sleep, which the emulator's host can't
do.
`--no-host` leaves out the PC, and `--uart-swap` changes between a powered serial and a USB cable and
checks OBEX afterwards. The emulator always shows an idle J, even with the pull-up suppressed, so it can't
reproduce an electrical failure to attach
([gap](emu-gaps/2026-12-21-s75-usb-attachment.md)). On the SGOLD phones
`usb-idle` (S66) and `usb-idle-<phone>` check on each one's own stock that USB is noticed and attached in the
stock's order.

To find out whether an S75 attaches at all without FW89's storage, run the RAM probe in
[tools/ramboot/s75-usb](../tools/ramboot/s75-usb/README.md).

## Open

- A network card beside the disks, to go online through the PC, is planned:
  [roadmap.md](roadmap.md#internet-over-the-usb-cable).
- The owner's S75 enumerated with the first build that drives DCD. That DCD was the cause is likely,
  not proven, and what the pin does at the far end is unknown.
- The listing and eject times of the current code haven't been measured on a phone.
- PC writes, a safe eject and serial OBEX afterwards aren't recorded separately for the owner's S75;
  the report is that USB works.

## To test on a phone

The connector order, the cable check, the PC's sleep and the serial number are the stock's or follow it,
but none of them has run on a phone. On an EL71 or E71, which had another order before:

1. Plug the USB cable into a PC, with the phone on and once more from switched off: the disks appear
   as fast as before. `usb: configured ms=` in `dmesg.log` gives the time, and there should be no
   `usb: retry attach`, `unknown cable` or `a serial cable with power`.
2. Copy a file each way, eject, pull the cable. Do it twice, and once pull without ejecting.
3. With a disk open on the PC, put the PC to sleep for a minute and wake it. The disks are still there
   (or come back by themselves), a file copied before the sleep is whole, and one more can be copied.
   The log has `usb: suspended by the PC` and `in use again`, or a detach and a new connection.
4. With a serial data cable that also charges, if there is one: the console and OBEX go on working,
   and the log says `a serial cable with power, not taken`. Then swap it for the USB cable.
5. On the PC the serial number (Linux: `lsusb -v -d 1209:0001`, `iSerial`) is the same after a
   restart of the phone, and another phone has another one.

On the S75 repeat 1 to 3: its order is unchanged, the sleep and the serial number are new.

With Windows, macOS and Linux, on `/data`: protect a file (its attribute read-only, set on the PC, then
eject and connect again). It must show as read-only. Clear the mark and eject: the phone must let it be
changed. Save over a protected file from an editor that doesn't mind the mark (on Linux, `mv` a new file
over it): both versions must be there and the phone must say "Two versions".
