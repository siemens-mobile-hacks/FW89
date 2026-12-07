# RAM boot

FW89 runs on a phone without being flashed: the bsp's `boot.sh` loads it over the serial cable
through the boot ROM and the bsp's preloader into SDRAM and starts it there (D38, task T7.5). The
image contains no code that can program or erase the flash, so taking the battery out returns the
phone to its stock firmware exactly as it was. Every first hardware test runs this way.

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
| `build/<board>-ram/fw89-bare.bin` | `os/bare`'s first light: banner, SDRAM test above the image, 1 s heartbeats |
| `build/<board>-ram-cardwrite[-debug]/` | `--ram --card-write`: the same, allowed to write the memory card |

The `.bin` is the payload for `boot.sh`: an ARM branch at 0x00, the bsp's `PMB8876` header at 0x04
(load and start address 0xB0000000, board `siemens-<board>`), FW89's header fields at 0x40 with
flags bit 2 (RAM-boot image), and the code from 0x100 (`tools/ramboot/mkram.py`). `boot.sh` needs
no address options. Sizes at the time of writing: S75 1.49 MB release, 2.04 MB debug; EL71 2.62 MB
release, 3.17 MB debug; bare 4.8 KB.

## What is different from a flash image

| | Flash image | RAM-boot image |
|---|---|---|
| Linked at | 0xA0080000 (XIP), RAM at 0xA8000000 | everything at 0xA8000000; loaded at 0xB0000000 and moved there by head.S |
| Start | stock bootcore | boot ROM, bsp preloader (SDRAM set up, 26 MHz, [hw/uart-boot.md](hw/uart-boot.md)) |
| SDRAM | FW89 programs it | preloader's settings kept; window moved 0xB0000000 → 0xA8000000 from SRAM |
| Clock switch to 104 MHz | from SRAM | from SRAM with SDRAM in self-refresh, EBU_CON kept |
| Flash chip selects | burst mode, read configuration written | asynchronous stock timing, **write-protected** (BUSCON WRITE), no flash command at all |
| MMU | data region uncached read/write | **whole flash read-only** |
| PMIC watchdog | pin driven low then high | pin level kept, first toggle 1 s later ([hw/uart-boot.md](hw/uart-boot.md) fact 13) |
| Console | 115200 | the rate `boot.sh --speed` set, measured from USART0 before the clock switch |
| `/data` | littlefs on the flash's data region | littlefs on a 1 MiB RAM MTD, empty at every start (`CONFIG_FW89_RAMBOOT_DATA_SIZE`) |
| DSP stream | from FW89's stock region | read in place from the stock firmware (`[dsp] stream` of the board overlay), same hash check |
| Memory card | read/write | **read-only**: `/card` mounted `MS_RDONLY`, `platform/sd` refuses every write (`--card-write` turns writes on) |
| PMIC | every value FW89 needs | **only the stock's values** (below); CHARGE_CONTROL never written |
| Backlight, volume at start | level 5, step 10/12 | level 1 (PWM 0x08), step 2 |
| `fw89 rww` | yes | no (no flash writer) |
| Banner | `FW89 … os=nuttx` | `FW89 … os=nuttx ram-boot (flash read-only)` |

## The no-flash-write guarantee

Four independent layers; each alone stops a write:

1. **No code.** The NOR driver (`hal/src/cfi`), the flash map's reader and writer
   (`platform/flashmap`) and the flash-boot EBU routine (which sends the read-configuration
   command) aren't compiled into RAM-boot images (chip `Make.defs`, `os/bare/build.sh --ram`).
2. **Link-time check.** `tools/ramboot/check_flash_free.py` reads the linked ELF's symbols and fails
   the build if any of `hal_cfi_*`, `cfi_*`, `flashmap_*`, `hal_boot_ebu`, `flash_set_rcr`,
   `up_progmem*`, … is present, or if the RAM-boot markers (`hal_boot_ebu_ram`,
   `hal_pmic_wdt_take_over`) are missing. `tools/fw89.py build --ram` and `os/bare/build.sh --ram`
   run it before making the payload.
3. **MMU.** NuttX maps the whole flash (0xA0000000, the board's flash size) read-only: a store
   faults before it reaches the bus.
4. **EBU.** Every flash chip select is programmed with BUSCON bit 31 (write protection); nothing
   maps CS4 (the stock's writable alias) or any other writable window onto the flash.

The emulator test checks the result: the emulated flash, opened read-write, is byte-identical
after each run.

## PMIC allow-list

In RAM-boot images `hal/i2c` checks every write to the PMIC's address against
`hal/src/pmic/pmic_allow.c` and refuses anything else with `pmic: refused 0x<reg> = 0x<value> (not
a stock write)` and -EPERM. The list holds only registers FW89 writes, with values the stock
firmware writes on the same phone ([hw/pmic-stock-writes.md](hw/pmic-stock-writes.md), traces
S-S75 and S-EL71, and the earlier audio traces). `test/host/tools/test_ramboot.py` checks the
compiled list against that table for both boards; `test/emu/ramboot_test.py` checks every PMIC
write in its traces against it.

| Register | Allowed values | Stock source |
|---|---|---|
| 0x03 IRQ_MASK_1 | 0A | boot, both |
| 0x04 IRQ_MASK_2 | 40 | boot, both |
| 0x06 SUPPLY_ENABLE_1 | 0D, 1D | boot (0D, then 1D with audio), switch-off 0D, both |
| 0x0A SUPPLY_MODE | 06 | boot, both |
| 0x0C LIGHT_ENABLE | 05, 07 | backlight on, both |
| 0x12, 0x13 LIGHT_PWM1/2 | S75 00-28 and 40; EL71 00-40 | backlight fade and boot peak |
| 0x14 LIGHT_CONTROL | 3A, 3E | backlight off/on, both |
| 0x40, 0x41, 0x45, 0x51, 0x54 GAIN_0/1/3/6/9 | 39 | boot; S75 playback stop (40, 41) |
| 0x44 GAIN_2 | 79 | boot, both |
| 0x42 MONO_CONTROL | 00; S75 01, EL71 02 | playback stop / start |
| 0x43 STEREO_CONTROL | 00; EL71 also 22 | playback stop; EL71 headset (dsp-audio-el71 fact 35) |
| 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x56, 0x57 | 00 | boot, playback stop |
| 0x4F SWITCH_MUX_4 | 00, 03 | playback stop / start |
| 0x50 GAIN_4_5 (loudspeaker) | 39, B9; S75 87-A3 every second (steps 16-2); EL71 88-98 every second and 82-87 (steps 2-16) | boot, mute/stop, the volume sweeps |
| 0x52 DAC_CONTROL | 00, 72 | playback stop / start |
| 0x53 GAIN_7_8 (headset) | 39, B9; EL71 also 91-AD every second | boot, stop; EL71 headset steps (fact 39) |
| 0x55 SWITCH_MUX_5 | 00; EL71 also 0C | stop; EL71 headset |
| 0x59 SAMPLE_RATE | 60, 70; EL71 also 80 | 32 kHz family, 44.1 kHz; EL71 48 kHz (fact 12) |
| 0x5A STEREO_MODE | 03 | boot, playback start |
| 0x5B I2S_RX_CONTROL | 72 | playback start |
| 0x5C I2S_TX_CONTROL | S75 72 | S75 playback start |
| 0x0E POWER | EL71 14 | EL71 switch-off; the S75 never writes POWER |

Not allowed, on purpose: CHARGE_CONTROL (0x10; D38: RAM boot never touches charging, so
`power_charger_init()` skips its start-up bit-3 clear, and the fault-event clear would be refused
and logged); POWER on the S75 (its switch-off then ends as the stock's does, with the 112.5 ms
watchdog toggles, [hw/pmic.md](hw/pmic.md) fact 14); the S75 headset route (never traced, D11);
48 kHz on the S75. FW89's audio supply write is the stock's whole value 0x1D in RAM-boot images,
not the read-modify-write of the flash image (which gives 0x3F after reset, a value the stock
never writes).

**Levels:** the backlight starts at level 1 (PWM 0x08) and its top level is the stock's 0x40; the
volume starts at step 2 (S75 0xA3, EL71 0x98) and its top step is the stock's maximum (0x87 and
0x82).

## Loading with boot.sh (S75 first, PL2303 cable)

`boot.sh` sends the preloader at the boot ROM's 115200 baud, switches to `--speed` with SET_SPEED,
loads the payload in 4 KiB LZ4-compressed requests and starts it, then prints the phone's serial
output until a NUL byte or Ctrl-C. It doesn't send the keyboard to the phone. FW89 keeps the
console at the `--speed` rate.

**Speed.** The bsp's default is 1,625,000 baud, which is exact for the phone (26 MHz / 16) but not
a standard rate: only PL2303 chips that take a free divisor (HXD, TA, GC) can make it, and
counterfeit "HX" chips often can't. Don't use it. **921600** is a standard rate of every PL2303 HX
family chip (the phone makes 920,410, −0.13 %); **115200** works on every PL2303 and is the
fallback. The bsp's host lists the PL2303 (067B:2303) among its adapters; `doc/wine_baudrate_fix`
is only about non-standard rates under Wine.

**Load times** (`node tools/ramboot/loadtime.mjs PAYLOAD…`: the bytes on the wire after the host's
own LZ4, the preloader's bitwise CRC at 26 MHz per request and at GO, and 2 ms of USB turnaround
per request; an estimate, check it against the first real load):

| Payload | Size | On the wire | 115200 | 460800 | 921600 |
|---|---|---|---|---|---|
| S75 bare | 4.9 KB | 4.4 KB | 1 s | 1 s | <1 s |
| S75 release | 1.49 MB | 1.05 MB (71 %) | ~1 min 40 s | ~32 s | ~21 s |
| S75 debug | 2.04 MB | 1.54 MB (75 %) | ~2 min 30 s | ~46 s | ~29 s |
| EL71 release | 2.62 MB | 1.70 MB (65 %) | ~2 min 45 s | ~53 s | ~34 s |
| EL71 debug | 3.17 MB | 2.18 MB (69 %) | ~3 min 30 s | ~66 s | ~43 s |

About 11 s of the S75 debug load at 921600 is the preloader's bitwise CRC (11 ms per request and
5.5 s at GO), not the cable. The full image is acceptable even at 115200, so no smaller payload is
needed; the release build is the smaller one if loads get tiresome (it has no console commands).

**Command lines** (Linux; the PL2303 shows up as `/dev/ttyUSB0`, check with `ls -l /dev/serial/by-id/`):

```sh
cd /path/to/FW89
# 1. the bsp's own hardware-validated path first: FW89's bare-metal payload, slow and small
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 115200 build/s75-ram/fw89-bare.bin
# 2. full FW89 with the debug console
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 921600 build/s75-ram-debug/fw89-s75.bin
#    the same at the fallback rate, if 921600 loses bytes (the load stops with a timeout)
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 115200 build/s75-ram-debug/fw89-s75.bin
# 3. typing commands: after "fw89_main: ui 0", Ctrl-C boot.sh and open a terminal at the same rate
picocom --baud 921600 --noreset /dev/ttyUSB0
```

On the EL71 the same with `el71` in the paths.

## Hardware instructions (for T7.4)

1. **Before:** charger unplugged; battery charged; the cable in the phone's connector and the
   PL2303 in the PC; the phone **switched off**. Build the payloads on the PC first.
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

   Full FW89 adds `pmic: id 0x85 …`, `data: /data littlefs in RAM, 1024 KiB`,
   `dsp: booted mask 0x0801 stream 14752 bytes sha256 c7e5cd6a …`, `display: ssd1286 132x176`,
   `fw89_main: ui 0`, and the screen lights at its lowest level.
4. **Stop and investigate, don't retry blindly, if:**
   - `EBL code is denied by bootloader.`: the chip is a secure-boot (r17) part; the bsp's
     unsigned preloader is refused and nothing ran. FW89 has no signed path (and won't forge one).
   - nothing after `Waiting for BootROM...`: wrong port, cable not seated, or the key press came
     too early or late; take the battery out, put it back, try again.
   - the load stops with a timeout: use 115200.
   - any line `pmic: refused …`: FW89 wanted a PMIC value the stock never writes; it wasn't
     written. Note the line for the coordinator.
5. **Back to stock:** take the battery out. Nothing on the phone was changed.

## What can still change the phone's state, and how it is prevented

| What | Why it's safe or how it's prevented |
|---|---|
| Flash (firmware, EEPROM, FFS) | four layers above; tested byte-identical in the emulator |
| PMIC registers | only stock values (allow-list in `hal/i2c`); all volatile, reset with the battery |
| Charging | CHARGE_CONTROL never written; the PMIC's own charging only runs with a charger, which stays unplugged (D38) |
| Memory card | read-only unless built with `--card-write`. `platform/sd` refuses writes below the file system, and that is the layer that counts: NuttX's FAT still sends a write to the driver on an `MS_RDONLY` mount (seen in the emulator test: `sd: write of 568+1 refused`, then `fs: FAIL write 5`) |
| RTC (date and time) | FW89 never sets the clock at start (D34); `fw89 time set` and a clock setting in the UI would change it: don't use them in RAM-boot tests (the stock firmware sets the time again) |
| Battery | no charging, so a long session discharges it; the PMIC's undervoltage cut-off protects it as with stock |
| Speaker and backlight | start at the lowest level; the highest reachable levels are the stock's own maxima |
| SIM and radio | RAM-boot builds have no telephony (`--telephony` is refused with `--ram`); FW89 v1 doesn't talk to the SIM |
| GPIOs, DSP, display, SDRAM | volatile, reset with the battery |
| Serial-switch enable (SERIAL_EN) | never driven by FW89, so the console stays as the boot ROM left it |
| A hang | the PMIC watchdog switches the phone off as it would on stock; take the battery out |

## Emulator test

`test/emu/ramboot_test.py --board el71|s75` (in `scripts/check.sh`'s emulator tier) boots both
payloads through `boot.sh` in the emulator's serial-boot mode (`emu.py start … --rw --serial
--wait-serial`: the emulator waits in the boot ROM; `boot.sh -d build/run/<name>/serial.pty`) on a
copy of the user's fullflash, and checks the banner, display test against the flash build's
golden, key log, `power-info`, `dsp-info`, a 1 s tone at step 2 in the WAV, a read-only card
(listing works, a write is refused by `platform/sd`, the card directory is unchanged), that every
PMIC write is a stock one and none goes to CHARGE_CONTROL, and that the flash copy is
byte-identical afterwards.
