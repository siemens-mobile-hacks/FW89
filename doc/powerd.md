# powerd

The power service (T4.3): the battery gauge, the low-battery warning and battery-empty
switch-off, the backlight, the automatic keypad lock, idle DSP clock gating, the clean
switch-off and the charge-only start mode. The code is in `services/powerd`; the interface
(bus messages, structs, console lines) is in
[`services/powerd/include/powerd/powerd.h`](../services/powerd/include/powerd/powerd.h).

**powerd never controls charging** (D34, D38). The PMIC charges by itself. powerd only reads the
charger state (`power_charger()`), passes the PMIC's charger events on
(`POWERD_EVT_CHARGER`) and shows them. It writes no PMIC register itself: the backlight goes
through `display_backlight_set()` (platform/display, the stock's PWM levels) and the switch-off
through `power_off()` (platform/power, the stock's sequence, [hw/pmic.md](hw/pmic.md) facts 13–14).

## Structure

| File | What |
|---|---|
| `src/gauge.c` | The gauge: the board's curve, the stock's capacity formula and display map, the filter. Pure. |
| `src/policy.c` | Timers (backlight, dimming, keypad lock), alerts, the start mode. Pure, testable with simulated time. |
| `src/powerd.c` | The thread: readings, charger, settings, bus, backlight, DSP gating, switch-off, debug fakes. |

`fw89_main` calls `powerd_start()` after the bus check and before the DSP and the UI. It opens
`BUS_EP_POWERD`, reads its settings, takes the first battery reading, decides the start mode and
starts one thread (8 KiB stack, watchdog client "powerd", 10 s). The thread wakes every 500 ms at
most: bus requests, charger events, a battery reading every 2 s, the policy's timers.

## Battery gauge

From the calibrated battery voltage (`power_battery_read()`, T3.5). The method is the stock's
([hw/battery.md](hw/battery.md), "Facts: the stock's battery gauge"):

1. **Used capacity** in per mille from the board's idle curve, linear between points
   (`[battery] curve` in `boards/<board>.toml`): EL71 fact 15, S75 fact 16.
2. **Capacity** = 100 − 100 · used(mV) / used(cut-off), clamped to 0–100 (fact 17). Cut-off:
   EL71 3480 mV, S75 3450 mV, the stock's defaults for the idle curve (fact 19).
3. **Shown level** through the stock's three segments (fact 18): capacity 0–50 → 0–60 %,
   50–80 → 60–90 %, 80–100 → 90–100 %.
4. **Estimate of the unloaded voltage** (`src/gauge.c`, FW89's own; the stock measures the load
   and switches to its loaded curve, fact 14, which FW89 can't): the curve is for a resting
   battery, but powerd reads it under load, and the drop under load (current × the cell's
   internal resistance) grows a lot as a cell ages. The first reading, taken before the DSP,
   the radio and the UI start, is the anchor.
   - The median of the last 5 readings removes peaks; each reading is marked loaded (screen lit
     or dimmed, or playback) or not, and an offset for its class is added to it.
   - For 2 minutes after the first reading, the largest drop below it is learned as the offset
     (the services starting, the screen lighting). After a load that lasted at least 2 minutes
     ends, or begins, the offset of the new class is learned for 2 minutes against the estimate
     before the change: the largest drop under load, the smallest offset while the battery
     recovers without it. Shorter loads (a key every minute) reuse the learned offsets, so they
     open no new learning. Offsets are at most ±300 mV. Readings that fall after the learning are
     a discharge.
   - The estimate is smoothed over minutes (exponential, time constant 2 minutes, by the time
     between readings).
5. **Rate:** without a charger the capacity only falls (fact 17), and by at most 1 point a
   minute (full to empty in 100 minutes, faster than any FW89 load without transmitting is
   expected to drain a phone). It is 0 once the battery is empty (fact 20).
6. **Empty** (D45 amendment accepted 2026-12-13). Without a charger, either condition below
   triggers the empty alert.
   - for 30 s (`GAUGE_EMPTY_HOLD_MS`): the median reading **without load** at or below the idle
     cut-off (EL71 3480, S75 3450, S68 3485 mV; fact 19), or the **estimate** (step 4) at or
     below it once the held level has come down to 0;
   - for 10 s (`GAUGE_FLOOR_HOLD_MS`): the median reading **at any load** at or below the
     **floor**, the lowest loaded cut-off the stock adapts to (fact 19: EL71 3210, S75 3190;
     S68 3180, [hw/board-s68.md](hw/board-s68.md) fact 17), `cutoff_floor_mv` in the board file.

   Above the floor, the loaded reading alone cannot trigger shutdown. The stock firmware
   normally compares its loaded cut-off (EL71 3400 mV) with a slowly changing average
   (facts 37–38). FW89 uses a five-reading median and requires a sustained drop. Each timer
   resets as soon as its condition clears. The floor applies even when the gauge still shows
   a high percentage. The margin for flash writes on an aged cell remains unverified.
   Once the gauge reports empty it stays empty until charging starts (fact 26), so a rebound
   near the cut-off cannot repeatedly open and close the countdown.
7. Plugging in or out restarts the gauge, since the voltage jumps; with a charger the level
   follows the voltage, without offsets. A faked value restarts it too.

**Why** (2026-12-11, the owner's EL71, a battery that may be old): in RAM boot with the radio on
receive-only and the screen on at level 1, the readings fell from 3861 to 3777 mV in the first
20 s and to 3704 mV by 150 s; the old gauge (median, then a quarter of the difference per 2 s
reading, the idle curve) followed them from 69 to 16 % in 2.5 minutes. The phone didn't get
warm, so the current was modest and the drop was the cell's sag, not charge: 2.5 minutes at even
0.5 A take about 3 % of a 700 mAh cell. The idle curve is steep there (3787 → 598 ‰, 3867 → 399
‰ used): 150 mV of sag is 45 capacity points. With the estimate the same readings stay at 69 %
(offset 157 mV); `test/host/powerd` replays them (`test_owner_log`), a key every minute during a
slow discharge (`test_toggles`), an unexplained lasting drop (`test_fall_rate`), a discharge
even in charge over 4 hours with its alerts (`test_discharge`), and the empty rule's cases
(`test_owner_2026_12_12`, `test_empty_at_rest`, `test_empty_estimate`, the floor in
`test_filter` and `test_floor_hold`).

**Why the empty rule changed** (2026-12-12, the owner's EL71, [hw/battery.md](hw/battery.md)
fact 39): with the screen on, playback tries and the receiver scanning, the readings under load
fell from 3577 to 3368 mV over about 40 minutes while the estimate was 3668 mV and the level 70 %;
the old rule took the median reading under load against the stock's loaded cut-off, 3400 mV, and
switched off. In the log, `mv` is the estimate (step 4: the median plus the offset, smoothed over
2 minutes), `raw` the single reading of that moment, `offset` the offset in use, learned in the
first 2 minutes (151 mV); `mv − raw` is the offset plus the median's distance from that reading
plus the smoothing's lag behind a falling voltage, so it can be well above `offset` while the
readings fall. These readings alone cannot separate increased load from real discharge or
establish the remaining charge. The host test `test_owner_2026_12_12` interpolates the logged
voltages with estimated timings and added noise. Neither simulated session triggers shutdown.

**Limits:** the anchor is a reading under the boot's own load (the CPU, the display), so the
level can be a little high; real discharge during a 2-minute learning is counted only after it,
through the readings that follow; a load FW89 doesn't classify (a dedicated GSM channel, which
FW89 doesn't open in receive-only, G6) shows as discharge, at most 1 point a minute. The
console line `powerd: battery mv=<estimate> raw=<reading> offset=<mV> load=<0|1> ...` shows the
offset in use.

In the emulator (fixed voltage, [emu-gaps/2026-12-06-battery-adc-fixed.md](emu-gaps/2026-12-06-battery-adc-fixed.md)):
EL71 3715 mV → capacity 16 → 19 %; S75 3686 mV → capacity 11 → 13 %; S68 3631 mV → capacity 3 →
3 %, low, not empty. The stock EL71 showed 15 % at its own reading of 3746 mV (fact 23), with its
adapted cut-off; the stock S68 shows 2 % at the same 3631 mV and runs on (fact 27).

Not used, and why:
- the loaded curve and the adapted cut-off (fact 19): they depend on the stock's measurement of the
  load, which FW89 doesn't have; FW89 learns the load's offset instead (step 4) and uses only the
  default loaded cut-off, for the empty test under load;
- the battery type (the curves per type, fact 14): FW89 uses the curve the stock picked on each
  phone; identifying the type on real phones is an open question in battery.md;
- the stock's measuring period (5 s below 11 %, else 60 s, fact 22, an inference): powerd reads
  every 2 s, which the filter needs and the ADC allows.

## Alerts and switch-off

As in the approved UI design ([ui/README.md](ui/README.md), low-battery and battery-empty):

| Level | Without a charger | powerd | UI |
|---|---|---|---|
| > 10 % | – | re-arms the low alert | – |
| ≤ 10 % | once, then every 5 min | `POWERD_EVT_ALERT` LOW | "Battery low" dialog |
| at the cut-off (any level) | once | `POWERD_EVT_ALERT` EMPTY | the 10 s countdown dialog, then the switch-off |

While the level stays at or below 10 % without a charger, "Battery low" comes again every
5 minutes (`POLICY_LOW_REPEAT_MS`, T6.4; FW89's choice, the stock's interval is not known). The
interval counts from the last alert, or from when the level became low again without one (unplugged
at a low level), and the repeats end with the charger or the empty alert. An alert that comes
while the UI's boot screen is up, or before the UI started (it reads the level from
`POWERD_REQ_STATUS`), is shown when the boot screen closes.

When the empty level clears (a charger, a faked value above the cut-off), powerd cancels its own
switch-off and its next `POWERD_EVT_BATTERY` says so (`alert` no longer EMPTY): the UI closes the
countdown dialog, as the stock sends "empty off" when charging starts (facts 25–26).
A charger or USB supply clears the countdown even when the voltage read fails. The
last reading stays visible. A failed read by itself does not cancel the countdown. If nothing
has switched the phone off 15 s after the EMPTY alert (no UI, a stuck UI), powerd does it itself
("battery-empty").

Empty is the cut-off only, as in the stock (facts 20–21): its 0–10 level reaching 0 (≤ 5 %)
raises its low message, not the empty one. Until 2026-12-11 FW89 also called 3 % empty, from a
reading of fact 21 that took that level-0 handler for the switch-off; on the S68 in the emulator
(3631 mV, 3 %) that switched FW89 off a minute after start, where the stock shows 2 % and runs
on (fact 27).

**Start check** ([hw/charging.md](hw/charging.md) fact 25): a battery at or below 3200 mV
(`start_min_mv`) switches off at once without a charger ("battery-low-at-start") and starts in
charge-only mode with one. A reading below 2500 mV is taken as a broken measurement and ignored.

**Switch-off** (`POWERD_REQ_POWEROFF` from the UI, or powerd's own reasons):
`POWERD_EVT_SHUTDOWN` → (own reasons: 1 s for the UI's shutdown screen) → audiod stop →
`sync()` → `power_off()` (PCM stop, DSP down, supplies off, backlight off, panel sleep,
PM_CHARGE_UC low, PMIC POWEROFF). The UI stops drawing once it asked, so the panel isn't written
while it is put to sleep. When the UI switches off (*Switch off* in the idle screen's END menu,
the end of the countdown), its shutdown screen shows the steps in this order: "Stopping audio" while the UI
stops audiod itself (only if something is playing or paused), then "Saving files"; it draws that
last frame and then asks powerd. For powerd's own reasons the UI can draw only once and shows the
first step that applies.

**Restart** (`POWERD_REQ_RESTART`, *Restart* in the END menu; `fw89 restart` on the debug console
without powerd): the same steps with "Restarting…" on the UI's screen (`powerd_shutdown`'s
`restart` field set), then `power_restart()`: PCM stop, DSP down, backlight off and the stock's
SCU reset ([hw/watchdog.md](hw/watchdog.md) facts 24–26). The supplies stay on and the PMIC keeps
the phone running through the reset; the boot ROM and the bootcore start the flash's firmware
again. A RAM-boot FW89 can't be reloaded that way, so the phone comes back in its stock firmware.
Console: `powerd: restart request`, `powerd: sync`, `power: restart`.

## Backlight, keypad lock, sleep

Settings, namespace `power` (`SETTINGS_NS_POWER`, `/data/settings/power`), through
`fw89_sys_get/_set` (`FW89_SYS_BRIGHTNESS`, `_BACKLIGHT_S`, `_AUTOLOCK_S`):

| Key | Default | Range | Source |
|---|---|---|---|
| brightness | 5 | 1–5 | D26 |
| backlight_s | 30 | 5–600 | the UI mockup's default (list 10/15/30/60/120/300 s) |
| autolock_s | 0 (never) | 0 (never)–3600 | the owner, 2026-12-10 (list never/30 s/1/2/5 min) |

- The screen stays dark at start until the UI has drawn its first frame and sends its first
  activity.
- Every key the UI receives restarts the timers (`POWERD_REQ_ACTIVITY`).
- After `backlight_s` without keys the backlight dims to level 1; 5 s later it goes off.
- With the backlight off, the first press of a key only lights the screen: the UI drops the press,
  its repeats and its release. Volume, play/pause and END act at once.
- After `autolock_s` without keys powerd sends `POWERD_EVT_AUTOLOCK` and the UI locks the keypad,
  but only on the idle screen with no overlay or system dialog. Anywhere else the UI drops the
  event; powerd sends it again after the next key and a full `autolock_s` without keys.
- When the backlight goes off and audiod isn't playing, powerd gates the DSP's clock
  (`dsp_power_down()`, D29). Anything that needs the DSP wakes it: `dsp_pcm_start()` and every DSP
  command hold it awake (`dsp_power_hold()`), and `dsp_power_down()` refuses (-EBUSY) while a
  hold or PCM is active. While the screen stays off powerd tries again every 5 s whenever the
  DSP is awake and audiod isn't playing. That covers playback, a beep, layer 1 (which holds the
  DSP while the radio is on) or a call that ends after the screen went off, and anything that
  woke the DSP meanwhile. `powerd: dsp busy -16` is logged once per screen-off, and
  `powerd: dsp gated 0` each time a retry succeeds (E71 hardware run 3, 2026-12-14: playback
  that ended after the screen went off left the DSP running).
- END held on the idle screen turns the screen off at once (`POWERD_REQ_SCREEN_OFF`, D20 amended
  2026-12-11): the backlight state goes to off as after the timeout (published, the DSP gated as
  above), the keypad lock's timer goes on, and the next key lights it as above.
- `POWERD_REQ_INHIBIT` stops the timeouts: the UI sends it while a test holds the screen
  (`test-cfg hold=1`) or while it is paused (`ui-pause`).
- A backlight write that fails (`display_backlight_set()` < 0) is logged
  (`powerd: backlight level=N error E`) and tried again every 100 ms, up to 5 times, also while
  inhibited; a refusal that stays (-EPERM: the S75's boost without the W2182, D46; -ENODEV) is
  not. Keys on a screen powerd counts as lit change nothing, so without the retry a failed
  "screen on" stayed dark until the next screen change (the owner's S75, 2026-12-11: an I2C wait
  held off by a higher-priority thread took its deadline for a failure; fixed in `hal/i2c`).
  After any failed write `hal_light_display()` writes the stock's whole on sequence again
  ([hw/display.md](hw/display.md) facts 34, 49).

Not done: the stock's fade (one PWM step per 27.7 ms, [hw/display.md](hw/display.md) fact 35) and
its ~20 s timeout (fact 34); the keypad light (PWM2: hal_light has no control for it yet); the
panel's sleep for "display off" (FW89's panel sleep sequence isn't the stock's and is unvalidated,
so only the backlight goes off).

## Start, boot screen and charge-only mode

`fw89_main` starts the UI right after powerd in both modes (T6.4): `powerd_start()` has brought
the display up for the backlight, so the boot screen is on from that point. In a normal start the
DSP, audiod and mediad start under it; `ui_started()` then lets it close (after at least 1.5 s),
and only then does `fw89_main` print `fw89_main: ui <ret>`, so tests that wait for that line
still find every service running.

When the start reason is the charger alone (`POWER_START_CHARGER`, charging.md facts 23, 25),
`powerd_start()` returns `POWERD_MODE_CHARGE`. The UI shows the charging screen (battery with the
level pulsing, percentage, "Hold END to switch on"); the DSP, audiod and telephony wait
on a thread in `powerd_wait_normal()`. Holding END sends `POWERD_REQ_SWITCH_ON`: powerd
publishes `POWERD_EVT_MODE` normal, the rest of the start runs and the UI shows the boot screen
until that thread calls `ui_started()`.
In charge-only mode powerd calls `power_charge_only()` before the rest of the start can run
(D97): SUPPLY_ENABLE_1 = 0x0D, the stock's value at start ([hw/pmic.md](hw/pmic.md) fact 4),
and the clock of the DSP that isn't booted gated (`dsp_park()`); console
`power: charge-only supplies <ret> dsp <ret>`. Switching on boots the DSP, which clocks it
again, and the audio set-up writes 0x1D.
Taking the charger out in charge-only mode switches off ("charger-removed", fact 26).

## Charging log

While a charger is in, in either mode and in every build, powerd appends to
`/data/powerd-charge.log` (D97): a line at start, at each charger change and at "switch on", and
one a minute:

```
2026-12-14 22:13:23 up=61 mode=charge charger=charger mv=3901 raw=3950 percent=55 screen=off playing=0 cpu=3%@6MHz
```

`mv` is the gauge's estimate, `raw` the reading, `cpu` the share of time not waiting and the
average clock over the minute (`cpu_load()`, `-` for the first line), `fake` marks faked values.
At 64 KiB the file becomes `/data/powerd-charge.old.log` (about 10 hours each). Read it with
`fw89 powerd charge-log` (both files, the old one first) or from the phone's data drive. The
backlight times out as usual and the level stops pulsing while the screen is dark; the first key
only lights it again. The keypad doesn't lock.

## Debug

Debug builds only:
- `fw89 powerd status | fake-mv MV|off | fake-charger none|charger|usb|off |
  set brightness|backlight|autolock N | load | charge-log` (`services/init/src/power_cmd.c`). A faked
  voltage restarts the gauge; faked values are marked `fake` in the battery line.
- `/data/powerd-test.cfg`, read at start: `start=charger` (start as if by the charger, with a
  faked charger), `mv=N`, `charger=charger|usb`.
- `load` prints `/proc/cpuload` (`CONFIG_SCHED_CPULOAD_SYSCLK` in the debug configuration).
- `fw89 power audit` (`services/init/src/power_cmd.c`, `platform/power/audit.c`): one block to
  paste from a phone, all reads, no writes. The PMIC's supply, RF, light, charger, vibra and
  amplifier registers (`power-audit: reg 0x06 SUPPLY_ENABLE_1=0x1d`; left out because reading
  them changes something: IRQ_STATUS 0x01/0x02, TURNOFF_REASON 0x05, CHARGE_STATUS 0x11), the
  board's power pins with their control register and level (LED_FL_OFF, LED_FL_EN, LED_FL_TRIG
  or MM_EN, LIGHT_PWM3, PM_CHARGE_UC, PM_RF2_EN, MMC_VCC_EN, SERIAL_EN), the backlight level and
  whether PCM runs, `cpu-info`'s lines (the governor's time at each level), powerd's status line
  (with `offset=` and `load=`) and five raw battery readings 200 ms apart.

## Tests

- `test/host/powerd` (per board, ASan/UBSan): the curve and formula, the display map, the filter
  (outliers, held level, charger restarts), the unloaded-voltage estimate on the owner's EL71 log,
  a key every minute during a slow discharge, the fall rate, a simulated noisy discharge (one low alert
  and its repeats, one empty alert, the switch-off 15 s later, the level never rises), the alert
  rules (empty only at the cut-off, kept until the charger changes), the low alert's repeats
  (charger, unplugged at a low level, empty; also across the clock's wrap), the timers (also
  across the millisecond clock's wrap), the start mode; on the S68 also its emulated 3631 mV (3 %,
  low, never empty) and the owner's 3895 mV (76 %).
- `test/ui/battery.walk` on the host (`ui.battery.<board>`): powerd's events handed to the UI; the
  countdown stops when the empty alert clears (back above the cut-off, a charger) and switches off
  when it stays.
- `test/emu/powerd_test.py` (both boards, in `scripts/check.sh`): the gauge for the emulated
  voltage, the status, backlight timeout and dimming on the PMIC trace, the DSP gating, the
  keypad lock, a dark key, settings kept over a reset, a faked charger, faked low and empty
  levels (empty at the loaded cut-off) to the switch-off on the PMIC trace, a low alert held over the boot screen, charge-only
  mode (the backlight timing out on the charging screen, the pulse stopping and a key lighting
  it), switching on (the boot screen until mediad has started) and the charger taken out.
  Screenshots in `tmp/powerd-shots/`.
- `test/emu/power_test.py`: the boot screen from right after powerd until the start is done; the
  UI's switch-off during playback through powerd (both shutdown steps, no assertion). Screenshots
  in `tmp/power-shots/`.

The emulator has no charger, no charger start and a fixed battery voltage
([emu-gaps/2026-12-06-pmic-d1094xx.md](emu-gaps/2026-12-06-pmic-d1094xx.md),
[emu-gaps/2026-12-06-battery-adc-fixed.md](emu-gaps/2026-12-06-battery-adc-fixed.md)): the
levels and the charger are faked in powerd, after the platform layer. Real charger events,
real discharge and the start reason "charger" are untested until hardware.
