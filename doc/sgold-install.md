# Installing FW89 on an SGOLD phone

One set of files for every SGOLD phone FW89 knows (S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72, SL65, C75, ME75, CF75,
CX75, M75, SK65). They hold nothing of a phone's own, so nobody has to make them from a backup.
**An installed FW89 has run on the owner's S66 only.** On the other phones it is tested in the emulator.

## The files

`tools/kit.py --flasher-only --image sgold` writes them to `flasher/sgold-132x176/`; by hand:

```sh
python3 tools/sgold/universal.py --image build/sgold-132x176/fw89-sgold-132x176.img \
    --apps apps.bin --apps-b apps-b.bin --out DIR
```

| Order | File | From Address | When | Phones |
|---|---|---|---|---|
| 1 | `FW89-<rev>_SGOLD_Firmware_From_0084.bin` | 0x00840000 | every version | all |
| 2 | `FW89-<rev>_SGOLD_Apps-only_S66-…-SL65_From_0100.bin` | 0x01000000 | every version | **only** those in its name: S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72, SL65 |
| 2 | `FW89-<rev>_SGOLD_Agave-FFmpeg-only_C75-…-SK65_From_00E0.bin` | 0x00E00000 | every version | **only** those in its name: C75, ME75, CF75, CX75, M75, SK65 |
| 3 | `FW89_SGOLD_Start-1_From_0008.bin` | 0x00080000 | once per phone, at the first install | all |

Each phone gets one of the two files numbered 2. The apps file holds Music, Java, Video and the other apps. On the other phones
(C75, ME75, CF75, CX75, M75, SK65) this place holds the user's files: **never write the apps file there.** Their own file
has Agave and FFmpeg (MP4, Xvid and more), which the phone has no memory to install itself. It covers only
program code of their stocks, no user files or calibration, and erases apps FW89 has put there. **On a phone of the first group it would erase calibration data: never
write it there.** They get the other apps from `…_SGOLD_Apps.pkg89` and `…_SGOLD_Java.pkg89`, opened in Files. **Copy these to the phone while it still runs the stock:**
FW89's own USB drive, memory card and, where the phone has it, Bluetooth should bring them in later too, but on these phones
they have only run in the emulator.

The Start is the small piece the phone starts FW89 with ([sgold-start.md](sgold-start.md)). It has a number instead of a
version because it is the same in every build. At the first install it goes last: until then the phone has the stock's own
start, with which a cable still gets in.

**An FW89 with files named `1-body` and `3-start` has no Start yet:** write the Start once with the next firmware, both before
switching on, or install the `.upd89`. The new firmware alone doesn't start there.

## Steps

1. Charge the battery fully.
2. Read the whole flash with the web flasher (32 MiB, 64 MiB on the SK65), twice, and compare the two files. Keep the backup:
   it is the only way back to the stock, and it holds this phone's calibration.
3. Optional: `python3 tools/sgold/universal.py --check BACKUP` says whether the files can go on this phone. Of 109 dumps it
   refuses two CX65 with an enlarged file system (their files lie where FW89 goes) and an SK65 with an altered table.
4. Write the files in their order. **Open File** takes the address from the name; check it. Leave *Use From Offset* at 0 and
   write the whole file. Read each range back and compare it. Don't switch the phone on in between.
5. Switch the phone on. FW89 finds the stock's files and settings where they are. What happens at the first start and
   **Erase drives** are in [s66-flasher.md](s66-flasher.md#what-happens-on-startup).

Never write the `.img` or an emulator's flash: they have a hole over the phone's calibration.

## A new version

Easiest is `FW89-<rev>_SGOLD.upd89`, opened in Files on the phone ([updates.md](updates.md#sgold)). By cable write the new
**Firmware** file and the apps file of the same build that has the phone in its name. The Start stays.

This is safe to repeat: if the write is cut off, the Start sees that the firmware isn't whole and switches the phone off
instead of running it. Then **the phone seems dead**: the power key does nothing visible. Connect the cable and write the
Firmware file again; the way in doesn't depend on the firmware.

If the notice "New Start needed" appears after an update, write the `Start` file of that build once.

## The first charge

Charging follows each phone's own stock code but has only run in the emulator. Stay with the phone for the whole first charge:

1. Start with the battery at about half, note the percentage and the time, and plug in the original charger.
2. Feel the battery now and then. Warm is normal. **If it gets hot or swells, unplug the charger and take the battery out.**
3. The charge ends by itself with "Charged", after three hours at the latest. Note the time and the percentage.
4. Send the logs of that day (the folder `fw89var/logs` on the phone, over USB or Bluetooth) with the phone's model.

`power: adc offset N codes` in the log is the phone's measuring error. With a warning there (N beyond ±30), don't charge under FW89 until
the log has been looked at. Without an offset, a temperature or the phone's calibration FW89 doesn't charge at all.

## Back to the stock

As long as the drives weren't erased, write these ranges of the backup, the one at 0x00080000 last, and read them back:

| From Address | Size | Phones |
|---|---|---|
| 0x00840000 | 0x005C0000 | all |
| 0x01000000 | 0x00800000 | those of the apps file |
| 0x000A0000 | 0x00160000 | C75, ME75, CF75, CX75, M75, SK65 |
| 0x00220000 | 0x005E0000 | C75, ME75, CF75, CX75, M75, SK65 |
| 0x00E00000 | 0x00400000 | C75, ME75, CF75, CX75, M75, SK65 |
| 0x00080000 | 0x00020000 | all |

After **Erase drives** the stock's volumes are gone too: [s66-flasher.md](s66-flasher.md#return-to-stock) has the way back
for the S66.
