# RTC

## Summary

The PMB8876's RTC (0xF4700000) keeps the time while the phone is off. The stock firmware uses it
as one linear counter: `CNT` counts seconds since 1970-01-01 UTC, clocked from the 32 kHz
oscillator through the prescaler and `T14`. Its shell registers are reached only with the RTC
interface enabled (`SCU_RTCIF` = 0xAA), and `CNT`/`CON` only with the synchronous clock selected
(`CTRL.CLK_SEL`) and `CON.ACCPOS` set. `ALARM` doubles as a marker of whether the time was ever set.
FW89 runs the same sequences (`hal/src/rtc/rtc.c`, `platform/rtc/rtc_time.c`) and makes the counter
NuttX's `CLOCK_REALTIME` (`os/nuttx/arch/pmb887x/pmb887x_rtc.c`, `CONFIG_RTC`):
`clock_initialize()` reads it once at start, `clock_settime()` writes it.

Trace names: "stock trace" is the stock EL71 firmware in the emulator with
`--trace-io 'PMIC,GPIO,ADC,RTC,KEYPAD' --trace-time` (as in
[../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md)).

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | Registers: CLC 0x00, ID 0x08, CTRL 0x10, CON 0x14, T14 0x18, CNT 0x1C, REL 0x20, ISNC 0x24, ISNRC 0x28, ALARM 0x2C. CTRL: RTCOUTEN 0, RTCINT 1, CLK32KEN 2, PU32K 3, CLK_SEL 4, CLR_RTCINT 8, RTCBAD 9, CLR_RTCBAD 10. CON: RUN 0, PRE 1, T14DEC 2, T14INC 3, ACCPOS 15. | PMB8876 | bsp `lib/gen/pmb8876_regs.h` (RTC_*) | from stock code (register map) |
| 2 | Early start (stock trace 0.136 s): `RTC_CLC` = 0x100; `SCU_RTCIF` = 0xAA; read `CTRL`; if `RTCBAD` is set, or `PU32K` and `CLK32KEN` are not both set: `CTRL` = 0x08 (PU32K only) and note the time; `SCU_RTCIF` = 0. | el71 | Ghidra /es89/EL71 FUN_a04d15dc (called at A04AEA50); stock trace | from stock code; verified (emulated) |
| 3 | 700 ms after `PU32K`, the stock sets `CLK32KEN`: `SCU_RTCIF` = 0xAA, `CTRL` \|= CLK32KEN written twice, `SCU_RTCIF` = 0 (stock trace 0.833 s). The wait is a timer message, not a busy loop. | el71 | Ghidra /es89/EL71 FUN_a04af270 (wait), FUN_a04d1698 (enable); stock trace | from stock code; verified (emulated) |
| 4 | Status check: `SCU_RTCIF` = 0xAA, read `CLC` and `CTRL`, `SCU_RTCIF` = 0. `CLC.DISS` set: module off; `RTCBAD`: bad; not `PU32K` and `CLK32KEN`: no clock; else fine. | el71 | Ghidra /es89/EL71 FUN_a057bd50 | from stock code |
| 5 | Access open: `SCU_RTCIF` = 0xAA; `CTRL` \|= CLK_SEL (written twice); check `CLK_SEL` reads back; wait 0x3E (≈62 µs); check `CON.ACCPOS`. Close: `CTRL` &= ~CLK_SEL (twice); `SCU_RTCIF` = 0. | el71 | Ghidra /es89/EL71 FUN_a057b980 (argument 2 open, 1 close) | from stock code |
| 6 | Validity: `CON.RUN` clear → invalid; `T14` reload field ≠ 0xF000 → invalid; `ALARM` = 0xFFFFADAD → valid but never set; otherwise valid and set. | el71 | Ghidra /es89/EL71 FUN_a057bc58 | from stock code |
| 7 | Counter reset: `CON` &= ~RUN; `CON` = PRE; `T14` = 0xF000F000; `CNT` = value; `REL` = 0; `ALARM` = 0xFFFFADAD ("never set"); `ISNC` = `ISNRC` = 0; `CTRL` \|= CLK_SEL \| CLR_RTCINT \| CLR_RTCBAD (0x510, twice); then, unless `RTCBAD` is still set, `CON` \|= RUN. | el71 | Ghidra /es89/EL71 rtc_linear_counter_initialize A057BAF4 | from stock code |
| 8 | Read: status not fine → reset the counter; invalid → reset it; then `CON` &= ~RUN, read `CNT`, `CON` \|= RUN; close. | el71 | Ghidra /es89/EL71 rtc_linear_counter_get A057BD9C | from stock code |
| 9 | Write: open; `CON` &= ~RUN; `CNT` = value; `CON` \|= RUN; if the never-set marker is there, `ALARM` = 0xFFFFAD00 ("set"); close. | el71 | Ghidra /es89/EL71 rtc_linear_counter_set A057BC9C | from stock code |
| 10 | At start the stock replaces an invalid or never-set time with a default date (2006) before reading the counter. FW89 uses 2026-12-06 00:00 UTC (`HAL_RTC_DEFAULT_TIME`, NuttX's `CONFIG_START_*`). | el71 | Ghidra /es89/EL71 rtc_service_initialize A04F9FEC | from stock code |
| 11 | `T14` = 0xF000 reload with `PRE` gives one `CNT` step per second: the HAL test reads 2 steps in 2.1 s of STM time on both phones. | el71, s75 | `test/hal/suites/rtc.c` in the emulator | verified (emulated) |
| 12 | The emulator seeds `CNT` with the host's time (Unix seconds, UTC), `CON` = RUN \| PRE, `T14` reload 0xF000, `ALARM` = 0xFFFFFFFF and `CTRL` = 0 at every start and every system reset, so a time set by the firmware doesn't survive a reset there, and FW89's start always runs the 700 ms oscillator wait. | el71, s75 | `qemu/hw/arm/pmb887x/rtc.c`; `test/emu/power_test.py` | verified (emulated); emulator gap [../emu-gaps/2026-12-06-rtc-reseeded-at-reset.md](../emu-gaps/2026-12-06-rtc-reseeded-at-reset.md) |
| 13 | **The S66 stock's first step is fact 2's:** `rtc_start_32k_osc` (A0B20114) writes `RTC_CLC` = 0x100 and `SCU_RTCIF` (SCU + 0x64) = 0xAA, reads `CTRL`, and when `RTCBAD` (0x200) is set or `PU32K` and `CLK32KEN` are not both set writes `CTRL` = 0x08 twice and stores the time (A175C010) at A847C06C; then `SCU_RTCIF` = 0. `rtc_32k_osc_elapsed` (A0B20184) returns 0 when no start was stored, else the time since it: the stock's wait before the second step, which wasn't located in the S66. | s66 | S66 Ghidra (named 2026-12-17) A0B20114-A0B20180, A0B20184-A0B201B8, literals A0B201BC-A0B201D4 | from stock code |
| 14 | **The SGOLD keypad scanner needs the 32 kHz clock.** Owner's S66 after battery pulls (2026-12-17): `RTC_CTRL` read 0 (`CLC` 3); pressing keys changed the KP_IN levels on GPIO 0-4, but `KEYPAD_ISR` stayed 0, no keypad interrupt came and `KEYPAD_PORT` stayed all ones, with `KEYPAD_CON` 0101 and the interrupt sources set as in runs where keys worked. With `PU32K`, 700 ms, `CLK32KEN` (`CTRL` 0x0C) before the keypad's setup, every key was reported, press, release and long. That the scanner's timing comes from this clock is an inference from the result and the 10 ms units of `KEYPAD_CON`. | s66 | owner's logs `s66-keyed-old.log` (no clock), `s66-rtc.log` (DIAG a6383ea) | verified (hardware) |
| 15 | The clock bits are on the RTC's supply: they survive while the battery is in and the stock (or FW89) once set them. Until 2026-12-17 no SGOLD build touched the RTC, so FW89's keys worked on the S66 only after a stock run. The emulator's keypad scans without the clock ([../emu-gaps/2026-12-17-keypad-without-32k.md](../emu-gaps/2026-12-17-keypad-without-32k.md)). | s66 | facts 13-14; `os/nuttx/arch/pmb887x/Make.defs` before 2026-12-17 | verified (hardware) |

## Sequence (FW89)

1. `up_rtc_initialize()` (NuttX `clock_initialize()`, interrupts still off): fact 2; if the
   oscillator was off, busy-wait 700 ms serving the PMIC watchdog (`hal_pmic_wdt_poll()`), then
   fact 3. The stock waits asynchronously; FW89 waits in place because NuttX reads the time right
   after. It costs 700 ms of start-up only after the RTC lost power (and at every emulator start).
2. Read the time (fact 8): `CLOCK_REALTIME` starts there. A reset (facts 7 and 10) shows as state
   "reset" in `fw89 power-info`; never set since as "not-set".
3. `clock_settime(CLOCK_REALTIME)` → `up_rtc_settime()` → fact 9.

On the SGOLD (S66 and the other R65 boards) there is no `CONFIG_RTC` yet: `board_late_initialize()`
runs steps 1's two writes with the same wait just before the keypad (facts 13-15) and prints
`rtc: 32 kHz clock started` or `running`; the time isn't read.

Every access runs with IRQs masked (about 70 µs). Nothing else in FW89 touches the RTC.

## Open questions

- Whether the stock adds the time zone into `CNT` or keeps UTC there. The emulator seeds UTC;
  FW89 keeps UTC and leaves time zones to the C library.
- The RTC alarm (switch-on at a time) is not used in v1.
