# S66 application image in the emulator

Build on the SGOLD branch from a normal FW89 development checkout. Use
the Cingular control identified in [the flash notes](../hw/sgold-flash.md).
Set `FW89_FULLFLASH_S66` to the untouched control. The packager creates new
files only. Keep these private, including screenshots of the phone's data.

```sh
python3 tools/fw89.py build --board sgold-132x176
image=build/sgold-132x176/fw89-sgold-132x176.img
mkdir -p tmp
python3 tools/sgold/full.py --board s66 --base "$FW89_FULLFLASH_S66" \
    --image "$image" --out tmp/s66-full.bin
python3 tools/sgold/full.py --board s66 --base "$FW89_FULLFLASH_S66" \
    --image "$image" --out tmp/s66-full.bin --restore tmp/s66-restored.bin
cmp "$FW89_FULLFLASH_S66" tmp/s66-restored.bin
python3 tools/emu/emu.py start s66-full --device siemens-s66 \
    --flash tmp/s66-full.bin --serial --sim none
python3 tools/emu/emu.py shot s66-full tmp/s66.png
python3 tools/emu/emu.py stop s66-full
```

The flat payload includes a hole over the stock volume table and data.
Only the two windows in the packager are valid overlays. Never install
this payload on a phone. The flash writer audit runs after the ELF link.
The family diagnostic remains available as `--board s66`, including its
cable package with `--ram`. This new application target accepts only a
release flash build for S66.

## Integration

The entry at A0080100 calls the body beginning at A0840000. The board
strap array lives in flash because the relocated libc memcpy routine
cannot be called before SDRAM is up. The regular NuttX and LVGL ports run
the compact 132×176 UI, service bus, mediad, javad and the application
registry. RGB565 transfers finish synchronously. The ARGB path converts
one scanline at a time. The watchdog thread renews the PMIC lease
independently of charger setup. CPU sampling accounts for waits at the
fixed 104 MHz clock. The boot logs show 8 MiB of SDRAM, the FIQ test and
100 ticks in 100–101 GPTU0 interrupts.

Writes to /data, /config, /cache and /tmp only last until the emulator
stops. See [S66 storage](../hw/sgold-ffs.md) for the read-only stock
mounts. Java uses the software interpreter. Unqualified services include
the power policy, charger, restart, clock scaling, SD card, radio and DSP
audio. There is no trusted RTC, so TLS cannot validate certificate dates.
The battery icon has no valid measurement. A service starting by itself
does not establish app or peripheral compatibility.
