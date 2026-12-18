# S66 application images

## RAM boot on the S66

Use the S66 cable loader with the release application target. This runs
the normal FW89 service bus, NuttX UI and app registry at 104 MHz by default
on HWID 333 with 8 MiB SDRAM. No stock dump is needed to build the payload.
The emulator test uses a disposable copy of the Cingular control below.

```sh
python3 tools/fw89.py build --board sgold-132x176 --ram
python3 test/emu/sgold_full.py --board s66 --ram --no-build --name s66-app-ram
```

The cable payload is `build/sgold-132x176-ram/fw89-s66.bin`. In the hardware
kit it is `s66/fw89-s66.bin`, started with `./s66.sh fw89` at 921600 baud.
Music, Files, Java and Settings share RAM with phoneME. Music replaces
Terminal and indexes `/stock/Sounds`. The S66 DSP accepts a fixed 16 kHz
mono stream. The 8 MiB build keeps MP3, WAV, AAC and AMR. It omits Vorbis
and FLAC to leave room for Java. The compressed input cache holds eight
8 KiB blocks and the PCM ring holds 8192 stereo frames before mixing to
mono. The Java minimum heap and native reserve are unchanged. The high
water mark of the LVGL pool is printed on shutdown.

Files includes the image viewer and Documents. Browser, Video, powerd,
SD paging, charging, radio and the flash writer are absent. The backlight
sequence requires the S66 identity and PMIC checks. Temporary files and
settings are lost on power-off. Matching stock partitions are mounted
read-only.

Settings → Processor selects 208, 104, 52 or 26 MHz, without a warning
(208 MHz is above the PMB8875's 125 MHz rating; see the evidence below). The [cable transition](../hw/sgold-s66-clocks.md) uses
104 MHz on supported layouts. If the original bus setup must remain in
place the CPU stays at 26 MHz and higher rates are unavailable. The
[208 MHz evidence](../hw/sgold-208-evidence.md) describes the limits
of emulator and C75 results.

A short End press returns Home. Hold End for a second to open Switch off.
The right softkey cancels. Center requests power-off after stopping
playback, restoring backlight controls and syncing the RAM filesystems.
If shutdown fails, disconnect the cable and remove the battery.

## Flash layout for emulator copies only

Build on the SGOLD branch from a normal FW89 development checkout. Use
the Cingular control identified in [the flash notes](../hw/sgold-flash.md).
Set `FW89_FULLFLASH_S66` to the untouched control. The packager creates new
files only. Keep these private, including screenshots of the phone's data.

```sh
python3 tools/fw89.py build --board sgold-132x176
image=build/sgold-132x176/fw89-sgold-132x176.img
mkdir -p tmp
python3 tools/fw89.py flash --board s66 --out tmp/s66-full.bin
python3 tools/sgold/full.py --board s66 --base "$FW89_FULLFLASH_S66" \
    --image "$image" --out tmp/s66-full.bin --restore tmp/s66-restored.bin
cmp "$FW89_FULLFLASH_S66" tmp/s66-restored.bin
python3 tools/emu/emu.py start s66-full --device siemens-s66 \
    --flash tmp/s66-full.bin --rw --serial --sim none
python3 tools/emu/emu.py shot s66-full tmp/s66.png
python3 tools/emu/emu.py stop s66-full
```

The flat payload includes a hole over the stock volume table and data.
Only the two windows in the packager are valid overlays. Never install
this payload on a phone. The flash writer audit runs after the ELF link.
The family diagnostic remains available as `--board s66`, including its
cable package with `--ram`. Both application targets use release builds for S66.

## Integration

The entry at A0080100 calls the body beginning at A0840000. `.ramfunc`
and `.data` load from the start-up window after the entry, so the body
keeps to its window below A0E00000 (D125). The board
strap array lives in flash because the relocated libc memcpy routine
cannot be called before SDRAM is up. The regular NuttX and LVGL ports run
the compact 132×176 UI, service bus, audiod, mediad, javad and the application
registry. RGB565 transfers finish synchronously. The ARGB path converts
one scanline at a time. The watchdog thread renews the PMIC lease
independently of charger setup. CPU sampling accounts for waits at the
fixed 104 MHz clock. The boot logs show 8 MiB of SDRAM, the FIQ test and
100 ticks in 100–101 GPTU0 interrupts.

The emulator application mounts stock FFS, FFS_B and FFS_C at
`/data`, `/cache` and `/config`. Only `/tmp` stays in RAM.
With `--rw`, emu.py keeps changes in its run directory's `flash.bin`.
See [post-run checks](../hw/sgold-flash.md) for verifying and restoring
that copy. Keep the untouched stock fullflash separately.
Java uses the software interpreter. Unqualified services include
the power policy, charger, restart, clock scaling, SD card and radio.
There is no trusted RTC, so TLS cannot validate certificate dates.
The [read-only battery monitor](../hw/sgold-s66-power.md) publishes the
calibrated voltage and percentage. The Cingular emulator reports 3604 mV
and 5%. Files can open audio files on Phone. The player decodes on the
ARM, mixes stereo before resampling to 16 kHz and feeds the
[mono speaker transport](../hw/sgold-s66-dsp.md). Volume is digital
with the fixed stock analog route. Headset detection and output, MIDI,
voice routing and simultaneous streams remain unqualified.

## Creating one internal drive

Only the installed S66 application offers this operation. A working
stock layout boots directly into FW89. With no recognizable volumes or
a damaged set, the startup screen offers **Create** or **Off** before
opening Java, media services or OBEX. An I/O failure blocks formatting.
In a running installation use **Settings → Storage → Erase drives**.
This is independent of resetting preferences.

Back up the entire original flash first. The warning requires a fresh
**#** press. Center cannot confirm erasure. The right softkey cancels
in Settings or switches off during first boot. After confirmation,
leave power connected until the result appears. Switch off and start
again. If the drives were busy, close any active users before retrying.
A failed erase may leave data missing. Keep the original backup.

A successful erase permanently replaces all internal drives with
one blank FW89 drive using all 201 permitted sectors. Only `/data`
persists. Returning to stock requires [full restoration](../s66-flasher.md).
Verify a formatted emulator copy using `--verify --after-run --pooled`.

## Repeatable acceptance on the Cingular control

```sh
CHECK_BOARDS=s66 CHECK_TESTS="sgold-full sgold-audio sgold-storage sgold-format" scripts/check.sh emu
```

The audio test builds a private SieFFS test volume in a temporary
directory. It substitutes only the two extents of FFS on a disposable
copy and opens four generated three-second tracks from Files. It checks
both stereo channels separately, playback duration from the guest PMIC
trace, frequency and concentration of each tone in the captured WAV,
amplifier mute after each track and unchanged non-filesystem regions. The test
needs FFmpeg with libmp3lame, a C compiler and NumPy.

The application test takes a stock control, packages it, verifies the
restored file against that control and compares every byte outside the
stock filesystem blocks with the expected package after the run. It
checks the six app entry screens and return home. Files opens Phone
directly. In the RAM test it instead copies a wallpaper from the
read-only Phone drive to RAM. The viewer toggles fullscreen with #.
Documents creates a ZIP on the writable drive, opens it again and
extracts it. The image after extraction matches the original pixels
below the status bar. Only hashes are stored in the test.

Java discovers seven bundled suites in `/data/Java/jam` or
`/stock/Java/jam` on RAM boot. OceanBattle reached
its interactive menu and player selection from both Files and Java. Its
MIDI request remains unsupported by the S66 output. In a separate check,
CocktailManager exited with status 0 after 930 ms without an interactive
screen. Do not infer general MIDlet compatibility from the launcher or
the OceanBattle test.

A 51.5 s guest run on SieFFS 249de53 had a maximum PM_WADOG gap of
1.010 s. The shutdown test requires sync and the stock D1094xx power-off
request. [The emulator keeps running](../emu-gaps/2026-12-06-pmic-d1094xx.md)
after the same write by stock firmware. Restart remains unqualified.
[The card connection](../hw/sgold-s66-card.md) is through the Epson
controller, with [no emulated attachment](../emu-gaps/2026-12-13-s66-mmc.md).
