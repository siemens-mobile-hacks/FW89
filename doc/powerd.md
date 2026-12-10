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
4. **Filter:** the median of the last 5 readings, then a running average (a quarter of the
   difference per reading). Without a charger the capacity is held: it only falls (fact 17).
   Plugging in or out restarts the filter, since the voltage jumps; with a charger the level
   follows the voltage.

In the emulator (fixed voltage, [emu-gaps/2026-12-06-battery-adc-fixed.md](emu-gaps/2026-12-06-battery-adc-fixed.md)):
EL71 3715 mV → capacity 16 → 19 %; S75 3686 mV → capacity 11 → 13 %. The stock EL71 showed 15 %
at its own reading of 3746 mV (fact 23), with its adapted cut-off.

Not used, and why:
- the loaded curve and the adapted cut-off (fact 19): they depend on the stock's measurement of the
  load, which FW89 doesn't have; the idle curve and default cut-off are the conservative pair;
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
| ≤ 3 % or at the cut-off | once | `POWERD_EVT_ALERT` EMPTY | the 10 s countdown dialog, then the switch-off |

While the level stays at or below 10 % without a charger, "Battery low" comes again every
5 minutes (`POLICY_LOW_REPEAT_MS`, T6.4; FW89's choice, the stock's interval is not known). The
interval counts from the last alert, or from when the level became low again without one (unplugged
at a low level), and the repeats end with the charger or the empty alert. An alert that comes
while the UI's boot screen is up, or before the UI started (it reads the level from
`POWERD_REQ_STATUS`), is shown when the boot screen closes.

A charger clears the level and cancels the countdown (the UI closes the dialog). If nothing has
switched the phone off 15 s after the EMPTY alert (no UI, a stuck UI), powerd does it itself
("battery-empty"). The stock acts when its 0–10 level reaches 0 (≤ 5 %, fact 21); FW89 keeps the
approved 3 %.

**Start check** ([hw/charging.md](hw/charging.md) fact 25): a battery at or below 3200 mV
(`start_min_mv`) switches off at once without a charger ("battery-low-at-start") and starts in
charge-only mode with one. A reading below 2500 mV is taken as a broken measurement and ignored.

**Switch-off** (`POWERD_REQ_POWEROFF` from the UI, or powerd's own reasons):
`POWERD_EVT_SHUTDOWN` → (own reasons: 1 s for the UI's shutdown screen) → audiod stop →
`sync()` → `power_off()` (PCM stop, DSP down, supplies off, backlight off, panel sleep,
PM_CHARGE_UC low, PMIC POWEROFF). The UI stops drawing once it asked, so the panel isn't written
while it is put to sleep. When the UI switches off (the power-off dialog, the end of the
countdown), its shutdown screen shows the steps in this order: "Stopping audio" while the UI
stops audiod itself (only if something is playing or paused), then "Saving files"; it draws that
last frame and then asks powerd. For powerd's own reasons the UI can draw only once and shows the
first step that applies.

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
  hold or PCM is active.
- `POWERD_REQ_INHIBIT` stops the timeouts: the UI sends it while a test holds the screen
  (`test-cfg hold=1`) or while it is paused (`ui-pause`).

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
Taking the charger out in charge-only mode switches off ("charger-removed", fact 26). The
backlight times out as usual and the level stops pulsing while the screen is dark; the first key
only lights it again. The keypad doesn't lock.

## Debug

Debug builds only:
- `fw89 powerd status | fake-mv MV|off | fake-charger none|charger|usb|off |
  set brightness|backlight|autolock N | load` (`services/init/src/power_cmd.c`). A faked
  voltage restarts the gauge; faked values are marked `fake` in the battery line.
- `/data/powerd-test.cfg`, read at start: `start=charger` (start as if by the charger, with a
  faked charger), `mv=N`, `charger=charger|usb`.
- `load` prints `/proc/cpuload` (`CONFIG_SCHED_CPULOAD_SYSCLK` in the debug configuration).

## Tests

- `test/host/powerd` (per board, ASan/UBSan): the curve and formula, the display map, the filter
  (outliers, held level, charger restarts), a simulated noisy discharge from full (one low alert
  and its repeats, one empty alert, the switch-off 15 s later, the level never rises), the alert
  rules, the low alert's repeats (charger, unplugged at a low level, empty; also across the clock's
  wrap), the timers (also across the millisecond clock's wrap), the start mode.
- `test/emu/powerd_test.py` (both boards, in `scripts/check.sh`): the gauge for the emulated
  voltage, the status, backlight timeout and dimming on the PMIC trace, the DSP gating, the
  keypad lock, a dark key, settings kept over a reset, a faked charger, faked low and empty
  levels to the switch-off on the PMIC trace, a low alert held over the boot screen, charge-only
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
