# S75: first hardware runs (2026-12-06)

## Summary

The owner ran FW89 for the first time on real hardware: the S75 (SW **v47**, PMIC **ST 0x25**,
RS-MMC card, FTDI **FT232R** cable), RAM boot only (D38), payloads from fw89-ramboot b0b82f2.
The boot ROM path, the preloader, SDRAM, FW89's take-over, the PMIC, the battery calibration and
the RAM-backed /data worked. Three things didn't, and FW89 now handles each:

| Seen | Cause | Change (branch fw89-hwrun1) |
|---|---|---|
| `Timeout, preloader is not responding.` at 921600 and (2 of 3) 460800 | the host library switches its rate before the FT232R has sent SET_SPEED; the preloader drops the broken request silently ([uart-boot.md](uart-boot.md) fact 17) | docs: 115200 without the host fix; with a 20 ms pause after `drain()` 460800, 614400 and 921600 work. Report for the bsp and @sie-js/serial |
| `dsp: refused: no DSP stream in the stock firmware at 0xa0cbf584` | v47 keeps the same stream at 0xA0CBE718; the overlay names v40's address | RAM boot searches the stock firmware for the accepted stream ([dsp-boot.md](dsp-boot.md) fact 23) |
| `display: ssd1286 id 0x0000, expected 0x1286`, `fw89_main: ui -110`, screen and backlight off | the first pixel DMA didn't complete within 1 s; the id read of 0 proves nothing (the stock never reads it) | the stock's panel strap instead of the id read, DIF IMSC as the bsp and stock set it, a register dump on a DMA timeout ([display.md](display.md) facts 39-44); cause still open |

Also: the PMIC's vendor doesn't change any stock write FW89 makes (the allow-list holds for ST
0x25, and RAM boot now writes the PMIC only for the two signatures it was traced for);
TURNOFF_REASON is a bit mask and is decoded like the stock now; the battery calibration was read
correctly.

## The runs

Owner's log (cable FT232R; the PL2303 one was broken), abridged:

```
$ ./s75.sh chipid   (115200)
SCU_MANID=1823
SCU_CHIPID=1B10
$ ./s75.sh bare     (115200)
FW89 b0b82f23 board=s75 hwid=400 cpu=104 sdram=16 ram-boot (flash read-only)
SDRAM OK 15
HB 1 ... HB 29 (and on; owner stopped it)
$ ./s75.sh fw89     (921600)
Connected via BSL
CPU detected: PMB8876
Timeout, preloader is not responding.
$ SPEED=460800 ./s75.sh fw89
Preloader ready
Loading payload: .../fw89-s75-debug.bin [siemens-s75] -> 0xB0000000 (2109088 bytes)
FW89 b0b82f23 board=s75 hwid=400 cpu=104 os=nuttx ram-boot (flash read-only)
pmic: id 0x25 (ST model 5 revision 4), last turn-off 0x4a unknown
charger: none at start, start reason none
power: battery calibration v1 gain 2987 offset 6419
data: /data littlefs in RAM, 1024 KiB
fw89_main: start board=s75 build=debug
storaged: card unusable -124 (cd low)
fw89_main: bus OK
dsp: refused: no DSP stream in the stock firmware at 0xa0cbf584
fw89_main: dsp -2
fw89_main: audiod -2
display: ssd1286 id 0x0000, expected 0x1286
fw89_main: ui -110
```

Later runs, reported by the coordinator: run 2 the same except `last turn-off 0x0a` and one
garbage byte after `ui -110`, then nothing; 460800 failed 2 of 3 times, 115200 never; with a
20 ms pause after `drain()` (a local change in /workspace/FW89-hw/bsp's node_modules) 460800,
614400 and 921600 loaded every time, 1228800 loaded but FW89's console was garbled; turn-off
values 0x12, 0x08 and 0x0a at the starts of runs 3 to 5. In run 5 (614400) the owner waited 30 s
after `ui -110`: no stray byte, and a short red-key press then did nothing (the stock firmware
didn't start), so FW89 was still running.

## Verified (hardware)

| # | Fact | Source |
|---|---|---|
| 1 | The owner's S75 is a non-secure PMB8876 (SCU_CHIPID 1B10, as emulated): the boot ROM takes the bsp's unsigned preloader. | chipid run; [uart-boot.md](uart-boot.md) fact 14 |
| 2 | FW89's bare payload runs: hardware ID 400, CPU 104 MHz, 16 MiB SDRAM, SDRAM test passed, heartbeats for at least 29 s, so the bare build's PM_WADOG serving keeps the PMIC on. | bare run |
| 3 | Speeds with the FT232R: 115200 always (no switch); 460800, 614400 and 921600 only with the 20 ms pause; 1228800 not usable (the FT232R makes 1.2 MBd, −2.3 %). The BG 0 + fractional-divider theory is refuted. | [uart-boot.md](uart-boot.md) facts 15-18 |
| 4 | Full FW89 starts from RAM boot on the S75 and runs its services up to the UI. | run 1 |
| 5 | PMIC IDENTIFICATION 0x25: ST Twigo4, model 5, revision 4. | [pmic.md](pmic.md) fact 3 |
| 6 | TURNOFF_REASON 0x4a, 0x0a, 0x12, 0x08, 0x0a at five starts: bit masks, often several bits at once. | [pmic.md](pmic.md) fact 21 |
| 7 | The battery calibration from EELITE block 67: gain 2987, offset 6419, as in the owner's v47 backup (and, unexpectedly, the S75v40 fullflash). | [battery.md](battery.md) fact 10 |
| 8 | No charger at start; /data mounted in RAM; the RS-MMC card unusable (−124 with card detect low: the MMC case of T3.4b, as expected). | run 1 |
| 9 | The S75 panel answered FW89's id read with 0x0000; the first pixel DMA then timed out; no picture, no backlight (the backlight is switched on only after the display started). | [display.md](display.md) fact 43 |
| 10 | No `pmic: refused` line: every PMIC write FW89 made was on the allow-list. | run 1 |
| 11 | With the UI failed, full FW89 kept the phone on for at least 30 s after `ui -110` (about the 30 s boot lease plus the PMIC's maximum), as the watchdog thread is meant to do. A wait of a few minutes would rule out the lease expiring just later. | run 5 |

## From stock code (and the owner's v47 backup)

- **PMIC vendor:** the stock S75 (v40, v47) and EL71 decode the PMIC type in one place; ST 0x05
  (type 3) and Dialog 0x85 (type 2) take the same code paths everywhere the allow-listed writes
  come from ([pmic.md](pmic.md) facts 16-19).
- **TURNOFF_REASON:** one bit per cause, decoded by the stock into its reason codes
  ([pmic.md](pmic.md) fact 20). Run 1's 0x4a is "by register" in the stock's terms, not
  "unknown".
- **DSP stream:** v47 has the 0801 stream byte for byte at 0xA0CBE718 (v40: 0xA0CBF584); the
  accepted SHA-256 covers it ([dsp-boot.md](dsp-boot.md) fact 23).
- **Panels:** the stock S75 knows four panels and picks one by a strap read on DIF_CS1 for its
  PCB type 0x20 ([display.md](display.md) facts 39-42). It never reads the panel's id.
- **Preloader:** it serves PM_WADOG only after a valid request, so after a lost SET_SPEED the
  PMIC switches the phone off a few seconds later ([uart-boot.md](uart-boot.md) fact 17).

## The owner's v47 backup in the emulator

A copy of the backup booted with `--device siemens-s75` reaches the idle screen like v40. Its
PMIC writes at boot and in idle are a subset of v40's, except the backlight fade (the owner's
settings: LIGHT_PWM1 06 → 38, dimmed to 18); its panel strap reads 000, so it logs "Unknown
display detected" and uses the SSD1286 ([../emu-gaps/2026-12-06-s75-panel-strap.md](../emu-gaps/2026-12-06-s75-panel-strap.md)).
So the emulated S75 behaves like the owner's phone as far as the emulator models it; it differs
in the PMIC part (Dialog 0x85, TURNOFF_REASON fixed at 0x20), the strap, the panel read, the
USART rates and the PMIC watchdog ([../emu-gaps/README.md](../emu-gaps/README.md)).

## Explanations asked for

- **`ui -110`:** −ETIMEDOUT from `hal_dif_write_pixels()`, the first full-screen clear in
  `display_init()`. The CPU-driven panel init before it worked (each byte waits for the bus), so
  the DMA side failed: no request, a stall, or a lost terminal-count interrupt. The next run's
  `dif: DMA timeout` lines tell which.
- **The garbage byte after `ui -110` in run 2:** FW89 prints nothing after that line unless a
  command is typed, and with the UI not started no watchdog client is registered, so the
  watchdog thread keeps serving and FW89 doesn't switch off (`services/init/src/fw89_main.c`,
  `ui/port/port_nuttx.c`, `platform/watchdog/watchdog.c`). Run 5 confirmed that on hardware
  (fact 11). A single broken byte is what the adapter sees when the phone's TX line glitches or
  collapses (cable or battery handled); it didn't come back and stays unexplained.
- **Turn-off 0x0a / 0x12 / 0x08:** in the stock's terms "by register", "undervoltage VBATT", "by
  register". The old payload printed 0x08 as "watchdog-max" by reading the raw byte as a reason
  code. On the S75 RAM-boot FW89 can't write POWER at all, so bit 3 isn't an FW89 switch-off
  request; what sets it, and whether the register collects bits until read, is open
  ([pmic.md](pmic.md) fact 21).

## Open questions

- Why the pixel DMA times out on hardware (the timeout dump), and whether the W2182 register
  set-up the stock does (display.md facts 15, 30) is needed for the panel.
- Which panel the owner's S75 has (the strap line).
- What bit 3 of TURNOFF_REASON ("by register" in the stock's terms) records on this phone.
- Whether the SET_SPEED fix goes into the bsp and @sie-js/serial
  ([../emu-gaps/2026-12-06-bsp-set-speed-unrecoverable.md](../emu-gaps/2026-12-06-bsp-set-speed-unrecoverable.md)).
