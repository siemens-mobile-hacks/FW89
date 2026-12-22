# SGOLD and SGOLD2 parity (D117)

Every difference between the SGOLD images (`sgold-full`, `sgold-full-ram`: image `sgold-132x176`
for the S66 and the other 15 R65 boards) and the SGOLD2 images (`fw89`, `fw89-debug`, `fw89-ram`,
`fw89-ram-debug`: EL71, E71, S75, S68), with its status. D117: the SGOLD images get everything the
hardware and its stock allow; an exception names its reason here.

Status:

- **equal**: the same on both (made equal on this branch where it says so);
- **exception**: the SGOLD hardware or stock rules it out, reason given;
- **pending (branch)**: an active branch owns it;
- **plan**: open, no branch owns it; the plan follows the table.

S2 = SGOLD2, S1 = SGOLD. Inventory of 2026-12-18 at main 37cb58c5 plus fw89-var (D113).

## A. Build, images, configs

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| A1 | Debug image | release and debug, flash and RAM | release and debug on flash (`--board sgold-132x176 --debug`), the RAM image release only | **equal** on flash (2026-12-22): since the apps are packages the debug text takes 3.1 of the code window's 5.75 MB. The RAM image has no room (8 MiB for everything) |
| A2 | RAM image per phone | `--ram` for every SGOLD2 board | the shared SGOLD RAM image: S66, S65, **SL65** (this branch: hal_s66_ram_ready accepts it; other phones read-only storage) | plan P2 for the other 13 boards |
| A3 | Telephony fragment (GSM L1, event/timer fd, DNS) | yes | no | pending (fw89-siegsm-port): no PMB8875 layer 1 yet |
| A4 | BT PAN, 2 TUNs, Dropbear, software AES (pan.defconfig) | yes | no | plan P3 (with Bluetooth, B21) |
| A5 | NSH library (shell.defconfig) | yes | debug image | **equal** in debug |
| A6 | Stack overflow guard (`STACK_COLORATION`, `STACKCHECK_MARGIN`) | yes | was no | **equal** (this branch) |
| A7 | Entropy pool and seed (`CRYPTO_RANDOM_POOL`, `BOARD_INITRNGSEED`) behind /dev/urandom | yes (CONFIG_CRYPTO from pan.defconfig) | was xorshift128, no seed | **equal** (this branch: CONFIG_CRYPTO; seed from the STM, the RTC and, on flash images, the S66/S65 battery converter) |
| A8 | RAM image paging pool (ram.defconfig, MM_REGIONS=2) | yes | no | pending (fw89-s66-card2): card paging |
| A9 | Boot FIQ self-test | off | on | **exception**: a diagnostic of the SGOLD bring-up, harmless; kept |
| A10 | `SCHED_CPULOAD_SYSCLK` | debug only | debug only | **equal** |
| A11 | Fast memset `LIBC_MEMSET_OPTSPEED` | yes | no | plan P4 (measure first: no reason recorded) |
| A12 | DSP stream bundle, build-checked | every phone | S66 only, optional | pending (fw89-packages, D111) |
| A13 | Install outputs per phone | kit per phone | S66 Flasher zip; **private buffers for every verified layout-A phone** (this branch: S65, SL65, CX65, CX70, M65) | plan P5 for layouts B |
| A14 | `CONFIG_FW89_BOARD` / image id | the image name | `"s66"` for the 16-board image | plan P6 (cosmetic) |
| A15 | Board descriptor fields (gpio, pmic, dsp, audio, adc, battery curve, charge, regions, stock_ffs, exit, pmic_stock, card detect) | full | R65 subset | pending (fw89-s66-charge for battery/charge); the rest by feature as below |
| A16 | Kconfig `FW89_PANEL_*` emitted (`FW89_CRASHLOG_*` removed with flash map 5, D136) | yes | no | **equal in effect**: nothing reads them |

## B. Services started

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| B17 | storaged order | before the bus check | after `ui_start` | **exception**: the card sits behind the display bridge |
| B18 | Storage-setup screen | none | when the stock FFS is unknown (D110) | **exception**: stock FFS |
| B19 | powerd | full | `sgold_powerd` (none in the RAM image) | pending (fw89-s66-charge) |
| B20 | Charge-only start | yes | no | pending (fw89-s66-charge) |
| B21 | Bluetooth service and SDK | yes | not built, Settings row hidden | plan P3 |
| B22 | Telephony, Messages, SIM menu, cellmon, developer app | yes | no | pending (fw89-siegsm-port) |
| B23 | DSP start in the RAM image | at start | at the first sound | **exception**: keeps the cable clock |
| B24 | RAM image apps (terminal, video, browser, Vorbis/FLAC) | full | reduced | pending (fw89-packages: apps areas) |
| B25 | Crash/EXIT writer | yes | **yes** (this branch: crash log sector, [hw/sgold-flash.md](hw/sgold-flash.md#crash-log)) | **equal** |
| B26 | Crash beep at a panic | yes | no | **exception** for now: the D1094 PMIC's beeper isn't driven by FW89 yet; plan P7 |
| B27 | Turn-off record from the PMIC's reason | yes | no record | pending (fw89-s66-charge: `pmic_boot_info` on SGOLD, C33) |

## C. powerd

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| C28 | Charging state machine, regulator, faults, history | yes | none | pending (fw89-s66-charge) |
| C29 | `powerd-charge.log` | yes | none | pending (fw89-s66-charge) |
| C30 | Gauge with board curve | yes | S66/S65 calibration | pending (fw89-s66-charge) |
| C31 | Low/empty alerts, automatic switch-off | yes | none | pending (fw89-s66-charge) |
| C32 | Start mode, offline charge, battery-low switch-off | yes | always normal | pending (fw89-s66-charge) |
| C33 | Start/turn-off reason (`pmic_boot_info`) | yes | none | pending (fw89-s66-charge) |
| C34 | Board temperature | yes | none | pending (fw89-s66-charge) |
| C35 | DSP clock gating with the screen off | yes | none | plan P8 (after fw89-audio-dsp2) |
| C36 | powerd watchdog heartbeat | yes | was none | **equal** (this branch) |
| C37 | Restart | yes | "unavailable" (`-ENOTSUP`) | plan P9: the SGOLD restart sequence isn't qualified (only the off sequence on S66); restart_test.py follows it |
| C38 | Switch-off steps (EVT_SHUTDOWN, audiod stop, radios) | yes | flush and sync | plan P10 (small after B21/B22) |
| C39 | powerd debug fakes | debug | none | open: SGOLD's powerd (`sgold_powerd.c`) has none yet |
| C40 | Backlight, dim, autolock, brightness | shared | shared | **equal** |

## D. CPU and clocks

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| D41 | Clock cap and levels | 208 default; 208/104/52 | 104 default; 208 by a 30 s trial | **exception**: PMB8875 rated for 125 MHz; 208 only after the trial |
| D42 | RAM image governor | yes | fixed cable clock | **exception**: the cable boot keeps its clock (sgold-startup.md) |

## E. Debug and console

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| E43 | Every `fw89 …` command, the NSH shell, in-UI console, test hooks, demo apps | debug images | the debug image, without the commands for SGOLD2's own chips (DSP, W2182, PMIC audit, NOR statistics, Bluetooth, Jazelle), `restart` and telephony; `cell-scan` instead | **equal in effect**; the SGOLD tests still inject faults through the emulator's gdb server (test/emu/logs_test.py) |
| E44 | Per-key "sgold: KEY" and "ui-stats:" lines | — | yes | pending (fw89-test-health: the tests' sync line) |
| E45 | Boot banner IMEI line | yes | was no | **equal** (this branch) |

## F. Logs

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| F46 | dmesg ring and writer | yes | yes (D113) | **equal** (fw89-var) |
| F47 | Charge log, EXIT crash logs | yes | crash logs yes | crash logs **equal** (B25); charge log pending (fw89-s66-charge) |

## G. Watchdog, memory, MMU, paging

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| G48 | Watchdog heartbeats | powerd and UI | **powerd and UI** | **equal** (this branch, C36) |
| G49 | Demand paging from the card (D89) | RAM images | none | pending (fw89-s66-card2) |
| G50 | Flash write protection map | code read-only, data writable | mixed map, stock windows uncached and writable | **exception**: the stock volumes lie between code banks; the NOR guard (hal_cfi_writable) still refuses everything outside them |
| G51 | RAM image allow-list and image check | `pmic_allow.c`, `imgcheck.c` | S66 image check, PMIC light checks | plan P2 (with the RAM boards) |

## H. Display, graphics, input

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| H52 | Display path (DMA, SRAM row buffers, DMA2D) | yes | synchronous bridge transfers | pending (fw89-video) |
| H53 | Panel variants, side keys (C65/C72/CF75 controllers, CX75/M75/CF75 side keys) | — | missing | plan P11 |
| H54 | Key roles | play/music/camera/ptt/slider | R65 roles, SK65 slider | **exception**: the phones' keys |
| H55 | Power menu items Restart, GSM | work | "unavailable", GSM fails | pending (fw89-siegsm-port for GSM); Restart plan P9 |

## I. Audio and DSP

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| I56 | Output path | DSP PCM, speaker and headset, PMIC volume, SRT ringer | S66 DSP 0602 mono IMA; no sound on the other 15 | pending (fw89-audio-dsp2) |
| I57 | Headset detection | yes | none, setting still shown | plan P12 |
| I58 | DSP decoders | yes | none | pending (fw89-audio-dsp2) |
| I59 | MIDI | DSP synth | ARM synth | pending (fw89-s66-midi) |
| I60 | Helix MP3/AAC | yes | Helix, mono (doc/audiod.md) | **equal** |
| I61 | Key click | PMIC | SGOLD PMIC | **equal** |

## J. Storage and card

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| J62 | /data | FW89 FFS_0 region | stock FFS (or the S66 pool, or tmpfs per D110) | **exception**: the stock's volumes |
| J63 | Card | SD/SDHC read-write | S1D13716 boards, MMC, read-only | pending (fw89-s66-card2) |

## K. Java, network, other

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| K64 | Jazelle | DBX | software interpreter | pending (fw89-j2me) |
| K65 | TLS certificate dates | checked once the RTC is set | never | **equal** (this branch: the RTC landed in 390cb500) |
| K66 | Network (GPRS, BT PAN, httpd) | yes | loopback | pending (fw89-siegsm-port); PAN plan P3 |
| K67 | OBEX/AT on the UART | tested | AT, `AT+IPR`, a session and sieobex push/pull tested (obex_speed_test, D128, D129); the rest untested | pending (fw89-test-health) |
| K67a | Speed back to 115200 on a cable change (D128) | accessory lines | not yet: no SGOLD accessory lines (P12); the 3 s rule and `+++` bring it back | **exception** until P12 |
| K68 | Video | app | app, ARM path | pending (fw89-video) |
| K69 | RTC | yes | yes | **equal** |

## L. Tests

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| L70 | `scripts/check.sh` default coverage | el71 s75 s68 | s66/s65 only with `CHECK_BOARDS`, SGOLD tests by name | pending (fw89-test-health) |
| L71 | SGOLD2-only tests (logs, restart, power, keylog, … ) | — | — | logs_test.py now runs on s66 and s65 (this branch); restart_test.py follows C37; the rest follow A1 or the owning branch |

## M. Logging and privacy

| # | Difference | S2 | S1 | Status |
|---|------------|----|----|--------|
| M72 | Key names in dmesg.log | not logged | every key | pending (fw89-test-health, with E44) |

## Plans for the open items

- **P1 debug image:** done for flash (2026-12-22, `test/emu/sgold_console.py`). A `restart` command
  needs a restart on SGOLD first.
- **P2 RAM image per board (A2, G51).** For each layout-A and B board: its hwid in
  hal_s66_ram_ready, its cable timing, read-only stock volumes; the S66 image check generalised.
- **P3 Bluetooth and PAN (A4, B21, K66).** Needs the S66/SK65 Bluetooth hardware facts first.
- **P4 fast memset (A11).** Benchmark on the S66 in the emulator, then remove the guard in
  `scripts/Make.defs`.
- **P5 layout-B kits (A13).** R65 descriptor checks exist for c75/cx75/m75/sk65; add their
  bootcore hook check, layout-B crash log handling (7E0000 holds stock code there: the install
  erases it and the undo restores it) and an owner's backup to test with.
- **P6 image id (A14).** Name the image `sgold-132x176` in the header and kits.
- **P7 crash beep (B26).** The D1094's beeper registers from the stock (as backlight.md), then
  `hal_pmic_crash_beep` on SGOLD.
- **P8 DSP clock gating (C35).** After fw89-audio-dsp2 settles the PMB8875 DSP start/stop.
- **P9 restart (C37, H55).** Find the stock's restart sequence on SGOLD (tools/re), qualify it in
  the emulator and on the S66, then extend restart_test.py.
- **P10 switch-off steps (C38).** Shared `powerd_off` steps once B21/B22 exist on SGOLD.
- **P11 panel variants and side keys (H53).** sgold-port.md open items 2-3.
- **P12 headset detection (I57).** The PMB8875 accessory line, or hide the setting until then.
