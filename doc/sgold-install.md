# Installing FW89 on an SGOLD phone

One set of files for every SGOLD phone FW89 knows (S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72, SL65, C75, ME75, CF75,
CX75, M75, SK65). They hold nothing of a phone's own, so nobody has to make them from a backup.
**An installed FW89 has run on the owner's S66 only.** On the other phones it is tested in the emulator.

## The files

`tools/kit.py --board s66` writes them to `flasher/sgold-132x176/`; by hand:

```sh
python3 tools/sgold/universal.py --image build/sgold-132x176/fw89-sgold-132x176.img --apps apps.bin --out DIR
```

| Order | File | From Address | Phones |
|---|---|---|---|
| 1 | `…_SGOLD_1-body_From_0084.bin` | 0x00840000 | all |
| 2 | `…_SGOLD_2-apps-only-S66-…-SL65_From_0100.bin` | 0x01000000 | **only** those in its name: S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72, SL65 |
| 3 | `…_SGOLD_3-start_From_0008.bin` | 0x00080000 | all |

The start block goes last: until then the phone still has its old start. File 2 holds Music, Java, Video and the other apps
and ends with the crash log's blank sector. On the other phones (C75, ME75, CF75, CX75, M75, SK65) this place holds the
user's files: **never write file 2 there.** They get the apps from `…_SGOLD_Apps.pkg89`, opened in Files.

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

## The first charge

Charging follows each phone's own stock code but has only run in the emulator. Stay with the phone for the whole first charge:

1. Start with the battery at about half, note the percentage and the time, and plug in the original charger.
2. Feel the battery now and then. Warm is normal. **If it gets hot or swells, unplug the charger and take the battery out.**
3. The charge ends by itself with "Charged", after three hours at the latest. Note the time and the percentage.
4. Send the logs of that day (the folder `fw89var/logs` on the phone, over USB or Bluetooth) with the phone's model.

`power: adc offset N codes` in the log is the phone's measuring error. With a warning there (N beyond ±30), don't charge under FW89 until
the log has been looked at. Without an offset, a temperature or the phone's calibration FW89 doesn't charge at all.

## Back to the stock

As long as the drives weren't erased, write these ranges of the backup, the start block last, and read them back:

| From Address | Size | Phones |
|---|---|---|
| 0x00840000 | 0x005C0000 | all |
| 0x01000000 | 0x00800000 | those of file 2 |
| 0x000A0000 | 0x00160000 | C75, ME75, CF75, CX75, M75, SK65 |
| 0x00220000 | 0x005E0000 | C75, ME75, CF75, CX75, M75, SK65 |
| 0x00080000 | 0x00020000 | all |

After **Erase drives** the stock's volumes are gone too: [s66-flasher.md](s66-flasher.md#return-to-stock) has the way back
for the S66.
