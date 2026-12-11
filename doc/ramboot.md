# RAM boot

FW89 runs on a phone without being flashed: the bsp's `boot.sh` loads it over the serial cable
through the boot ROM and the bsp's preloader into SDRAM and starts it there (D38, task T7.5). The
image contains no code that can program or erase the flash (its only flash commands read the
dies' IDs, "The ID probe" below), so taking the battery out returns the phone to its stock
firmware exactly as it was. Every first hardware test runs this way.

## Building

```sh
python3 tools/fw89.py build --board s75 --ram --debug   # full FW89 with the debug console
python3 tools/fw89.py build --board s75 --ram           # release (no console commands)
python3 tools/fw89.py build --board s75 --config bare --ram   # the bare-metal first light
```

| Output | What |
|---|---|
| `build/<board>-ram-debug/fw89-<board>.bin` | full FW89, debug build (NuttX config `fw89-ram-debug`) |
| `build/<board>-ram/fw89-<board>.bin` | full FW89, release build (`fw89-ram`) |
| `build/<board>-ram/fw89-bare.bin` | `os/bare`'s first light: banner, SDRAM test above the image, 1 s heartbeats; after 20 it stops serving the PMIC watchdog ("Ending a session") |

The `.bin` is the payload for `boot.sh`: an ARM branch at 0x00, the bsp's `PMB8876` header at 0x04
(load and start address 0xB0000000, board `siemens-<board>`), FW89's header fields at 0x40 with
flags bit 2 (RAM-boot image), and the code from 0x100 (`tools/ramboot/mkram.py`). `boot.sh` needs
no address options. Sizes at the time of writing (2026-12-11, debug): EL71 4.62 MB, S75 4.00 MB,
S68 3.99 MB; bare 4.8 KB.

## What is different from a flash image

| | Flash image | RAM-boot image |
|---|---|---|
| Linked at | 0xA0080000 (XIP), RAM at 0xA8000000 | everything at 0xA8000000; loaded at 0xB0000000 and moved there by head.S |
| Start | stock bootcore | boot ROM, bsp preloader (SDRAM set up, 26 MHz, [hw/uart-boot.md](hw/uart-boot.md)) |
| SDRAM | FW89 programs it | preloader's settings kept; window moved 0xB0000000 → 0xA8000000 from SRAM |
| Clock switch to 104 MHz, then 208 MHz | from SRAM | from SRAM with SDRAM in self-refresh, EBU_CON kept |
| Flash chip selects | burst mode, read configuration written | asynchronous stock timing, **write-protected** (BUSCON WRITE); the only flash commands are the read-only ID probe's ("The ID probe", below); on the EL71 and S68 CS2 is mapped at 0xA2000000 when the IDs show a 32 MiB die on CS0 and one on CS2, or, without an ID answer, when CS0's upper 32 MiB repeats the lower ([hw/board-s68.md](hw/board-s68.md) facts 80–82) |
| MMU | data region uncached read/write | **whole flash read-only** |
| PMIC watchdog | pin driven low then high | pin level kept, first toggle 1 s later ([hw/uart-boot.md](hw/uart-boot.md) fact 13) |
| Console | 115200 | the rate `boot.sh --speed` set, measured from USART0 before the clock switch |
| `/data` | sieffs, one `FFS_0` volume over the flash's data region (D68) | the phone's own FFS partitions where the stock firmware keeps them, `/data` (`FFS_0`), `/cache` (`FFS_1`), `/config` (`FFS_2`), read from the flash; an erase block that changes is copied into RAM and changed there, each copy taken from the heap when its block first changes, as long as the heap keeps `CONFIG_FW89_RAMBOOT_DATA_KEEP` (4 MiB) free, then from `CONFIG_FW89_RAMBOOT_DATA_RESERVE` (1 MiB set aside at mount; a write past those fails with `ENOMEM`), all gone at the next start (D68, "RAM for changes" below); a volume that can't be read mounts read-only, and a setting changed then holds until the next start (`lib/settings`, `-EROFS`) |
| `/rom` | FW89's MIDP 2.0 classes, read in place from the flash | the same, from SDRAM: nothing is copied to `/data` (D68) |
| DSP stream | from FW89's stock region | read in place from the stock firmware: the board overlay's `[dsp] stream` address first, else a search of the stock firmware's area for a stream with an accepted hash, so other firmware versions work too (the owner's S75 v47 has it at 0xA0CBE718, [hw/dsp-boot.md](hw/dsp-boot.md) fact 23) |
| Memory card | read/write | read/write, the same (D38 amended 2026-12-10; read-only before) |
| PMIC | every value FW89 needs | **only the stock's values** (below); CHARGE_CONTROL never written |
| Radio (GSM) | layer 1 and the Osmocom stack, receive and transmit | **on, receive only** (D38 amended 2026-12-10): the stack finds the network, reads its system information and the SIM, and camps without registering; nothing is transmitted (no RACH, no channel, no location update, no GPRS), the SIM is read-only, and calls are refused. `fw89 radio off` stops layer 1 ("SIM and radio", below) |
| SIM | read and written by the stack | **read-only**: only commands that read reach the card |
| Backlight, volume at start | level 5, step 10/12 | level 1 (PWM 0x08), step 2 |
| `fw89 rww` | yes | no (no flash writer) |
| Fonts | every range of `tools/fonts/fonts.toml`, CJK included, read in place from the flash | **no kana, kanji or Hangul** (the `flash_only` ranges; D66's owner amendment): such characters, in file names or tags, draw as missing glyphs; the CJK fallback fonts keep only the arrows the UI's strings use. About 1 MB less in SDRAM on the EL71 |
| Boot image | one copy of the snowflake (deflated RGB565 plus alpha), put on the theme's glow in the heap while the boot or shutdown screen is up | the same (D66's owner amendment): storing it once instead of once per theme took 216 KB off the EL71 debug payload and 62 KB off the S75's |
| Banner | `FW89 … os=nuttx` | `FW89 … os=nuttx ram-boot (flash read-only)` |

## The no-flash-write guarantee

Four independent layers; each alone stops a write:

1. **No code.** The NOR driver (`hal/src/cfi`), the flash map's reader and writer
   (`platform/flashmap`) and the flash-boot EBU routine (which sends the read-configuration
   command) aren't compiled into RAM-boot images (chip `Make.defs`, `os/bare/build.sh --ram`).
2. **Link-time check.** `tools/ramboot/check_flash_free.py` reads the linked ELF's symbols and fails
   the build if any of `hal_cfi_*`, `cfi_*`, `flashmap_*`, `hal_boot_ebu`, `flash_set_rcr`,
   `up_progmem*`, … is present, or if the RAM-boot markers (`hal_boot_ebu_ram`,
   `hal_pmic_wdt_take_over`) are missing. It disassembles the one routine that may send flash
   commands, `hal_boot_flash_id` (below), and fails unless every store in it is a `strh` of 0x98,
   0x90 or 0xFF set by the `mov` right before it, with no other store, call or branch out of it:
   a program, erase, lock or configuration command there fails the build like one anywhere else
   (`test/host/tools/test_ramboot.py` `FlashIdProbe`). `tools/fw89.py build --ram` and
   `os/bare/build.sh --ram` run it before making the payload.
3. **MMU.** NuttX maps the whole flash (0xA0000000, the board's flash size) read-only: a store
   faults before it reaches the bus.
4. **EBU.** Every flash chip select is programmed with BUSCON bit 31 (write protection); after
   the ID probe nothing maps CS4 (the stock's writable alias) or any other writable window onto
   the flash. The probe's windows (CS4, CS6) are writable only around its three commands and are
   cleared before boot goes on.

The emulator test checks the result: the emulated flash, opened read-write, is byte-identical
after each run, and the flash trace holds no command but the ID probe's.

### The ID probe

The one exception to "no flash command" (D38 amended 2026-12-10, owner: "Yes"). Once at boot,
in `hal_boot_ebu_ram()` from SRAM with IRQ and FIQ masked, before anything reads the flash (the
DSP stream search and the FFS mounts come much later), `hal/src/boot/flash_id.S` reads each die's
identification as the stock firmware does ([hw/nor-flash.md](hw/nor-flash.md) facts 22–26):

1. CS0 is disabled; CS4 maps CS0's die at 0xA0000000 (64 MiB, BUSCON 0x80520637, BUSAP
   0xFFFFFFFF); IRQ and FIQ are masked and BUSCON4's WRITE bit cleared.
2. 0x98 (CFI Query) at 0xA0000AAA; the query words 0x10–0x14 ("QRY", the command set) and 0x27
   (the size) read; 0xFF (Read Array) at 0xA0000000.
3. Only if "QRY" and command set 0x0001, 0x0003 or 0x0200: 0x90 (Read Identifier) at
   0xA0000000; the manufacturer and device words read; 0xFF at 0xA0000000.
4. WRITE set again, interrupts restored, CS4 cleared.
5. The same for CS2's die through CS6 at 0x90000000.

Then CS0 (and on the S75 CS2) get their write-protected asynchronous windows as before. On the
EL71 and S68 the CFI sizes decide CS2: CS0 64 MiB → one 64 MiB window; CS0 32 MiB and a 32 MiB
die on CS2 → CS0 32 MiB, CS2 at 0xA2000000; CS0 32 MiB and no answer on CS2 → CS0's 64 MiB
window; anything else, or no answer from CS0 → the read comparison of the two halves as before
(fallback). Two lines follow the banner:

```
flash: cs0 64 MiB by id (e59f00f8 50ee26e1 00000000)
flash id: cs0 0020:8819 cfi 0200 64 MiB, cs2 none
```

`by id`, `by reads` (fallback) or `by board` (the S75, fixed two chips); the words are the first
read sample at +0, at +32 MiB and on CS2 (0 when not read). Each die: manufacturer:device, CFI
command set and size, or `none` without a CFI answer. In the emulator: EL71 and S68 `cs0
0020:8819 cfi 0200 64 MiB, cs2 none`, S75 `cs0 0089:880d cfi 0001 32 MiB, cs2 0089:881c cfi 0001
32 MiB`; the emulator's chips answer both modes, and `test/emu/ramboot_test.py` checks the line
against them.

## PMIC allow-list

In RAM-boot images `hal/i2c` checks every write to the PMIC's address against
`hal/src/pmic/pmic_allow.c` and refuses anything else with `pmic: refused 0x<reg> = 0x<value> (not
a stock write)` and -EPERM. The list holds only registers FW89 writes, with values the stock
firmware writes on the same phone ([hw/pmic-stock-writes.md](hw/pmic-stock-writes.md), traces
S-S75 and S-EL71, and the earlier audio traces). `test/host/tools/test_ramboot.py` checks the
compiled list against that table for both boards; `test/emu/ramboot_test.py` checks every PMIC
write in its traces against it.

The list was traced on the Dialog part 0x85. It holds for the stock's PMIC types 2 and 3
(signatures 0x85 and 0x05, any revision), which take the same code paths
([hw/pmic.md](hw/pmic.md) facts 16-19); the owner's S75 has the ST part 0x25 (type 3). Before
the list, `hal/i2c` checks the identification read at start (`hal_pmic_id_allowed()`): for any
other part every PMIC write is refused with `pmic: refused 0x<reg> (PMIC id 0x<id>: no stock
values traced for it)`. Register reads are never refused.

| Register | Allowed values | Stock source |
|---|---|---|
| 0x03 IRQ_MASK_1 | 0A | boot, both |
| 0x04 IRQ_MASK_2 | 40 | boot, both |
| 0x06 SUPPLY_ENABLE_1 | 0D, 1D | boot (0D, then 1D with audio), switch-off 0D, both |
| 0x0A SUPPLY_MODE | 06 | boot, both |
| 0x08 RF_ENABLE | 01, 03 | the radio's start, all three phones (VRF1, then VRF1 and VRF2; pmic-stock-writes S-RF) |
| 0x0B RF_VOLTAGE | 12, 1A | the radio's start, all three phones (VRF1, then VRF2 too, at 2.85 V; VRF3 level 1) |
| 0x0C LIGHT_ENABLE | 07; EL71 also 05; S75 05 only while the W2182 holds the flash LED off | light init; backlight on |
| 0x12, 0x13 LIGHT_PWM1/2 | S75 00-28 and 40; EL71 00-40 | backlight fade and boot peak |
| 0x14 LIGHT_CONTROL | 3A; EL71 also 3E; S75 3E only while the W2182 holds the flash LED off | boost off; boost on (backlight) |
| 0x40, 0x41, 0x45, 0x51, 0x54 GAIN_0/1/3/6/9 | 39 | boot; S75 playback stop (40, 41) |
| 0x44 GAIN_2 | 79 | boot, both |
| 0x42 MONO_CONTROL | 00; S75 01, EL71 02 | playback stop / start |
| 0x43 STEREO_CONTROL | 00; EL71 also 22, 01 | playback stop; EL71 headset mono and stereo (dsp-audio-el71 facts 35, 49) |
| 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x56, 0x57 | 00 | boot, playback stop |
| 0x4F SWITCH_MUX_4 | 00, 03 | playback stop / start |
| 0x50 GAIN_4_5 (loudspeaker) | 39, B9; S75 87-A3 every second (steps 16-2); EL71 88-98 every second and 82-87 (steps 2-16) | boot, mute/stop, the volume sweeps |
| 0x52 DAC_CONTROL | 00, 72, 70 | playback stop / start; 70 stereo (dsp-audio-s75 fact 16, dsp-audio-el71 fact 49) |
| 0x53 GAIN_7_8 (headset) | 39, B9; EL71 also 91-AD every second | boot, stop; EL71 headset steps (fact 39) |
| 0x55 SWITCH_MUX_5 | 00; EL71 also 0C | stop; EL71 headset |
| 0x59 SAMPLE_RATE | 60, 70, 80 | 32 kHz family, 44.1 kHz, 48 kHz (dsp-audio-el71 fact 12, dsp-audio-s75 fact 16) |
| 0x5A STEREO_MODE | 03 | boot, playback start |
| 0x5B I2S_RX_CONTROL | 72 | playback start |
| 0x5C I2S_TX_CONTROL | S75 72 | S75 playback start |
| 0x0E POWER | EL71 14 | EL71 switch-off; the S75 never writes POWER |

Not allowed, on purpose: CHARGE_CONTROL (0x10; D38: RAM boot never touches charging, so
`power_charger_init()` skips its start-up bit-3 clear, and the fault-event clear would be refused
and logged); POWER on the S75 (its switch-off then ends as the stock's does, with the 112.5 ms
watchdog toggles, [hw/pmic.md](hw/pmic.md) fact 14); the S75 headset route (never traced, D11);
the S75's backlight-on values LIGHT_ENABLE 05 and LIGHT_CONTROL 3E unless
`hal_w2182_flash_held_off()` (D46). LIGHT_CONTROL's LED2 bit is EXTBOOST_EN, and the S75's boost
output VBOOST also feeds the camera flash LED, whose enable is the W2182's GPIO3
([hw/board-s75.md](hw/board-s75.md) facts 45–47). With them and the W2182 not set up the owner's
S75 lit the flash LED steadily (run 6, [hw/s75-hardware-run-1.md](hw/s75-hardware-run-1.md)).

**S75 display: the boost gate (D46).** Before the display starts, `hal_dif_init()` runs
`hal_w2182_hold_flash_off()` ([hw/w2182.md](hw/w2182.md), "Sequence"): the W2182 is powered, its
GPIO block set to the stock's values and GPIO3 (the flash LED's enable) read back as an output
driven low. Only then may the backlight boost start: `hal_light_display()` and the allow-list
above both ask `hal_w2182_flash_held_off()`. If the read-back fails (or the chip doesn't answer,
as in the emulator), the W2182 is powered down again, `w2182: flash LED not held off (…): powered
down, no backlight` and `dif: no display without the W2182` are logged and the display and UI
don't start (`fw89_main: ui -19`). With the flash LED held off the display and UI start and the
backlight comes on at level 1, but the W2182's own display set-up isn't reproduced yet, so the
screen probably stays white ([hw/w2182.md](hw/w2182.md) facts 18-23). The EL71 is unchanged.

**S75 sound: none in RAM boot.** The S75's I2S link from the SGOLD2 to the PMIC passes through
the W2182 too ([hw/board-s75.md](hw/board-s75.md) facts 29, 48, 49): tones and the player run and
the PMIC is set up with the stock's values, but the speaker stays silent until the W2182 set-up
exists.
FW89's audio supply write is the stock's whole value 0x1D in RAM-boot images, not the
read-modify-write of the flash image (which gives 0x3F after reset, a value the stock never
writes).

**Levels:** the backlight starts at level 1 (PWM 0x08) and its top level is the stock's 0x40; the
volume starts at step 2 (S75 0xA3, EL71 0x98): the DSP manager's default step and audiod's
default level (1 of 20, which maps to step 2). Its top step is the stock's maximum (0x87 and
0x82).

## Loading with boot.sh (S75 first, FT232R cable)

`boot.sh` sends the preloader at the boot ROM's 115200 baud, switches to `--speed` with SET_SPEED,
loads the payload in 4 KiB LZ4-compressed requests and starts it, then prints the phone's serial
output until a NUL byte or Ctrl-C. It doesn't send the keyboard to the phone. FW89 keeps the
console at the `--speed` rate.

**Speed: 115200 is the reliable path; faster rates need the host fix.** The owner's cable is an
FTDI **FT232R** (the PL2303 one was broken). On the owner's S75
([hw/s75-hardware-run-1.md](hw/s75-hardware-run-1.md); [hw/uart-boot.md](hw/uart-boot.md)
facts 14-18):

- **The race:** boot.sh's host library sends SET_SPEED, waits for `drain()` and switches its own
  rate at once. With the FT232R the end of the request was still leaving the adapter, the phone
  got a broken request, dropped it without an answer and stayed at 115200; every HELLO at the new
  rate then failed (`Timeout, preloader is not responding.` right after `CPU detected`). 921600
  failed once in one try, 460800 twice in three.
- **The fix:** a 20 ms pause after `drain()` in `Preloader89.setSpeed()` (@sie-js/serial). With it
  the owner's phone loaded at 460800 and 614400 without a failure. It is a local change in the
  owner's copy (/workspace/FW89-hw/bsp/node_modules), not in the bsp or this repo; the report for
  the bsp and @sie-js/serial is
  [emu-gaps/2026-12-06-bsp-set-speed-unrecoverable.md](emu-gaps/2026-12-06-bsp-set-speed-unrecoverable.md).
- **Measured with the FT232R:** 115200 (no switch: works without the fix); with the fix 460800,
  614400 and **921600** load and run (921600: about 30 s for the S75 debug payload; the owner's
  helper now defaults to it). **1228800 isn't usable:** the FT232R makes 1.2 MBd there (−2.3 %);
  the load completed but FW89's console was garbled.
- **Without the fix:** use 115200 (`./s75.sh fw89-slow` on the owner's PC; the S75 debug load
  takes about 2.5 min). 460800 then works about one time in three; after a timeout take the
  battery out and try again (the preloader stops serving the PMIC watchdog after a lost switch,
  and the phone switches itself off a few seconds later anyway).
- The bsp's default **1,625,000** (exact for the phone: 26 MHz / 16, BG 0, FDV 0) **can't be made
  by an FT232R**: it divides 3 MHz by n ≥ 2 in steps of 1/8 (plus the special 3 MHz and 2 MHz),
  so the nearest rates are 1.5 MBd (−7.7 %) and 2 MBd (+23 %). Always pass `--speed`
  ([emu-gaps/2026-12-06-bsp-default-speed-ft232r.md](emu-gaps/2026-12-06-bsp-default-speed-ft232r.md)).

**Load times** (`node tools/ramboot/loadtime.mjs PAYLOAD…`: the bytes on the wire after the host's
own LZ4, the preloader's bitwise CRC at 26 MHz per request and at GO, and 2 ms of USB turnaround
per request; an estimate, check it against the first real load):

| Payload | Size | On the wire | 115200 | 460800 | 921600 |
|---|---|---|---|---|---|
| S75 bare | 4.9 KB | 4.4 KB | 1 s | 1 s | <1 s |
| S75 release | 2.02 MB | 1.52 MB (75 %) | ~2 min 25 s | ~45 s | ~29 s |
| S75 debug | 2.11 MB | 1.59 MB (75 %) | ~2 min 30 s | ~47 s | ~30 s |
| EL71 release | 3.15 MB | 2.17 MB (69 %) | ~3 min 30 s | ~66 s | ~42 s |
| EL71 debug | 3.24 MB | 2.24 MB (69 %) | ~3 min 35 s | ~68 s | ~44 s |

About 11 s of the S75 debug load is the preloader's bitwise CRC (11 ms per request and
5.7 s at GO), not the cable. The full image is acceptable even at 115200 (two and a half minutes),
so no smaller payload is needed. The release build saves little (the decoders are in both) and has
no console commands, so use the debug build. A smaller payload (a small first stage that
unpacks the rest on the phone) would gain little: the host already compresses every 4 KiB
request with LZ4, and even deflate over the whole image (`gzip -9`, 1.17 MB for the S75 debug
payload against 1.59 MB on the wire) would save about 9 s at 460800 and 40 s at 115200.

**Command lines** (Linux; the FT232R shows up as `/dev/ttyUSB0`, check with `ls -l /dev/serial/by-id/`):

```sh
cd /path/to/FW89
# 0. (T7.4's step, before any FW89 code, D38) a bsp example over the same path, for example
#    examples/chip_id (prints SCU_MANID and SCU_CHIPID, serves the watchdog, nothing else),
#    built outside the submodule (once: git -C third_party/bsp submodule update --init third_party/printf).
#    The emulator prints SCU_MANID=1823 SCU_CHIPID=1B10; the low byte is the chip revision
#    (0x10 as in the bsp's board files), which tells whether the phone is a secure-boot part
cmake -S third_party/bsp/examples/chip_id -B tmp/chip_id -DBOARD=siemens-s75 && cmake --build tmp/chip_id
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 115200 tmp/chip_id/app.bin
# 1. FW89's bare-metal payload, slow and small
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 115200 build/s75-ram/fw89-bare.bin
# 2. full FW89 with the debug console, at the reliable rate (no speed switch)
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 115200 build/s75-ram-debug/fw89-s75.bin
#    faster: needs the 20 ms pause after drain() in the host library (see "Speed"); without it
#    the switch often fails ("preloader is not responding"): battery out, try again
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 921600 build/s75-ram-debug/fw89-s75.bin
# 3. typing commands: after "fw89_main: ui …", Ctrl-C boot.sh and open a terminal at the same rate
picocom --baud 115200 --noreset /dev/ttyUSB0
```

On the EL71 the same with `el71` in the paths.

## Hardware instructions (for T7.4)

The full staged procedure, with each stage's status and what to watch, is
[hardware-bringup.md](hardware-bringup.md); the steps below are its common part.

1. **Before:** charger unplugged; battery charged; the cable in the phone's connector and the
   FT232R in the PC; the phone **switched off**. Build the payloads on the PC first.
2. **Enter UART boot:** run the `boot.sh` line. It prints `Waiting for BootROM...`, sends the
   boot ROM's wake-up bytes and toggles DTR (which switches the phone on with cables wired for
   it). Then press the red key briefly (don't hold it). The boot ROM answers the host instead of
   starting the stock firmware, and `Connected via BSL` follows within a second.
3. **Success looks like this** (S75, bare payload at 115200):

   ```
   Waiting for BootROM...
   Connected via BSL
   CPU detected: PMB8876
   Preloader ready
   Loading payload: build/s75-ram/fw89-bare.bin [siemens-s75] -> 0xB0000000 (4860 bytes)
   <------- cut here -------
   FW89 3d5a8533 board=s75 hwid=400 cpu=104 sdram=16 ram-boot (flash read-only)
   SDRAM OK 15
   HB 1
   HB 2
   ```

   Full FW89 adds `flash: cs0 64 MiB by id (…)` (or, with a second die on CS2,
   `flash: cs0 32 MiB, cs2 32 MiB at 0xa2000000 by id (…)`; the S75 `… by board (…)`) and
   `flash id: cs0 …, cs2 …` ("The ID probe" above; note the IDs) after the banner,
   `tick: GPTU0 … Hz against the STM` right at the start and, 1 s later,
   `tick: 100 ticks in … GPTU0 interrupts`: note both numbers ([hw/timers.md](hw/timers.md)
   facts 9, 11). Then `pmic: id 0x85 …` (0x25 on the owner's S75, an ST part),
   `rom: /rom romfs, 224 KiB`, `data: /data /cache /config the phone's FFS, up to <k> KiB of RAM for changes`
   (5376 on the S75, 3584 on the EL71), `fw89_main: midp 223 KiB in /rom`, on a stock version other than the overlay's
   `dsp: stream found at 0x…, not 0x…`, `dsp: booted mask 0x0801 stream 14752 bytes sha256
   c7e5cd6a …`, then on the S75 either `w2182: id 0x574b1002, flash LED held off (…)` and
   `fw89_main: ui 0` (backlight on at level 1, the screen probably white, the flash LED dark) or
   `w2182: flash LED not held off (…): powered down, no backlight` and `fw89_main: ui -19`
   (screen and backlight stay dark, the console keeps working); on the EL71 `fw89_main: ui 0` and
   the screen lights at its lowest level.
4. **Stop and investigate, don't retry blindly, if:**
   - `EBL code is denied by bootloader.`: the chip has secure boot enabled (a fuse, not the
     revision: the owner's EL71 is r17 and not secure); the bsp's unsigned preloader is refused and nothing ran. FW89 has no signed path (and won't forge one).
   - nothing after `Waiting for BootROM...`: wrong port, cable not seated, or the key press came
     too early or late; take the battery out, put it back, try again.
   - `Timeout, preloader is not responding.` right after `CPU detected`: the speed switch was
     lost (the race under "Speed"). Battery out, then again, or use 115200.
   - the load stops with a timeout: use 115200.
   - any line `pmic: refused …`: FW89 wanted a PMIC value the stock never writes, or the PMIC
     isn't a part the list holds for; it wasn't written. Note the line for the coordinator.
   - **any light from the camera flash LED** on the back: take the battery out at once (a flash
     LED left on heats up) and report it; FW89 must never switch it on. On the S75 the screen
     backlight may come on only after a `w2182: … flash LED held off` line.
   - `display: panel strap abc: lr38826a` or `pcf8882`: a panel FW89 has no driver for; the
     display stays off, the rest runs.
   - `dif: DMA timeout: …` (two lines): the display's pixel DMA didn't finish; note both lines.
5. **Back to stock:** end the session without the battery where possible (below, "Ending a
   session"); otherwise take the battery out. Nothing on the phone was changed.

## Reading the S75's RS-MMC card (T3.4b)

The first S75 RAM boot printed `storaged: card unusable -124 (cd low)`: the card answered as an
MMC card, which FW89 refused then. FW89 now reads MMC, RS-MMC and MMCmobile cards
([hw/mmci.md](hw/mmci.md) facts 21–27). This step reads the owner's card (FW89 mounts it
read/write, as a flash image does, D38 amended 2026-12-10; the step's commands only read).

- **Payload:** the debug RAM-boot build:
  `python3 tools/fw89.py build --board s75 --ram --debug` → `build/s75-ram-debug/fw89-s75.bin`.
- **Risk class (D38): none.** The card is driven only with the stock S75's values for MMC cards:
  identification at 200 kHz, voltage window 2.8–3.0 V (OCR 0x00030000, the 2.9 V regulator),
  RCA 1, data at 12 MHz on the 1-bit bus, no bus-width or high-speed switch (no CMD6). The
  commands beyond the stock's are reads: CMD8 at the start (an MMC card ignores it in that state;
  it already got it in the first run), the sector-mode bit in CMD1, and on a card over 2 GB one
  512-byte EXT_CSD read. The steps below only read. The PMIC sees only the allow-listed stock writes.
- **Steps** (card in the phone, as it is; charger unplugged):
  ```sh
  # 921600 needs the host fix under "Speed" above; without it use 115200 in both lines
  third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 921600 build/s75-ram-debug/fw89-s75.bin
  # after "fw89_main: ui …" (the card works without the UI): Ctrl-C, then
  picocom --baud 921600 --noreset /dev/ttyUSB0
  fw89 card info
  fw89 fs ls /card
  fw89 card sum /card/<a file you also have on the PC>
  fw89 card raw 2048
  ```
- **Expected** (an example: blocks, size and CID depend on the card; "mmchc" instead of "mmc" for
  a card over 2 GB):
  ```
  storaged: card 1003520 blocks 490 MiB mmc clock 12000000 cid 15 01 RSMMC1 (cd low)
  storaged: mounted /card
  card: info state mounted error 0 blocks 1003520 sdhc 0 mmc 1 clock 12000000 gen 1 cd low ...
  fs: ls <the card's files and folders, with sizes> ... fs: ls done
  card: sum <size> <CRC-32> us <us> kib/s <k>
  card: raw 2048 us <us> kib/s <k>
  ```
  The CRC-32 must equal the PC's (`python3 -c "import sys, zlib;
  print('%08X' % zlib.crc32(open(sys.argv[1], 'rb').read()))" FILE`). The emulator gives about
  1400 KiB/s raw at 12 MHz; a real card may be slower.
- **If it fails,** note the line and stop: `card unusable -110` (ETIMEDOUT: the card stayed busy
  in CMD1 for 1 s; the stock allows 5 s), `-124` (EMEDIUMTYPE: no 2.8–3.0 V bit, or a sector-mode
  card without EXT_CSD), `-5` (EIO: an error bit in a response), `mount failed` (not FAT),
  `sd: read … failed (-84), retrying` lines (CRC errors on the bus: the pull-up question of
  [hw/mmci.md](hw/mmci.md) fact 12). None of these changes the card or the phone.
- **Rehearsed in the emulator:** `test/emu/ramboot_test.py --board s75 --payload fw89 --card mmc`
  loads the same payload through `boot.sh` with an MMC card (QEMU's eMMC model,
  [emu-gaps/2026-12-06-no-mmc-card.md](emu-gaps/2026-12-06-no-mmc-card.md)) and checks the
  `mmc … clock 12000000` line, the mount, a file written, read back, renamed and deleted, MP3
  playback from the card, and that the card image passes `fsck.vfat -n` and holds its original
  files afterwards.

## Ending a session

The EL71's battery is hard to take out, so every payload can end on its own:

- **Bare payload:** after `HB 20` it prints `PM_WADOG: no longer served, the PMIC switches the
  phone off within about 3 s` and stops serving the PMIC watchdog, as a stock hang would
  ([hw/watchdog.md](hw/watchdog.md) facts 10, 11, 21: the maximum is probably 3 s, at least
  2.2 s). The PMIC turns the phone off and records "watchdog max" (TURNOFF_REASON bit 1). It
  turns off, not resets: with no charger the phone stays off until the red key is pressed (from
  the register's meaning; not yet seen on hardware). `FW89_BARE_HEARTBEATS=N os/bare/build.sh
  --ram <board>` changes the count; 0 serves forever.
- **Full FW89:** `fw89 poweroff` on the console, or holding the red key in the UI, runs the
  stock switch-off: DSP down, SUPPLY_ENABLE_1 = 0x0D, backlight off, PM_CHARGE_UC low, then the
  request POWER = 0x14 ([hw/pmic.md](hw/pmic.md) fact 13; allow-listed for the EL71 only) and the
  stock's watchdog loop (a toggle every 112.5 ms, below the window's minimum). If the request
  fails (refused or I2C error), the same loop is the fallback, as in the stock. The S75 never
  writes POWER, so there the loop alone switches the phone off, as the stock's S75 does.
- If none of that ends it: battery out.

## What can still change the phone's state, and how it is prevented

| What | Why it's safe or how it's prevented |
|---|---|
| Flash (firmware, EEPROM, FFS) | four layers above; tested byte-identical in the emulator |
| PMIC registers | only stock values (allow-list in `hal/i2c`); all volatile, reset with the battery |
| Charging | CHARGE_CONTROL never written; the PMIC's own charging only runs with a charger, which stays unplugged (D38) |
| Memory card | read and written as in a flash image (owner, D38 amended 2026-12-10: "card was read-only, that was not intended"); a write-protected card mounts read-only (`os/nuttx/patches/0003-fat-read-only-media.patch`). The emulator test writes, renames and deletes a file and checks the card's FAT afterwards |
| RTC (date and time) | FW89 never sets the clock at start (D34); `fw89 time set` and a clock setting in the UI would change it: don't use them in RAM-boot tests (the stock firmware sets the time again) |
| Battery | no charging, so a long session discharges it; the PMIC's undervoltage cut-off protects it as with stock |
| Speaker and backlight | start at the lowest level; the highest reachable levels are the stock's own maxima. On the S75 the backlight stays off (below) |
| Camera flash LED and slider LED (EL71) | their switches are SGOLD2 pins (GPIO 63, 112, 17), put in the stock's rest state, output low, by `hal_light_init()` before the boost can start; the gates have 100K pull-downs too; the emulator test checks the three pins are at rest before LIGHT_CONTROL first enables the boost ([hw/board-el71.md](hw/board-el71.md) facts 63, 64) |
| Camera flash LED (S75) | its supply is the backlight's boost and its enable the W2182's GPIO3: the boost may start only after GPIO3 was read back as an output driven low (`hal_w2182_hold_flash_off()`, D46), in `hal_light_display()` and in the allow-list; otherwise the W2182 is powered down. The emulator test follows the W2182 bus in the MMICIF trace and fails any LIGHT_CONTROL boost write without that read-back (and, with no W2182 in the emulator, any boost write at all), and checks that MM_EN ends low |
| SIM and radio | **receive only** (below): nothing is transmitted and the SIM isn't written, so neither the network nor the SIM learns of the session |
| GPIOs, DSP, display, SDRAM | volatile, reset with the battery |
| Serial-switch enable (SERIAL_EN) | never driven by FW89, so the console stays as the boot ROM left it |
| A hang | the PMIC watchdog switches the phone off as it would on stock (the bare payload ends this way on purpose after 20 heartbeats); take the battery out if it doesn't |

## SIM and radio

The owner asked for GSM on in the RAM-boot images (D38, amended 2026-12-10), so layer 1 and the
Osmocom stack start as in a flash image, with the radio's rails at the stock's values (RF_VOLTAGE
0x12, RF_ENABLE 0x01, RF_VOLTAGE 0x1A, RF_ENABLE 0x03, the same four on all three phones,
[hw/pmic-stock-writes.md](hw/pmic-stock-writes.md) S-RF). **Receive only:** FW89's transmit power
doesn't follow the network's commanded level and its PA level and ramp are fixed values from the
emulator's trace, not from the phone's own calibration
([hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md) facts 27–29), so a RAM-boot image never
transmits (`GSM_L1_RECEIVE_ONLY`, `platform/include/platform/gsm_l1.h`):

- **Layer 1** refuses RACH, dedicated channel, uplink data and packet channel requests with
  -EPERM, and its scheduler programs no transmit window (two layers, each enough alone). The
  console says `telephony: l1 receive only: request <n> refused` once per kind (4 is the RACH:
  the GPRS attach asks for one as soon as the SIM is read).
- **The stack** is configured without location updating and without a PDP context: it finds the
  cell, reads its system information and the SIM, and camps in limited service. The status is
  `telephony: unregistered <network> signal <0-4>`; it never says `registered`. A call is refused
  at once (-ENETUNREACH, the dialler's toast), emergency calls included.
- **The SIM** is read-only: layer 1 sends the card only SELECT, STATUS, READ BINARY, READ RECORD,
  SEEK, GET RESPONSE and VERIFY CHV; any other command (an update of the location or the
  forbidden networks, a PIN change) is answered 98 04 without reaching it and logged once,
  `sim: refused INS 0x<ins> (read-only, receive only)`. A PIN asked by the card is entered in the
  UI as on the stock; a wrong PIN costs a try there as it does on the stock.

**`fw89 radio off|on`** (the debug console, flash and RAM-boot images) stops layer 1 under the running stack (the
TPU and the DSP's GSM work stop: nothing is received or sent, the rails stay at the stock's
values, as the stock EL71 never turns them off) or starts it again: `radio: off 0`,
`telephony: radio off`, the status `off` and calls refused -ENETDOWN; `radio: on 0`,
`telephony: radio on 0`, and the stack searches and camps again within about half a minute.
`fw89 radio` alone prints the state.

## RAM for changes

`/data`, `/cache` and `/config` are the phone's own FFS volumes; an erase block that a write
changes is copied into RAM first (`fw89_data.c`, D68). A copy is taken from the heap when its
block first changes, as long as the heap's largest free block keeps
`CONFIG_FW89_RAMBOOT_DATA_KEEP` (4 MiB) beside it: a MIDlet's least Java heap (3 MiB) and 1 MiB
beside it, so copies never push a MIDlet below 3 MiB.
Past that a copy is one of the `CONFIG_FW89_RAMBOOT_DATA_RESERVE` (1 MiB) set aside at mount, so
a running MIDlet, which holds its heap, can still save. The console's `data: … up to <k> KiB of
RAM for changes` is what that leaves at mount. Past it a write fails with `ENOMEM` (`data: RAM
for changes full (<n> blocks), block <b> refused` on the console; Files: "The RAM that keeps
changes to the phone's memory in a RAM boot is full"). `statfs`'s `f_bavail` (`fw89 fs df`'s
`fs: df avail`) is no more than three quarters of the copies still to be had, so a writer that
knows a file's size (an OBEX push) can refuse it before it starts; `f_bfree` stays the volume's.

**What a write costs.** sieffs puts each 2 KiB record into the fullest block it fits and keeps
the stock firmware's room rule; when room runs out it reclaims blocks, moving their live
records. Each block a write touches costs a whole copy (128 KiB on the S75, 256 KiB on the
EL71), so the cost grows steeply as the volume fills. Measured on the host with the driver on
copies of the S75's FFS_0 (sieffsimg with a counter of the blocks programmed or erased; the
fills by `test/emu/sieffs_fill.c`, three seeds; 24 blocks were the 3 MiB pool):

| Writer (in boot order) | Stock S75v40 (18,626 records, 8.7 MB free) | 45,000 records, 1–2 MB free | 45,000 records, 150–250 KiB free |
|---|---|---|---|
| `mkdir /data/java`, `/data/java/lib` (gone since the fix) | 3–4 | 2 | 3–4 |
| MIDP jar, 223 KiB (gone since the fix: `/rom`) | 9 | 6–12 | 15–19 |
| `/data/settings`, `/data/cache/mediad` (audiod, mediad) | 0 | 0 | 0 |
| `library.idx` through `lib/safefile`, written twice | 1 | 1 | 1–3 |
| `/data/telephony/both.cfg` | 0 | 0 | 0 |
| An owner's copy, per 256 KiB | 2 | 5–10 | 16–17 |

The sieffs driver before `55e68c7` (183cfa5) touched the same blocks on every volume. The owner's
S75 (45,281 records at 22:04, 45,125 at 21:04) is past the right-hand column: there the MIDP
copy alone took all 24 blocks. Copying 1 KiB pages instead of whole blocks would save 20–25 % at
the right-hand column, where the reclaims' moves dominate; it was not done.

**Memory.** Measured with `fw89 heap` (debug payloads, MIDP 329 KiB on `/rom`, the MIDlet heap
probed from 6 MiB down to 3 MiB with 512 KiB kept free, 0050df5):

| | S75 | EL71 |
|---|---|---|
| Nearly full test volume: RAM for changes at mount (`up to …`) | 6,688 KiB | 5,242 KiB |
| Largest free block after the start | 8.4 MB: a 6 MiB MIDlet heap | 6.5 MB: 5 MiB |
| Heap free with a stock game running | 1.5 MB (MinesS55) | 0.8 MB (Brick Challenge) |
| 64 KiB files into `/data` until refused (`ramboot_test.py`) | 463 KiB, then `ENOMEM` (44 copies); 327 KiB (35) with GSM on (acd9389) | 448 KiB, then `ENOMEM` (15 copies); 320 KiB (11) with GSM on |
| Largest free block after that | 4.2 MB: 3 MiB, MinesS55 runs | 4.4 MB: 3 MiB, Brick Challenge runs out of memory (`fw89 java output`) |
| Stock volume: a 3,588,254-byte file into `/data` | fits | refused with `ENOMEM` after 16 copies |

With GSM on, 512 KiB beside the MIDlet heap was too little: on the S75 a 6 MiB MinesS55 heap
left 121 KB free, the running Osmocom stack's next allocation failed (`OSMO_ASSERT(gre)` in
libosmo-gprs' `rlcmac_prim.c`), the app ended and layer 1 stopped with it (`fw89 radio off`
answered `-ENOTCONN`). The probe now keeps `JAVA_HEAP_RESERVE_BYTES` = 1.5 MiB free beside
the heap, for the VM's own allocations and the services that run with it: a MIDlet gets 5 MiB
on the S75 (largest block 7.8 MB at the start; about 950 KB stays free with MinesS55 and the
stack camped) and still 5 MiB on the EL71 (7.0 MB).

A fixed pool sized at mount (3 MiB, before) could not leave a 6 MiB MIDlet heap on the EL71 and
was smaller than the 3.5 MB file of the owner's OBEX push. On the EL71 that file still does not
fit while a 3 MiB MIDlet heap is kept: the 16 MiB of SDRAM hold the 6 MB payload, FW89, the
copies and the MIDlet heap.

**A refused write gives back its space** (sieffs 17ef7ff, "a new file its close cannot list
goes"). Before, sieffs wrote a new file's data before its header and entry (`obj_flush`) and,
when a write or the close failed, left the records written so far on the volume with no name,
counted as used, until the next mount, which in a RAM boot is the next start. The owner's EL71
OBEX push of 3,588,254 bytes ended like that (df used 14,531 of 17,161 blocks, the file
nowhere); the emulator gave the same (used 11,004 → 14,583). A host reproducer on the S75's
FFS_0, with the flash taking at most 4 to 24 new blocks, lost 43 KB to 1.77 MB per refused
3 MB file at d5f6801 and nothing at 17ef7ff. `test/host/sieffs` keeps that check on a synthetic
volume. On the phone the close usually still finds room for the header and entry in blocks
already copied, and then the file stays listed with what the flash took (sieffs: a failed write
leaves the file as the flash holds it); removing it gives everything back. An OBEX PUT whose
write fails removes its file (doc/obex.md). `ramboot_test.py` checks both: the 64 KiB files,
then an 8 MB file refused part-way, once removed leave `fs: df used` where it was, and an OBEX
push without LENGTH is answered E0 part-way and leaves no file and the used space as it was. `f_bavail` does not come back: the copies a refused write took stay in RAM
until the next start, and `f_bavail` counts the copies still to be had.

## From the memory card (S75 v47, EL71 v45)

The same RAM-boot image also starts from the card, with no cable: a `.vkp` patch for the stock
firmware (FW89-hw `vkp/`, its `NOTES.md` has the code, the stock addresses and the tests) loads
`fw89.img` from the card's root when the stock creates its startup CSM, switches the backlight
and keypad lights off with the stock's own steps, and hands over in the state the bsp's preloader
leaves (26 MHz clocks, USART0 at 115200, flash in async reads, SDRAM at 0xB0000000). Without the
file, or with an image for another phone, the stock starts as usual. Nothing is written to flash.
The packages for the owner are FW89-hw `sdcard/s75/` and `sdcard/el71/`.

FW89 needs nothing special for it: the stock leaves USART0's autobaud detection on, which
`hal_usart0_init()` clears, and the console then runs at 115200 ([hw/usart.md](hw/usart.md) fact
7). The hand-over order on each board is in [hw/w2182.md](hw/w2182.md) fact 50 (S75) and
[hw/board-el71.md](hw/board-el71.md) facts 113 and 114 (EL71).

`test/emu/sdboot_test.py --board s75|el71 --flash PATCHED [--card fw89|nofile|none]` (not in
`check.sh`: it needs the patched stock flash) checks the light-off before the patch's first
clock change, the guarded pins (S75: the W2182's power pins; EL71: the flash LED and slider LED
switches), the console's rate and autobaud state at FW89's banner, and the stock's normal start
without the file or without a card. The patched flash is made with FW89-hw `vkp/build.py apply
VKP STOCK OUT`, with the stock's `.esn` sidecar copied next to it.

## Emulator test

`test/emu/ramboot_test.py --board el71|s75` (in `scripts/check.sh`'s emulator tier) boots both
payloads through `boot.sh` in the emulator's serial-boot mode (`emu.py start … --rw --serial
--wait-serial`: the emulator waits in the boot ROM; `boot.sh -d build/run/<name>/serial.pty`) on a
copy of the user's fullflash, and checks the banner, display test against the flash build's
golden (on the S75: that the display is refused with the W2182 unpowered), key log,
`power-info`, `dsp-info`, a 1 s tone at step 2 in the WAV, a read/write card
(listing works; a 64 KiB file is written, read back, renamed, read back and deleted; the card
holds its original files afterwards), a 2 s stereo 44.1 kHz MP3 played from the card by audiod at the start volume (status
and WAV), the tick's two lines (GPTU0 measured at 26 MHz, 100 ticks in about 100 interrupts)
and `fw89 time` advancing with the RTC over 30 s, that every PMIC write is a stock one and none goes to CHARGE_CONTROL, that the flash
LED stays off (EL71: GPIO 63 and 112 never driven high, GPIO 63, 112 and 17 at rest before the
boost starts; S75: GPIO 63 never driven high, no LIGHT_CONTROL boost write without a W2182
GPIO3 read-back held low, none at all in the emulator, the W2182 powered down again), that the bare
payload gives up PM_WADOG after `HB 20`, that `fw89 poweroff` on the EL71 writes POWER = 0x14
(the emulator doesn't switch off), and that the flash copy is byte-identical afterwards. The
radio, on every board: layer 1 and the stack start, the SIM is read, the stack camps on the
built-in cell (`telephony: unregistered 001-01 signal <1-4>`, the cell's blocks received), no
RACH, channel or uplink data request reaches layer 1, `fw89 radio off` publishes "off" and
`fw89 radio on` camps again; the built-in cell's GSMTAP copy (`--gsm-gsmtap` on a loopback address
of the instance's own) holds its downlink and **no uplink burst** from the phone, and the
emulator's SIM state file (`--sim-storage`) is byte-identical afterwards. A dialled number is
refused at once (EL71, S68).
