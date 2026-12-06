# Emulator audit (T0.2)

What pmb887x-emu models of the parts FW89 needs, checked with the **stock** firmware of both
phones on 2026-12-06.

- **Emulator:** /workspace/pmb887x-emu commit ef7555cf19 (qemu 96ef1208ad, bsp e0a5937), binary
  `build-fresh/pmb887x-emu`.
- **Flashes:** copies of `FW89_FULLFLASH_EL71` (EL71v45) and `FW89_FULLFLASH_S75` (S75v40lg1),
  made by the driver in `build/run/<name>/`.
- **Driver:** `tools/emu/emu.py` ([../development.md](../development.md#emulator-driver)). All
  commands below run from the repository root with `E="python3 tools/emu/emu.py"`.
- **Screenshots** of the stock firmware are not committed (they show Siemens graphics); the
  commands below recreate them.

## Summary

| Item | EL71 | S75 | Gap |
|---|---|---|---|
| Boot to idle | 10.6 s | 10.0 s | – |
| Keys, screenshots, menu navigation | works | works | – |
| Serial console (data cable) | AT commands answered | not tried | – |
| Memory card (directory) | files listed | files listed | – |
| MP3 from the card | plays, capture not silent | not tried (D11) | – |
| WAV from the card | 1 kHz tone, 7.94 s of 8 s | 1 kHz tone, 6.74 s of 8 s | noted below (D11) |
| PMIC watchdog, power-off, charger, lights, interrupts | not modelled | not modelled | [pmic-d1094xx](../emu-gaps/2026-12-06-pmic-d1094xx.md) |
| Battery ADC | fixed, one bar | fixed, one bar | [battery-adc-fixed](../emu-gaps/2026-12-06-battery-adc-fixed.md) |
| Headset detection | detected (boot and hot plug) | detected (boot) | – |
| Running without the data cable | hangs after about 15 s | hangs | [sleep-stall](../emu-gaps/2026-12-06-sleep-stall-without-data-cable.md) |
| Slider | fixed input | – | [el71-slider-fixed](../emu-gaps/2026-12-06-el71-slider-fixed.md) |
| END held at startup | 5 s, no other scenario | 5 s, no other scenario | in the PMIC gap |
| Card detect | modelled, hot plug works; stock firmware ignores it | same | – |
| RTC base time | host UTC at start, `-rtc base=` works | same | – |
| ESN for FW89 flashes | not searched; driver passes the base's ESN | same | – |

## 1. Boot and navigation

```sh
$E start emu-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71"
$E wait emu-el71 --seconds 20
$E script emu-el71 tools/emu/scripts/stock-menu.txt tmp/audit/el71-menu
$E stop emu-el71
```

and the same with `emu-s75`, `siemens-s75`, `"$FW89_FULLFLASH_S75"`. The script takes `idle`,
opens the main menu (`menu`, "Messages" selected), moves right (`menu-right`, "Organiser") and
returns with END (`back-idle`). It worked on both phones.

**Boot time**, from the driver's start (screenshots every 0.45 s):
- EL71: black until 1.8 s, the BenQ-Siemens logo, idle with softkeys at 10.6 s.
- S75: black until 0.9 s, the Siemens logo until 6.8 s, "Startup assist" 7.3–9.5 s, idle at
  10.0 s.

These are host times on a 32-core machine and don't transfer to real phones.

**Stock behaviour to know when scripting:** the EL71 locks its keypad by itself after about a
minute at idle ("Keypad locked"); `key kp_divide:2500` (hold #) unlocks it. A key script should
start within a minute of boot or unlock first.

**Serial console:** with the default `data-cable`, `$E start … --serial`, then
`$E serial emu-el71 --send 'AT\r' --expect OK` and `--send 'AT+CGMM\r' --expect EL71` both
match on the EL71. With `--accessory headset-stereo` the console is silent (no `OK` within 5 s),
as expected.

## 2. Memory card

The card is a directory, presented by the emulator as a FAT16 card:

```sh
mkdir -p tmp/card
.venv/bin/python tools/emu/audio.py sine tmp/card/tone16k.wav --freq 1000 --seconds 8 --rate 16000
cp /path/to/any.mp3 tmp/card/test.mp3
$E capture emu-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --sdcard tmp/card --wav \
    --script tools/emu/scripts/stock-card-wav.txt --out tmp/audit/repro-el71
$E capture emu-s75 --device siemens-s75 --flash "$FW89_FULLFLASH_S75" --sdcard tmp/card --wav \
    --script tools/emu/scripts/stock-card-wav.txt --out tmp/audit/repro-s75
```

The script opens My stuff, switches to the card tab (`card.png`) and plays the fourth entry. Both
phones list the card as "MultiMediaCard" with `Pictures` and `Videos` (which the phone creates;
the changes are lost on exit), `test` (MP3, 193.19 kB for a 193 197-byte file) and `tone16k`
(WAV). The audit's MP3 was `/workspace/S65 mp3/test-results/test-files/t1_44k_st_128.mp3`
(44.1 kHz stereo, 128 kbit/s, a note scale).

## 3. Audio

After each `capture`, the WAV is in `build/run/<name>/audio.wav`:

```sh
.venv/bin/python tools/emu/audio.py tone build/run/emu-el71/audio.wav --freq 1000 --min-duration 7
.venv/bin/python tools/emu/audio.py tone build/run/emu-s75/audio.wav --freq 1000 --min-duration 5
```

| Run | Result |
|---|---|
| EL71, `tone16k.wav` (8 s, 16 kHz mono) | 1000.0 Hz for 7.94 s, -27.9 dBFS RMS |
| EL71, `test.mp3` | not silent: RMS -26.9 dBFS, 28 note segments in the first 14.8 s, most at 350–560 Hz |
| EL71, MP3 then two 8 s 1 kHz WAVs (16 kHz mono, 44.1 kHz stereo) | 1000.0 Hz for 15.84 s |
| S75, `tone16k.wav` | 1000.0 Hz for 6.74 s, -25.1 dBFS RMS |
| S75, the two WAVs back to back | 1000.0 Hz for 14.78 s |

**S75 audio (D11 scope: a WAV plays and the capture isn't silent): yes.** Noted without further
investigation, as D11 asks:
- the S75 capture holds about 1.26 s less of each 8 s WAV than the EL71's, at the right
  frequency (the player shows the whole 0:08 played);
- the S75 board has no earpiece (`RECEIVER`) peripheral, which the EL71 board has;
- MP3 playback on the S75 was not tried.

**Capture behaviour:** QEMU writes to the WAV only while the phone has an output stream open, so
a capture covering two minutes of running held only 17.9 s of audio. Silent stretches between
sounds are missing from the file.

## 4. Device models

Traces: `$E start NAME … --trace-io 'PMIC,ADC,RTC,GPIO,KEYPAD,I2C' --trace-time`, then
`build/run/NAME/trace.log`.

### PMIC

Not modelled beyond registers, audio routing and the ON/OFF key; details and reproducer in
[../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md). In short:
- **Watchdog:** both stock firmwares toggle `GPIO_PIN62_PM_WADOG` every 2.20 s; nothing in the
  emulator consumes it. FW89's watchdog service can be checked only in a `--trace-io GPIO` log.
- **Power-off:** holding END powers nothing off. The EL71 changes the watchdog toggle to 0.112 s
  and ends in an upside-down "Internal Bluetooth error!" dialog; the S75 drops the network and
  stays at idle.
- **Charger:** `PMIC_CHARGE_CONTROL` is a plain register; the S75 with
  `--accessory desktop-charger` shows no charging. The EL71 board has no charger accessory.
- **Backlight and LEDs:** the backlight fades to PWM 0 after about 23 s, the screenshots don't
  change.
- **Interrupts:** `PMIC_IRQ_STATUS_1/2` are read twice at boot (0) and never again; the model
  has no interrupt output.

### Battery ADC

Fixed from the board file for the whole run; both phones show one battery bar. See
[../emu-gaps/2026-12-06-battery-adc-fixed.md](../emu-gaps/2026-12-06-battery-adc-fixed.md).

### Headset detection

`--accessory headset-stereo` at boot: both phones show "Headset" and a headset icon at idle. On
the EL71, hot plugging works too:
`$E mon NAME qom-set /machine/peripheral/IO_CONNECTOR accessory headset-stereo` shows the same
within 5 s. The stock firmware detects the accessory through the connector's GPIO lines: in the
5 s after the plug event it accesses `GPIO_PIN11_AC_RX` … `GPIO_PIN15_AC_DCD` 65 times.
`headset-mono` at boot is detected the same way on the EL71.

About 15–20 s after start, or right after the hot plug, the stock firmware then hangs. This
happens with every accessory except `data-cable`, including `none`, so it is not a headset
problem: [../emu-gaps/2026-12-06-sleep-stall-without-data-cable.md](../emu-gaps/2026-12-06-sleep-stall-without-data-cable.md).
Headset audio could therefore not be captured with the stock firmware.

### EL71 slider

A fixed board input (`OPEN_CLOSE_SW2 = 1`); the stock firmware reads SW2 high and SW1 low.
Nothing can change it at run time:
[../emu-gaps/2026-12-06-el71-slider-fixed.md](../emu-gaps/2026-12-06-el71-slider-fixed.md).

### END held at startup

Both boards define only the `ONLINE` scenario: `emu.log` shows `Startup: ONLINE (5 s)`,
`activated` and, 5 s later, `deactivated`. END is a `key-switch` on the PMIC's ON_OFF input,
which drives `KP_IN0`. `--startup OFFLINE` stops the emulator on both phones ("'OFFLINE' is
required"), and the driver reports it: `emu.py: emulator exited: … 'OFFLINE' is required`. FW89
must therefore always cope with END held for the first 5 s
([emulator.md](emulator.md#behaviour-fw89-must-expect)), and a start without END (as after
plugging in a charger) can't be tested (PMIC gap).

### Card detect

Modelled: the `sd-slot` drives `MMC_CD` (GPIO pin 77) low with a card and high without, and the
`inserted` property changes it at run time:

```sh
$E mon NAME xp /1wx 0xF4300154                                   # 0x00008100: DATA low, card in
$E mon NAME qom-set /machine/peripheral/SD_SLOT inserted false
$E mon NAME xp /1wx 0xF4300154                                   # 0x00008300: DATA high, no card
$E mon NAME qom-set /machine/peripheral/SD_SLOT inserted true
```

The stock firmware of both phones configures pin 77 as an input at 0.13 s and never reads it.
The stock EL71 notices a removed card only at the next access ("Data lost! Use option 'Eject
card'.") and doesn't mount it again after reinsertion. Without a card the slot is empty; with
`--sdcard` a card is present from power-on.

### RTC base time

The RTC counter starts at the host's UTC time in Unix seconds when QEMU starts
(`qemu/hw/arm/pmb887x/rtc.c`, `rtc_init_datetime`). Trace evidence: EL71 `RTC_CNT` =
0x6B1589DD = 1796573661 at 0.83 s, driver start mark 1796573661.014; S75 0x6B158CE3 =
1796574435, start mark 1796574435.804. The phone adds its own time-zone setting: the EL71v45 flash
shows UTC+2, the S75v40 flash UTC+3. QEMU's `-rtc` option works for a fixed clock:
`$E start … -- -rtc base=2025-01-01T12:00:00` shows 01.01.2025 15:00 on the S75.

## ESN

- **Stock flashes:** neither `EL71v45.bin` nor `S75v40lg1.bin` has a sidecar. The first start
  lets the emulator search; it took under a second for both (`Recovered ESN 16DC75A9 … in 0 s`,
  S75 `12345678`). The driver keeps the sidecar in `build/cache/esn/<sha256>.esn` and passes its
  ESN and IMEI on later starts.
- **Flashes whose firmware slot was replaced: the search does not run.** The emulator identifies
  a Siemens flash by the model and vendor records at 0x8FC70 and 0x8FC80
  (`src/siemens/fullflash.cpp`), which lie in the firmware slot. With those 32 bytes blanked on a
  copy of EL71v45 the emulator logs `Can't recover ESN: unknown fullflash` and falls back to its
  default ESN 12345678 / IMEI 490154203237518. A sidecar next to such a flash is ignored, because
  the cache is consulted only after identification.
- **What the OTP matters for:** the same blanked copy boots to idle when the right ESN/IMEI are
  given (`--siemens-esn 16DC75A9 --siemens-imei 358941005120442`). The intact EL71v45 with the
  default ESN stays black, with the CPU in firmware code (PC A04D1ECC–A04D1ED4 after 15 s): the
  bootcore starts the firmware regardless, and the *stock firmware* stops on the mismatch. So an
  FW89 flash boots without any ESN, unless FW89 reads OTP data; T1.3 will see the first one.
- **Driver rule:** to keep the OTP identical to the phone's, tools that build a flash copy the
  base's sidecar next to it (`emu.py esn BASE --device D --out FLASH.esn`), and the driver passes
  its ESN and IMEI explicitly.
