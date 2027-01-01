# RTC

## Summary

The PMB8876's RTC (0xF4700000) keeps the time while the phone is off. The stock firmware uses it as
one linear counter: `CNT` counts seconds since 1970-01-01 UTC, clocked from the 32 kHz oscillator
through the prescaler and `T14`. Its shell registers are reached only with the RTC interface enabled
(`SCU_RTCIF` = 0xAA), and `CNT`/`CON` only with the synchronous clock selected (`CTRL.CLK_SEL`) and
`CON.ACCPOS` set. One value of `ALARM` marks a time that was never set. FW89 runs the same
sequences (`hal/src/rtc/rtc.c`, `platform/rtc/rtc_time.c`) and makes the counter NuttX's
`CLOCK_REALTIME` (`os/nuttx/arch/pmb887x/pmb887x_rtc.c`, `CONFIG_RTC`): `clock_initialize()` reads
it once at start, `clock_settime()` writes it. The PMB8875 (SGOLD: S66 and the other R65 boards) has
the same RTC, and the S66 and S65 stocks the same driver (facts 16-24), so every FW89 image does
this.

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
| 12 | The emulator (pmb887x-emu 2f6ddc8e2e or later) seeds the RTC once (`CTRL` = PU32K \| CLK32KEN, `CON` = RUN \| PRE, `T14` reload 0xF000, `CNT` the host's Unix seconds, `ALARM` 0xFFFFFFFF), keeps those registers across system resets and answers them only with `SCU_RTCIF` = 0xAA; an SCU RTC reset clears them and sets RTCBAD. FW89 then starts with `running, time ok` and keeps a set time across a reset. | el71, s75, s66 | `qemu/hw/ifx/rtc/rtc.c`; `test/emu/power_test.py`, `test/emu/sgold_rtc_test.py` | verified (emulated) |
| 13 | **The S66 stock's first step is fact 2's:** `rtc_start_32k_osc` (A0B20114) writes `RTC_CLC` = 0x100 and `SCU_RTCIF` (SCU + 0x64) = 0xAA, reads `CTRL`, and when `RTCBAD` (0x200) is set or `PU32K` and `CLK32KEN` are not both set writes `CTRL` = 0x08 twice and stores the time (A175C010) at A847C06C; then `SCU_RTCIF` = 0. `rtc_32k_osc_elapsed` (A0B20184) returns 0 when no start was stored, else the time since it: the stock's wait before the second step, which wasn't located in the S66. | s66 | S66 Ghidra A0B20114-A0B20180, A0B20184-A0B201B8, literals A0B201BC-A0B201D4 | from stock code |
| 14 | **The SGOLD keypad scanner needs the 32 kHz clock.** Owner's S66 after battery pulls (2026-12-17): `RTC_CTRL` read 0 (`CLC` 3); pressing keys changed the KP_IN levels on GPIO 0-4, but `KEYPAD_ISR` stayed 0, no keypad interrupt came and `KEYPAD_PORT` stayed all ones, with `KEYPAD_CON` 0101 and the interrupt sources set as in runs where keys worked. With `PU32K`, 700 ms, `CLK32KEN` (`CTRL` 0x0C) before the keypad's setup, every key was reported, press, release and long. That the scanner's timing comes from this clock is an inference from the result and the 10 ms units of `KEYPAD_CON`. | s66 | owner's logs `s66-keyed-old.log` (no clock), `s66-rtc.log` (DIAG a6383ea) | verified (hardware) |
| 15 | The clock bits are on the RTC's supply: they survive while the battery is in and the stock (or FW89) once set them. A firmware that doesn't start the clock has working keys on the S66 only after a stock run. In the emulator a firmware that never starts the clock has working keys for two reasons: its keypad scans without the clock ([../emu-gaps/2026-12-17-keypad-without-32k.md](../emu-gaps/2026-12-17-keypad-without-32k.md)), and it starts with PU32K and CLK32KEN set (fact 12). | s66 | facts 13-14 | verified (hardware) |
| 16 | **The S66 RTC driver is the EL71's, function for function.** `rtc_access` A0B1FB1C is fact 5 (2 opens, 1 closes; sets the "open" flag at A847C068). `rtc_status` A0B1FDA0 is fact 4. `rtc_linear_counter_validate` A0B1FCDC is fact 6 (`RUN` clear: 4, `T14` reload ≠ 0xF000: 0xB, `ALARM` = 0xFFFFADAD: 1, else 0). `rtc_linear_counter_initialize` A0B1FBF0 is fact 7. `rtc_linear_counter_set` A0B1FD20 is fact 9. `rtc_linear_counter_get` A0B1FDEC is fact 8. `rtc_enable_32k_clock` A0B201E8 is fact 3's write. Literal pool A0B201BC-A0B201DF: SCU F4400000, RTC F4700000, `T14` 0xF000F000, never-set 0xFFFFADAD, set 0xFFFFAD00, lock A847EAF4. | s66 | S66 Ghidra A0B1FB1C-A0B20230, literals A0B201BC-A0B201DF | from stock code |
| 17 | **RTCBAD is cleared only by the counter reset** (fact 7's `CTRL` \|= 0x510), and the S66 stock reaches that reset only through the read path: `rtc_linear_counter_get` resets with `CNT` = 0 when the status isn't fine (RTCBAD, no clock) and with `CNT` = 0x15180 (1970-01-02) when the counter is invalid. Fact 2's oscillator start writes `CTRL` = 0x08 and doesn't clear RTCBAD. A firmware that runs facts 2-3 but never reads the counter keeps RTCBAD, so the oscillator check fails and restarts it at every start. | s66, el71 | A0B1FDEC, A0B1FBF0, A0B20114; fact 13 | from stock code |
| 18 | **S66 start order:** the task-init message 0 handler (A1371BE0, call at A1371C2C) runs `rtc_start_32k_osc` (fact 13). The RTC task's message 0 (`rtc_task_message` A11BCAD8) checks `rtc_32k_osc_elapsed`. If the oscillator was started now, it arms a timer (A11BC9E4: 500 less the time already elapsed, in `rtc_32k_osc_elapsed`'s ticks divided by 1000; the tick unit isn't confirmed, so FW89 keeps the EL71's 700 ms). Otherwise, and when the timer fires, `rtc_32k_ready` A11BC994 runs `rtc_enable_32k_clock` A0B201E8 (`CTRL` \|= CLK32KEN), then `rtc_service_initialize` A15CA46C, then the alarm check (`rtc_alarm_status` A0B1FF68 via A15CA510; a fired alarm is cleared by `rtc_alarm_clear` A0B20094). | s66 | S66 Ghidra A1371BE0, A11BCAD8, A11BC9E4, A11BC994, A15CA510; literals A11BCA84-A11BCAA3 | from stock code |
| 19 | **S66 service start** (`rtc_service_initialize` A15CA46C): `rtc_linear_counter_check` A0B1FEBC (status, then validate under the open access) non-zero, which covers bad, no clock, invalid and never set: convert 2004-04-01 00:00:00 to seconds and reset the counter to it (`rtc_linear_counter_reset` A0B1FC5C, fact 7 with the lock). Then `rtc_linear_counter_get`, keeping the value at A8475E3C + 4, and set the service's "started" flag (+ 8). The default is 2004 where the EL71's is 2006 (fact 10). FW89 keeps its own `HAL_RTC_DEFAULT_TIME`. | s66 | A15CA46C, A0B1FEBC, A0B1FC5C; data A15CA68C = A8475E3C | from stock code |
| 20 | **Set and read time:** `rtc_service_set_time` A15CA288 converts the date (`rtc_datetime_to_seconds` A10BD164) and writes it with `rtc_linear_counter_set` (fact 9: `CNT`, and `ALARM` 0xFFFFADAD → 0xFFFFAD00). `rtc_service_get_time` A15CA300 reads with `rtc_linear_counter_get` and converts back (`rtc_seconds_to_datetime` A10BD2E0). Neither writes EEPROM or the FFS. The time lives only in the RTC's `CNT`. | s66 | A15CA288, A15CA300, A10BD164, A10BD2E0 | from stock code |
| 21 | `rtc_datetime_to_seconds` counts seconds since 1970-01-01 00:00 (year base 0x7B2, 365-day years plus leap days; literals A10BD4B0 = 1970, A10BD4B4 = 365) for whatever date the caller passes. The RTC layer adds no time zone. Whether the S66's clock UI passes local time or UTC wasn't traced; the EL71 keeps UTC there ([alarm-stock.md](alarm-stock.md), fact 1). | s66 | A10BD164, literals A10BD4B0-A10BD4C3 | from stock code |
| 22 | **Owner's S66 RTC after battery pulls (RAM boot):** `CLC` = 3, `CTRL` = 0, so RTCBAD was clear. These are the reset values: the RTC's domain had been power-on reset, not left inconsistent. After FW89's two steps: `CLC` = 0x100, `CTRL` = 0x0C. | s66 | owner's log `s66-rtc.log` | verified (hardware) |
| 24 | **The S65 stock (v50 and v58) has the S66's RTC code.** `tools/re/locate.py` of the S66 ranges finds (v58 address; v50 in brackets) the driver A0B1FB1C-A0B20114 at A125F454 [A125F5AC], 704/764 equal halfwords; `rtc_start_32k_osc` at A125FA4C [A125FBA4], 76/84; `rtc_enable_32k_clock` at A125FB20 [A125FC78], 32/36; the service A15CA288-A15CA510 at A1247820 [A124797C], 252 [260]/324; and `rtc_datetime_to_seconds` at A1284F68 [A12856A0], 400/422. The literal pool A125FAF4 [A125FC4C] holds the same values (SCU F4400000, RTC F4700000, 0xF000F000, 0xFFFFADAD, 0xFFFFAD00, 0x15180). Calls in v58 (`tools/re/arm_xref.py`): the oscillator start from task init at A122FF28; the CLK32KEN step at A122DBE4, then the service start (A1247A04) at A122DBE8, as in `rtc_32k_ready`; the counter read (A125F724) from the service's get-time (A12478D0) and its start (A1247A5C). Facts 16-21 hold for the S65. | s65 | S65v58 and S65 sw50 fullflashes, read only | from stock code |
| 25 | **Alarm set** (`rtc_alarm_set` A057C0B4, from the calendar's `rtc_set_alarm_datetime`): with the access open and the time valid and set (the never-set marker is an error): `ALARM` = the time in `CNT`'s seconds; `ISNRC` \|= ALARM (0x400); `CTRL` \|= CLR_RTCINT \| RTCOUTEN (0x101, twice); `ISNC` = ALARMIE (0x400). `ALARM` so holds a time or one of the two markers; only 0xFFFFADAD means "never set" (fact 6). | el71 | A057C0B4 | from stock code |
| 26 | **Alarm off** (`rtc_alarm_disable` A057C1E4): access open; `ISNC` = 0; `ISNRC` \|= 0x400; `CTRL` \|= CLR_RTCINT (twice); `RTC_SRC` \|= CLRR (0x4000); close. `ALARM` and RTCOUTEN stay as they are. | el71 | A057C1E4 (listing) | from stock code |
| 27 | **Started by the alarm** (`rtc_get_poweron_by_alarm` A057BFF0): `CTRL` has RTCOUTEN and RTCINT both set. The start agent (`rtc_level_agent` A04B0374, step 1) asks this right after the RTC service's start, keeps the answer for the mode decision and then disables the alarm (fact 26). | el71 | A057BFF0, A04B0374, `rtc_modeman_level3_check` A04B0348 | from stock code |
| 28 | **Who reads `ALARM`:** the validity check (fact 6), the RTC's interrupt handler (A062A3CC, only when `ISNC` has ALARMIR) and `rtc_alarm_get` A057BF60, which doesn't look at ALARMIE. Only the BFC handler's query for the alarm's date (A057B4E0) calls that one, so it answers with a date made of whatever is there, the stock's own 0xFFFFAD00 included. A start by the alarm is told from `CTRL` alone (fact 27). A value that no alarm put there so only says that the time is set. | el71 | xrefs of F470002C; A057BF60, A062A3CC, A04F9F44, A057B410 | from stock code |

## Sequence (FW89)

1. `up_rtc_initialize()` (NuttX `clock_initialize()`, interrupts still off): fact 2; if the
   oscillator was off, busy-wait 700 ms serving the PMIC watchdog (`hal_pmic_wdt_poll()`), then
   fact 3. The stock waits asynchronously; FW89 waits in place because NuttX reads the time right
   after. It costs 700 ms of start-up only after the RTC lost power.
2. Read the time (fact 8): `CLOCK_REALTIME` starts there. A reset (facts 7 and 10) shows as state
   "reset" in `fw89 power-info`; never set since as "not-set". The reset also clears RTCBAD
   (fact 17), so the next start finds the oscillator running.
3. An alarm that has fired (fact 27: it switched the phone on, start reason `alarm`) or that is past
   is disabled (fact 26). One in the future stays armed until the UI arms its own.
4. `clock_settime(CLOCK_REALTIME)` → `up_rtc_settime()` → fact 9, then the armed alarm again (fact
   25): the write may have replaced its register's "never set" marker.
5. `rtc_alarm_arm()` (`platform/rtc.h`) arms an alarm (fact 25) whenever the next one changes. While
   the time was never set it answers `-EAGAIN` and arms the alarm once the time is set (step 4).
6. `rtc_alarm_going_off()`, just before the PMIC's switch-off request: the comparison is for equality,
   so an alarm that is due within 6 s, or became due in the last 10 minutes without ringing, is
   moved to 6 s from now. The PMIC's watchdog can take 3 s to switch off.

Every image runs these steps, the SGOLD's (`sgold-full`, flash and RAM boot) included. Step 1 comes
before `board_late_initialize()` and so before the keypad (facts 13-15). `board_late_initialize()`
prints `rtc: 32 kHz clock started|running, time ok|not-set|reset|none <seconds>` (the counter as
read). The SGOLD diagnostic images (`sgold-shell`, `sgold-nsh`) have no `CONFIG_RTC`: they run only
step 1's writes, with the same wait, before the keypad, and print
`rtc: 32 kHz clock started|running`.

Every access runs with IRQs masked (about 70 µs). Apart from these steps only the SCCU sleep touches
the RTC: it reads CNT and T14 to measure the time across a sleep, writes the mark before and after
each (below), and its set-up acknowledges the RTC's interrupt request ([../sleep.md](../sleep.md)).
`test/host/hal/test_rtc.c` runs steps 1-4 on a register file that survives a restart, as the RTC
does with the battery in, with power loss and RTCBAD as well; `test/emu/sgold_rtc_test.py` sets
the date in the S66's Settings, resets the emulator and reads it back (fact 12), then stops the
clock and resets it once more, for the time from the log (below); with `--ram` it sets and reads the
date in a RAM boot, booting the image over the cable again after the reset.

After a reset (step 2, the battery was out) the clock goes on from the time `dmesg.log` was last
written, if that is later (`clock_restore()` in `fw89_logs.c`, before this start's first write to
it): behind by the time the phone was off. The state stays "not-set" (`rtc_next_is_guess()`) until
the user or the network sets the time.

## The mark

While no alarm is armed, `ALARM` holds what the phone was doing (`hal_rtc_mark_set()`, `HAL_RTC_MARK` in
`hal/rtc.h`; [../logs.md](../logs.md#crashes)). To the stock it then only says that the time was set:
every value but 0xFFFFADAD does (facts 6 and 28). A mark is 0xFE000000 or more, a time after
2105, so the counter never reaches it. It isn't written while the time was never set or while an alarm
is armed, and an alarm set later replaces it. FW89 takes the register for an alarm's time only with
ALARMIE set (`hal_rtc_alarm_get()`). `REL` isn't free for this: it is what the counter reloads.
That `ALARM` keeps its value while the phone is off follows from facts 6 and 9, where the stock relies
on it for its two markers.

## Open questions

- Whether RTCOUT starts each board's PMIC was not measured; the stocks rely on it (fact 27).

## To test on a phone

- Set an alarm a few minutes ahead and switch off: the phone starts and rings. Then the same with a
  snooze, and with the battery out for a moment after the switch-off (the RTC may lose its alarm).
