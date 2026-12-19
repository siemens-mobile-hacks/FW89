# SGOLD2 flash installs

A release build produces a single install file per phone with verified
embedded audio. Set `FW89_FULLFLASH_<PHONE>` to that model's original
64 MiB backup before building. A separate `FW89_AUDIO_<PHONE>` donor
can supply the same model's audio. Keep backups and firmware with
embedded resources private.

| Model | Release command | Install file |
| --- | --- | --- |
| EL71 | `python3 tools/fw89.py build --board el71` | `build/el71/FW89_EL71_From_0008.bin` |
| E71 | `python3 tools/fw89.py build --board e71` | `build/e71/FW89_E71_From_0008.bin` |
| S75 | `python3 tools/fw89.py build --board s75` | `build/s75/FW89_S75_From_0008.bin` |
| S68 | `python3 tools/fw89.py build --board s68` | `build/s68/FW89_S68_From_0008.bin` |

The file starts at raw flash offset `0x00080000` (CPU address
`0xA0080000`). It contains the startup block and body in address
order. Only the final erase block is padded with erased bytes. Its
length depends on the build and the phone's erase geometry. A phone
without a verified embedded resource index gets no standalone binary.
The emulator's full flash and the legacy `flash --install-out` range
serve different purposes and are much larger.

### The apps area file (D111)

Installed packages run from the apps area: `0x800000`–`0xF80000` and
`0x1000000`–`0x1800000` (raw offsets). The install file above stops
below it. On the EL71 and E71 the image may still be larger than
7.5 MiB until FFmpeg becomes a package; there the apps area starts
at the erase block after the image's end, and the build prints how
far over 7.5 MiB the image is. The S75 and S68 image must fit.

The apps area comes as one file per contiguous run, erased, each
covering apps area only: the stock region (`0xF80000`, the phones'
audio scripts) and the crash log (`0xFC0000`) between the runs are
never written, so the crash log survives for the stock firmware. Make
them with
`python3 tools/fw89.py flash --board el71 --also e71=E71.bin --apps-out 'Apps{n}_From_{from}.bin'`;
the log names each file's range. `tools/kit.py` writes them as
`FW89-<rev>_<PHONES>_Apps<n>_From_<addr>.bin` beside the core file. Write the core
file first, then each apps file at the address in its name, and read
them back. The files are always written together.

Before writing, compare two complete reads and keep an untouched
original backup from that handset. Check independent cable recovery
and stable power. An interrupted write can prevent boot or recovery.
Every flash image carries FW89's boot service hook, so the phone's
preloader stays reachable over the cable with FW89 installed
([UART boot](hw/uart-boot.md) fact 31). See that page for the limits
of recovery testing.

Use the matching model's entire file with file offset zero. Verify
the start and length in the flasher before writing. Let it complete.
Read back the range and compare it to the binary before booting.
For a full readback, all bytes outside that range should still match
the pre-install backup. Once booted, the firmware may change files.

S66 uses the [separate S66 installer](s66-flasher.md).
