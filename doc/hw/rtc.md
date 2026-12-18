# RTC

## Summary

The PMB8876's RTC (0xF4700000) keeps the time while the phone is off. The stock firmware uses it
as one linear counter: `CNT` counts seconds since 1970-01-01 UTC, clocked from the 32 kHz
oscillator through the prescaler and `T14`. Its shell registers are reached only with the RTC
interface enabled (`SCU_RTCIF` = 0xAA), and `CNT`/`CON` only with the synchronous clock selected
(`CTRL.CLK_SEL`) and `CON.ACCPOS` set. `ALARM` doubles as a marker of whether the time was ever set.
FW89 runs the same sequences (`hal/src/rtc/rtc.c`, `platform/rtc/rtc_time.c`) and makes the counter
NuttX's `CLOCK_REALTIME` (`os/nuttx/arch/pmb887x/pmb887x_rtc.c`, `CONFIG_RTC`):
`clock_initialize()` reads it once at start, `clock_settime()` writes it. The PMB8875 (SGOLD: S66
and the other R65 boards) has the same RTC, and the S66 and S65 stocks the same driver (facts 16-24), so every
FW89 image does this.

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
| 12 | Up to pmb887x-emu 94f78e70aa the emulator seeded `CNT` with the host's time and set `CTRL` = 0 and `ALARM` = 0xFFFFFFFF at every start and system reset, so a set time never survived a reset there. Since 2f6ddc8e2e (qemu 8016c441f0) it seeds once (`CTRL` = PU32K \| CLK32KEN, `CON` = RUN \| PRE, `T14` reload 0xF000, `CNT` the host's Unix seconds, `ALARM` 0xFFFFFFFF), keeps those registers across system resets and answers them only with `SCU_RTCIF` = 0xAA; an SCU RTC reset clears them and sets RTCBAD. FW89 then starts with `running, time ok` and keeps a set time across a reset. | el71, s75, s66 | `qemu/hw/arm/pmb887x/rtc.c`; `test/emu/power_test.py`, `test/emu/sgold_rtc_test.py` | verified (emulated); emulator gaps [../emu-gaps/2026-12-06-rtc-reseeded-at-reset.md](../emu-gaps/2026-12-06-rtc-reseeded-at-reset.md), [../emu-gaps/2026-12-17-s66-rtc-reseeded-at-reset.md](../emu-gaps/2026-12-17-s66-rtc-reseeded-at-reset.md) (fixed) |
| 13 | **The S66 stock's first step is fact 2's:** `rtc_start_32k_osc` (A0B20114) writes `RTC_CLC` = 0x100 and `SCU_RTCIF` (SCU + 0x64) = 0xAA, reads `CTRL`, and when `RTCBAD` (0x200) is set or `PU32K` and `CLK32KEN` are not both set writes `CTRL` = 0x08 twice and stores the time (A175C010) at A847C06C; then `SCU_RTCIF` = 0. `rtc_32k_osc_elapsed` (A0B20184) returns 0 when no start was stored, else the time since it: the stock's wait before the second step, which wasn't located in the S66. | s66 | S66 Ghidra (named 2026-12-17) A0B20114-A0B20180, A0B20184-A0B201B8, literals A0B201BC-A0B201D4 | from stock code |
| 14 | **The SGOLD keypad scanner needs the 32 kHz clock.** Owner's S66 after battery pulls (2026-12-17): `RTC_CTRL` read 0 (`CLC` 3); pressing keys changed the KP_IN levels on GPIO 0-4, but `KEYPAD_ISR` stayed 0, no keypad interrupt came and `KEYPAD_PORT` stayed all ones, with `KEYPAD_CON` 0101 and the interrupt sources set as in runs where keys worked. With `PU32K`, 700 ms, `CLK32KEN` (`CTRL` 0x0C) before the keypad's setup, every key was reported, press, release and long. That the scanner's timing comes from this clock is an inference from the result and the 10 ms units of `KEYPAD_CON`. | s66 | owner's logs `s66-keyed-old.log` (no clock), `s66-rtc.log` (DIAG a6383ea) | verified (hardware) |
| 15 | The clock bits are on the RTC's supply: they survive while the battery is in and the stock (or FW89) once set them. Until 2026-12-17 no SGOLD build touched the RTC, so FW89's keys worked on the S66 only after a stock run. The emulator's keypad scans without the clock ([../emu-gaps/2026-12-17-keypad-without-32k.md](../emu-gaps/2026-12-17-keypad-without-32k.md)). | s66 | facts 13-14; `os/nuttx/arch/pmb887x/Make.defs` before 2026-12-17 | verified (hardware) |
| 16 | **The S66 RTC driver is the EL71's, function for function.** `rtc_access` A0B1FB1C is fact 5 (2 opens, 1 closes; sets the "open" flag at A847C068). `rtc_status` A0B1FDA0 is fact 4. `rtc_linear_counter_validate` A0B1FCDC is fact 6 (`RUN` clear: 4, `T14` reload ≠ 0xF000: 0xB, `ALARM` = 0xFFFFADAD: 1, else 0). `rtc_linear_counter_initialize` A0B1FBF0 is fact 7. `rtc_linear_counter_set` A0B1FD20 is fact 9. `rtc_linear_counter_get` A0B1FDEC is fact 8. `rtc_enable_32k_clock` A0B201E8 is fact 3's write. Literal pool A0B201BC-A0B201DF: SCU F4400000, RTC F4700000, `T14` 0xF000F000, never-set 0xFFFFADAD, set 0xFFFFAD00, lock A847EAF4. | s66 | S66 Ghidra (named 2026-12-17) A0B1FB1C-A0B20230, literals A0B201BC-A0B201DF | from stock code |
| 17 | **RTCBAD is cleared only by the counter reset** (fact 7's `CTRL` \|= 0x510), and the S66 stock reaches that reset only through the read path: `rtc_linear_counter_get` resets with `CNT` = 0 when the status isn't fine (RTCBAD, no clock) and with `CNT` = 0x15180 (1970-01-02) when the counter is invalid. Fact 2's oscillator start writes `CTRL` = 0x08 and doesn't clear RTCBAD. A firmware that runs facts 2-3 but never reads the counter keeps RTCBAD, so the oscillator check fails and restarts it at every start. | s66, el71 | A0B1FDEC, A0B1FBF0, A0B20114; fact 13 | from stock code |
| 18 | **S66 start order:** the task-init message 0 handler (A1371BE0, call at A1371C2C) runs `rtc_start_32k_osc` (fact 13). The RTC task's message 0 (`rtc_task_message` A11BCAD8) checks `rtc_32k_osc_elapsed`. If the oscillator was started now, it arms a timer (A11BC9E4: 500 less the time already elapsed, in `rtc_32k_osc_elapsed`'s ticks divided by 1000; the tick unit isn't confirmed, so FW89 keeps the EL71's 700 ms). Otherwise, and when the timer fires, `rtc_32k_ready` A11BC994 runs `rtc_enable_32k_clock` A0B201E8 (`CTRL` \|= CLK32KEN), then `rtc_service_initialize` A15CA46C, then the alarm check (`rtc_alarm_status` A0B1FF68 via A15CA510; a fired alarm is cleared by `rtc_alarm_clear` A0B20094). | s66 | S66 Ghidra A1371BE0, A11BCAD8, A11BC9E4, A11BC994, A15CA510; literals A11BCA84-A11BCAA3 | from stock code |
| 19 | **S66 service start** (`rtc_service_initialize` A15CA46C): `rtc_linear_counter_check` A0B1FEBC (status, then validate under the open access) non-zero, which covers bad, no clock, invalid and never set: convert 2004-04-01 00:00:00 to seconds and reset the counter to it (`rtc_linear_counter_reset` A0B1FC5C, fact 7 with the lock). Then `rtc_linear_counter_get`, keeping the value at A8475E3C + 4, and set the service's "started" flag (+ 8). The default is 2004 where the EL71's is 2006 (fact 10). FW89 keeps its own `HAL_RTC_DEFAULT_TIME`. | s66 | A15CA46C, A0B1FEBC, A0B1FC5C; data A15CA68C = A8475E3C | from stock code |
| 20 | **Set and read time:** `rtc_service_set_time` A15CA288 converts the date (`rtc_datetime_to_seconds` A10BD164) and writes it with `rtc_linear_counter_set` (fact 9: `CNT`, and `ALARM` 0xFFFFADAD → 0xFFFFAD00). `rtc_service_get_time` A15CA300 reads with `rtc_linear_counter_get` and converts back (`rtc_seconds_to_datetime` A10BD2E0). Neither writes EEPROM or the FFS. The time lives only in the RTC's `CNT`. | s66 | A15CA288, A15CA300, A10BD164, A10BD2E0 | from stock code |
| 21 | `rtc_datetime_to_seconds` counts seconds since 1970-01-01 00:00 (year base 0x7B2, 365-day years plus leap days; literals A10BD4B0 = 1970, A10BD4B4 = 365) for whatever date the caller passes. The RTC layer adds no time zone. Whether the S66's clock UI passes local time or UTC wasn't traced (open question below). | s66 | A10BD164, literals A10BD4B0-A10BD4C3 | from stock code |
| 22 | **Owner's S66 RTC after battery pulls (2026-12-17, RAM boot of DIAG a6383ea):** `CLC` = 3, `CTRL` = 0, so RTCBAD was clear. These are the reset values: the RTC's domain had been power-on reset, not left inconsistent. After FW89's two steps: `CLC` = 0x100, `CTRL` = 0x0C. | s66 | owner's log `s66-rtc.log` | verified (hardware) |
| 23 | **Why the S66 lost the time under FW89 (main up to 232fa55d):** the SGOLD configurations had `CONFIG_RTC` off. FW89 ran only facts 2-3 (the `rtc: 32 kHz clock` line) and never read or wrote the counter. `CLOCK_REALTIME` started at NuttX's `CONFIG_START_*` at every start, and the UI's `clock_settime()` changed only the OS clock. After a battery pull, RTCBAD (if set) was never cleared and `CON.RUN` was never set (fact 17). FW89's S66 switch-off sends the stock's single PMIC write (pmic-stock-writes.md, "S66 user-requested switch-off"), and nothing else in FW89 writes the RTC or `SCU_RST_REQ`'s RTC bit. Since 2026-12-17 the SGOLD images run the SGOLD2's path (Sequence below). | s66 | `os/nuttx/boards/pmb887x/configs/sgold-full/defconfig`, `Make.defs` before this change | from FW89 code |
| 24 | **The S65 stock (v50 and v58) has the S66's RTC code.** `tools/re/locate.py` of the S66 ranges finds (v58 address; v50 in brackets) the driver A0B1FB1C-A0B20114 at A125F454 [A125F5AC], 704/764 equal halfwords; `rtc_start_32k_osc` at A125FA4C [A125FBA4], 76/84; `rtc_enable_32k_clock` at A125FB20 [A125FC78], 32/36; the service A15CA288-A15CA510 at A1247820 [A124797C], 252 [260]/324; and `rtc_datetime_to_seconds` at A1284F68 [A12856A0], 400/422. The literal pool A125FAF4 [A125FC4C] holds the same values (SCU F4400000, RTC F4700000, 0xF000F000, 0xFFFFADAD, 0xFFFFAD00, 0x15180). Calls in v58 (`tools/re/arm_xref.py`): the oscillator start from task init at A122FF28; the CLK32KEN step at A122DBE4, then the service start (A1247A04) at A122DBE8, as in `rtc_32k_ready`; the counter read (A125F724) from the service's get-time (A12478D0) and its start (A1247A5C). Facts 16-21 hold for the S65. | s65 | S65v58 and S65 sw50 fullflashes, read only | from stock code |

## Sequence (FW89)

1. `up_rtc_initialize()` (NuttX `clock_initialize()`, interrupts still off): fact 2; if the
   oscillator was off, busy-wait 700 ms serving the PMIC watchdog (`hal_pmic_wdt_poll()`), then
   fact 3. The stock waits asynchronously; FW89 waits in place because NuttX reads the time right
   after. It costs 700 ms of start-up only after the RTC lost power.
2. Read the time (fact 8): `CLOCK_REALTIME` starts there. A reset (facts 7 and 10) shows as state
   "reset" in `fw89 power-info`; never set since as "not-set". The reset also clears RTCBAD
   (fact 17), so the next start finds the oscillator running.
3. `clock_settime(CLOCK_REALTIME)` → `up_rtc_settime()` → fact 9.

Every image runs these steps, the SGOLD's (`sgold-full`, flash and RAM boot) included since
2026-12-17 (fact 23). Step 1 comes before `board_late_initialize()` and so before the keypad
(facts 13-15). `board_late_initialize()` prints `rtc: 32 kHz clock started|running, time
ok|not-set|reset|none <seconds>` (the counter as read). The SGOLD diagnostic images (`sgold-shell`, `sgold-nsh`) have no
`CONFIG_RTC`: they run only step 1's writes, with the same wait, before the keypad, and print
`rtc: 32 kHz clock started|running`.

Every access runs with IRQs masked (about 70 µs). Nothing else in FW89 touches the RTC.
`test/host/hal/test_rtc.c` runs steps 1-3 on a register file that survives a restart, as the RTC
does with the battery in, with power loss and RTCBAD as well; `test/emu/sgold_rtc_test.py` sets
the date in the S66's Settings, resets the emulator and reads it back (fact 12); with `--ram` it
does the same from a RAM boot, booting the image over the cable again after the reset.

## Open questions

- Whether the stock adds the time zone into `CNT` or keeps UTC there. Neither stock's RTC layer
  adds a zone (fact 21); the emulator seeds UTC. FW89 keeps UTC and leaves time zones to the C
  library, so a phone switched between the stock and FW89 shows the zone's offset until the time
  is set again.
- The RTC alarm (switch-on at a time) is not used in v1.
