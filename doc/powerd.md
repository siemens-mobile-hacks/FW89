# powerd

The power service (T4.3): the battery gauge, the low-battery warning and battery-empty
switch-off, the backlight, the automatic keypad lock, idle DSP clock gating, the clean
switch-off, the charge-only start mode and the charging supervision. The code is in `services/powerd`; the interface
(bus messages, structs, console lines) is in
[`services/powerd/include/powerd/powerd.h`](../services/powerd/include/powerd/powerd.h).

**powerd supervises charging but never switches it on** (D98). It reads the charger state
(`power_charger()`), passes the PMIC's charger events on (`POWERD_EVT_CHARGER`), runs the stock's
charging checks and asks `power_charge_request()` for a current, which platform/power refuses;
it only ever gets PM_CHARGE_UC driven low ("Charging supervision" below). It writes no PMIC
register itself: the backlight goes
through `display_backlight_set()` (platform/display, the stock's PWM levels) and the switch-off
through `power_off()` (platform/power, the stock's sequence, [hw/pmic.md](hw/pmic.md) facts 13–14).

## Structure

| File | What |
|---|---|
| `src/gauge.c` | The gauge: the board's curve, the stock's capacity formula and display map, the filter. Pure. |
| `src/policy.c` | Timers (backlight, dimming, keypad lock), alerts, the start mode. Pure, testable with simulated time. |
| `src/charge.c` | The charging supervision: the stock's checks, FW89's fail-safe choices. Pure. |
| `src/powerd.c` | The thread: readings, charger, settings, bus, backlight, DSP gating, switch-off, debug fakes. |
| `src/io.c` | powerd's threads' priority and its file writer: the settings in memory, their saves and the charging log's lines (D127). |

`fw89_main` calls `powerd_start()` after the bus check and before the DSP and the UI. It opens
`BUS_EP_POWERD`, reads its settings, takes the first battery reading, decides the start mode and
starts one thread (watchdog client "powerd", 10 s). The thread waits for bus requests, charger
events (a `charger` thread forwards `power_charger_wait()`'s through a pipe), a battery reading
every 5 s (the stock gauge's tick, [battery.md](hw/battery.md) fact 40) and the policy's timers;
only while a charger is in does it also wake every 500 ms for the charging checks. Waiting, it is
idle for the watchdog (`watchdog_idle()`), so an idle phone has no other powerd wake-up
([power-wakeups.md](power-wakeups.md)).

powerd's threads (`powerd`, `battery`) run at priority 215, above every FW89 thread but the
watchdog's (220), so a busy thread cannot starve the heartbeat (D127). They touch no file: the
settings are read once at start and kept in memory, and a change holds at once; its save and the
charging log's lines go to the `powerd-io` thread at 80, the background writers' level. At
switch-off and restart powerd waits up to 2 s for that thread before the sync. `fw89 wdt` gives
each watchdog client's longest gap between heartbeats (`fw89 wdt reset` clears them).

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
   - The median of the last 5 readings of the current load removes peaks (right after a change
     of load, only the readings since); each reading is marked loaded (screen lit or dimmed, or
     playback) or not, and an offset for its class is added to it.
   - **Learning** holds the estimate at the rested voltage before it for 2 minutes; the offset
     kept is the drop at the end of the 2 minutes, not the largest one (2026-12-19, below). It
     runs from the first reading (the services starting, the screen lighting), after a load that
     lasted at least 2 minutes ends or begins, and after a **step**: the median moving 30 mV or
     more within 5 readings of one load (the camera, a CPU clock change; discharge is far
     slower). Shorter loads (a key every minute) reuse the learned offsets. Offsets are at most
     300 mV.
   - **Rested readings:** readings without load for at least 1 minute are the rested voltage,
     as the first one is. When such a stretch ends a learning (its 2 minutes are over, or the
     load comes back), the offset without load becomes 0, and, if the learning began from an
     estimate under load or saw the load, the offset under load is lowered by what the one without
     load still held: that part of the learned drop was discharge or a heavier load, not the
     load's sag; the average then restarts at the rested voltage when that is below it (a
     correction, not a reading to smooth). Without load the readings count as they are.
   - Falls that are slower than a step, under a load whose offset is learned, are discharge.
   - The estimate goes through the stock's class average without load (fact 38): a ring of 10
     entries, one per 5 s tick, each the average plus the reading's difference, slew-limited
     (falls of more than 10 mV count 10 %, at most 100 mV; rises beyond 20 mV 20 %, at most 50).
     A sustained drop moves it about 2 mV a tick at first, up to 4 later (40 mV a minute); a
     60 mV step is reached in about 2 minutes.
5. **Measurement and rate** (facts 17, 22, 40): without a charger, every 60 s (every 5 s at
   capacity 10 or below) the capacity at the estimate is measured and kept if lower, as the
   stock's; it never rises. It is 0 once the battery is empty (fact 20). There is no other limit
   on the rate: the stock's average sets it.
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
7. **With a charger, the stock's rules** (D107; [hw/battery.md](hw/battery.md) facts 40–44).
   The readings restart at a plug and an unplug (the voltage jumps), but the capacity is kept.
   While a charger powers the phone (wait, active, full) the gauge reads the AMC cycle's L (see
   "Charging supervision"), as the stock's GetAkku(0, 6); its estimate follows L without offsets
   and never raises the level. With a supply that gives nothing it converts on its own every 5 s,
   as on the battery: such a cycle lasts 30 s, and one low sample in it (a transmit burst), read
   six times, passed the empty test's 10 s hold and switched the phone off.
   - **Charger in:** a capacity below 7 becomes 7; then a measurement at the gauge voltage before
     the plug + 30 mV, which only lowers it; the result is the plug-in capacity.
   - **Every 5 s check** (`gauge_charge_tick()`, the charging status of fact 41: 1 waiting,
     2 charging, 3 full, 4 fault, 5 paused): full after a lower status → 100; charging after
     full → 100; charging after a fault or a pause restarts the estimate; charging with a capacity
     below 80 → the plug-in capacity. Then, except while full, a measurement every 60 s (5 s at
     10 or below) that only lowers it.
   - **Charger out:** the capacity is kept (100 after a full charge) and falls from there as
     without a charger.
   A faked value restarts the gauge and its capacity.
8. **A fault with the cable in** (status 4) keeps the capacity, only lowered by the
   measurements, as the stock's. FW89 adds the empty test of step 6 there, so the alerts and the
   switch-off still come (`aadc2c16`).

**The level shown while charging** (D121 amendment, owner 2026-12-18; `src/display.c`). Reporting
only: `percent` rises while a supply charges, `capacity` and everything the gauge decides stay
the stock's. From the plug-in level the estimate rises, never falling while plugged, at most 2 %
a minute at duty 100 (scaled by the duty), toward the curve's level of L − 200 mV and, on the
pulsed path below the cap, the duty's taper (90 at duty 95 to 99 at duty 20); 100 at "full". A
supply that charges nothing shows the gauge. Unplugged it never rises: it holds while the
voltage's level is as high, and never goes below the gauge. SGOLD (no stock gauge yet) holds the
level at plug-in as its gauge and shows the same estimate. A charger change no longer resets the
gauge.

**Why** (2026-12-11, the owner's EL71, a battery that may be old): in RAM boot with the radio on
receive-only and the screen on at level 1, the readings fell from 3861 to 3777 mV in the first
20 s and to 3704 mV by 150 s; the old gauge (median, then a quarter of the difference per 2 s
reading, the idle curve) followed them from 69 to 16 % in 2.5 minutes. The phone didn't get
warm, so the current was modest and the drop was the cell's sag, not charge: 2.5 minutes at even
0.5 A take about 3 % of a 700 mAh cell. The idle curve is steep there (3787 → 598 ‰, 3867 → 399
‰ used): 150 mV of sag is 45 capacity points. With the estimate the same readings stay at 69 %
(offset 157 mV, learned as the drop at the start's 2 minutes); `test/host/powerd` replays them
(`test_owner_log`, which then rests the battery: the rested 3830 mV moves the level and corrects
the offset), a key every minute during a slow discharge (`test_toggles`), an unexplained lasting
drop (`test_fall_rate`: under load a load, without load the rested voltage), a discharge
even in charge over 4 hours with its alerts (`test_discharge`), and the empty rule's cases
(`test_owner_2026_12_12`, `test_empty_at_rest`, `test_empty_estimate`, the floor in
`test_filter` and `test_floor_hold`).

**Why the level now follows the battery** (2026-12-19, the owner's EL71, image 7bcc2e0d debug,
D141). The start read 3794 mV rested (51 %) and 3797 mV with the screen lit (52 %); the camera
opened at 8 s and the next three readings, 3713, 3707 and 3728 mV, fell inside the start's
2-minute learning, followed by three 1280x1024 pictures, organizer apps, music and many keys. The
old rule kept the largest drop of the learning, the camera's (about 85 mV or more), as the offset
under load for the whole session, although the screen alone sags under 20 mV on this image
(the next start: 3736 mV rested, 3739-3742 mV lit). Every later reading under load was raised by
it, so the estimate sat above the rested start and the real discharge never brought it down; at
the screen-off (335-448 s) the offset without load was learned against that raised estimate too.
No battery line came for the 8 minutes; the next start showed 24 %. The host test
`test_owner_2026_12_19` replays the session (as logged, and lit throughout): the old gauge stays
at 51 % with offsets of 85/98 mV and an estimate of 3835 mV; now the level falls to 31-32 % in 5
or 6 logged steps, within 10 points of the next start. The emulator's `gauge_follow_test.py` does
the same with the battery driven through QOM. What changed: the drop at the learning's end, not
the largest; steps within one load learned as load; rested readings correcting both offsets; the
stock's average and measurement in place of FW89's 2-minute exponential and 1 point a minute.

**Diagnostics:** without a supply, once the start's readings are in, a line when the level shown
and the level of the median reading without an offset are more than 20 points apart, at most
every 10 minutes: `powerd: gauge differs shown=<%> volt=<%> est=<%> mv=<estimate>
median=<mV> load=<0|1> offset=<without>/<under load> capacity=<n>`. Under a heavy load it is
expected (the offset at work); in a rested phone it shows the gauge and the battery disagreeing.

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

**The start's readings** (D126, 2026-12-18; after the owner's EL71 logs of 2026-12-07). One bad
reading at a start used to decide the session: its capacity seeded the gauge, which then only
falls, and the low alert and the start's switch-off read it at once.
- **A low first reading is replaced:** for a fresh start's first 5 readings without a supply
  (`gauge_seeding()`), a median above the anchor raises the anchor, the estimate and the capacity
  to it; a median below it is the start's load, learned as before (step 4). Never lowered here.
- **No low alert from them:** the policy takes the level as above the low alert while the gauge is
  seeding (about 10 s). The empty rule keeps its own 10 s and 30 s holds (step 6).
- **The start's switch-off** (`battery-low-at-start`, charging.md fact 23) needs the median of
  5 readings 400 ms apart at or below `start_min_mv`, not one reading: the stock decides on the
  AMC cycle's mean, GetAkku(0, 3). Console: `powerd: low at start, median=<mV>`.
- **Diagnostics:** the session's first 5 readings log their ADC codes:
  `powerd: first reading <n> mv=… nominal=… codes=<normal>,<inverted> cal=<0|1> ret=…`, so a bad
  reading after a reset can be told from a conversion fault.

What the owner's logs show (2026-12-07): after the PMIC's watchdog switch-off (turn-off 0x02,
start reason none) the EL71 read 3600 mV with nothing loaded and 3440 mV with the screen, an
offset of 203 mV where the same phone learns 49–55; the start before the reset read 3777 and the
next two 3902 (charger) and 3861 (key). The ADC isn't the cause: at the same session's charge the
in-pulse L read a normal 4123–4169 mV, and 3600 is a plain conversion, there is no fallback value
of 3600 in FW89. The drop came only without charge current, so the battery was under an extra
load or behind a resistance: a battery that was re-seated (start reason none fits) or a load left
on by the reset. Not settled; the new start lines with the codes, on the next such start, will
tell a conversion from a real voltage. A plug-in reading of 2729 mV at 01:07:03 (normal mode,
followed by the user's switch-off and a charge-only start at 3211 mV, then in-pulse 4091 mV within
5 s) is the same kind. `test/host/powerd` `test_start_outlier` replays 2729, 3211 and 3600 followed
by 3800 mV; the emulator's `test/emu/gauge_start.py` starts at 2900 mV and sets 3800 mV after the
first reading (normal start, about 55 %, no alert), then starts at 2900 mV throughout (still
`battery-low-at-start`, on the median).

**Why the level shown is about 10 above `capacity`:** the stock's shown map (step 3, fact 18):
capacity 50 is 60 %, 80 is 90 %. `capacity=70 percent=80` is the stock's own pair.

**One level across modes:** the level shown after a charging check is the same estimate as a
reading's. `gauge_refresh()` used to publish the gauge's level alone after each check, so the
owner's log alternated 99/80 and 0/4 every few seconds while charging. At a plug-in a held level
(a 100 from a "full") no longer outlives the voltage: the estimate starts at most at the
voltage's level before the plug, and at least at the gauge's plug-in value. Across a restart the
gauge starts again from the first readings (no state is kept); see D126 for a proposal.

**Limits:** the anchor is a reading under the boot's own load (the CPU, the display), so the
level can be a little high; discharge during a 2-minute learning goes into the offset under load
and shows at the next rested minute (the screen off) or the next start; a load FW89 doesn't
classify that comes on slower than a step (a dedicated GSM channel, which FW89 doesn't open in
receive-only, G6) shows as discharge, at the stock's average's rate; a lasting step under load is
taken as load until the next rest, at most 300 mV. A phone used without a screen-off minute for a
long time keeps the offset learned at its start, so a heavy load running at the end of those 2
minutes keeps the level high until the next rest. The console line `powerd: battery
mv=<estimate> raw=<reading> offset=<mV> load=<0|1> ...` shows the offset in use.

In the emulator, at the bsp's 3700 mV ([emu-gaps/2026-12-06-battery-adc-fixed.md](emu-gaps/README.md#fixed-upstream)):
EL71 3715 mV → capacity 16 → 19 %; S75 3686 mV → capacity 11 → 13 %; S68 3631 mV → capacity 3 →
3 %, low, not empty. The tests run at `tools/emu/emu.py`'s 3800 mV (since 2026-12-18): EL71
3802 mV → 55 %, S75 3772 mV → 37 %, S68 3831 mV → 64 %. The stock EL71 showed 15 % at its own reading of 3746 mV (fact 23), with its
adapted cut-off; the stock S68 shows 2 % at the same 3631 mV and runs on (fact 27).

Not used, and why:
- the loaded curve and the adapted cut-off (fact 19): they depend on the stock's measurement of the
  load, which FW89 doesn't have; FW89 learns the load's offset instead (step 4) and uses only the
  default loaded cut-off, for the empty test under load;
- the battery type (the curves per type, fact 14): FW89 uses the curve the stock picked on each
  phone; identifying the type on real phones is an open question in battery.md;
- the stock's two class averages: FW89 keeps one, of the estimate (step 4), with the limits of
  the stock's class without load, which is what the estimate stands for.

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
A charger or USB supply that charges (not a latched fault, not inhibited) clears the countdown
even when the voltage read fails.

**A supply that charges nothing** (owner decision S3 of 2026-12-17, D120): USB from a PC, a
paused charger (`inhibited`: the temperature, no reading, Q) and a phone whose stock charging
isn't decoded (`inhibited` "unsupported") count as no charger for the alerts, and so does a charger
that waits for a battery of 40 to 45 °C to cool (`wait`, reason `temperature`): the gauge falls as
on the battery, the low alert and its repeats come, and the empty alert switches the phone off.
`policy_sample()` hands the gauge `GAUGE_FAULT` for them, as for a fault; `charging` is false.
Only wait (for any other reason), active and full are a supply that powers the phone
(`charge_supplies()`). The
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

powerd gives its watchdog heartbeat before each of these steps: each has a limit below the watchdog's
10 s, but several slow ones together don't.

**Restart** (`POWERD_REQ_RESTART`, *Restart* in the END menu; `fw89 restart` on the debug console
without powerd): the same steps with "Restarting…" on the UI's screen (`powerd_shutdown`'s
`restart` field set), then `power_restart()`: PCM stop, DSP down, backlight off and the stock's
SCU reset ([hw/watchdog.md](hw/watchdog.md) facts 24–26). The supplies stay on and the PMIC keeps
the phone running through the reset; the boot ROM and the bootcore start the flash's firmware
again. A RAM-boot FW89 can't be reloaded that way, so the phone comes back in its stock firmware.
Before the sync powerd leaves an empty `/data/fw89var/.restart`. The next start removes it and doesn't
take a cable that is in for the start reason, so the phone comes back in normal mode; a battery at or
below the start minimum still gives charge-only mode, or a switch-off without a supply.
Console: `powerd: restart request`, `powerd: sync`, `power: restart`.

## Backlight, keypad lock, sleep

Settings, namespace `power` (`SETTINGS_NS_POWER`, `/data/fw89var/settings/power`), through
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

On SGOLD2 the display and keypad fade together from dim level 1 (PWM 8) to zero
at the end of the five seconds. Each step takes 28 ms ([hw/display.md](hw/display.md)
fact 35). Late ticks skip steps. A key restores the configured level immediately.
Explicit screen-off requests bypass the fade. The timeout remains configurable
and the panel stays awake because its sleep sequence is unvalidated.

The SGOLD flash image's powerd (`src/sgold_powerd.c`, battery monitor only otherwise) runs the
same policy for the screen: activity, screen-off, inhibit and the three settings. The brightness
levels, the dim level and the fade write the same PWM values as on SGOLD2, on the stock's 0x50
scale ([hw/backlight.md](hw/backlight.md) fact 10, "What FW89 does"). On boards without FW89's battery
reading (every SGOLD board but the S66, `platform/power/sgold_battery.c`) it runs the screen
policy alone and answers the status request with -ENODEV. The SGOLD RAM image
has no powerd; its input thread turns the light off after 15 s.

## Start, boot screen and charge-only mode

`fw89_main` starts the UI right after powerd in both modes (T6.4): `powerd_start()` has brought
the display up for the backlight, so the boot screen is on from that point. In a normal start the
DSP, audiod and mediad start under it; `ui_started()` then lets it close (after at least 1.5 s),
and only then does `fw89_main` print `fw89_main: ui <ret>`, so tests that wait for that line
still find every service running.

The charger start reason (`POWER_START_CHARGER`) is latched early in boot. If the cable
is already absent when powerd samples it, powerd syncs and switches off with
`charger-removed` before starting the UI. Waiting for a disconnect event would miss
[removal during startup on the S68](hw/board-s68.md#charger-removal-during-startup).
When the charger alone started the phone and is still present (charging.md facts 23, 25),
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

## Charging supervision

**The supply's settle time** (charging.md fact 76, D126): a charger or a USB supply is reported to
powerd's charging and gauge after the PMIC's state has held 397 ms (the stock's 86 OS ticks), its
going at once (`charger_settle()`; the loop waits for the deadline). The PMIC's USB bit seen for
a moment as a plug comes out is never reported. platform/power's `charger: …, events` lines still
show every event.

The stock EL71v45's charging state machine ([hw/charging.md](hw/charging.md) facts 28–51), in
`src/charge.c`, on the stock's AMC cycle (D107, `src/amc.c`), with FW89's stricter handling of
stale readings and the guard (D98). powerd asks `power_charge_request()`
(platform/power) for the current in mA. platform/power turns it into the stock's code and
register writes, and refuses anything other than a wall charger (`power_charge_supported()`
holds on the EL71, E71, S75 and S68 since 2026-12-15, [hw/charging.md](hw/charging.md) facts
61-66; never in a RAM boot). The EL71 and E71's stock clears, then sets CHARGE_CONTROL's bits;
the S75's and S68's writes its value once.

**The charging tick and the AMC cycle** (D107; facts 54, 55, 69–75). While a charger is in,
GPTU1 interrupts every 60/13 ms, the stock's OS tick (`hal/charge_tick.h`; its clock measured
against the STM as the system tick's). The interrupt walks the stock's 89-slot channel ring
(fact 71) and, on the 44 battery slots, converts the battery at the end of the tick, before it
switches PM_CHARGE_UC (`hal_adc_measure_irq()`; skipped while a thread converts). powerd's
`battery` thread sorts the samples into cycles: 700 ms while waiting or charging, 30 s otherwise
(fact 69), a slow cycle converting only its last lap. A cycle's lowest sample is L and its
highest H; a cycle without a battery sample keeps the last values (fact 73). This is the stock's
charge-only sampling (ADC mode 2, fact 74) in every mode: the stock's normal-mode sampling at the
paging blocks is a later step, and until then FW89 also samples during transmit bursts, which the
stock leaves out of L. Since pmb887x-emu f9718681db the stock's mode 2 converts every 5.188 ms,
free of the pulses (fact 74); FW89 converts one slot a tick, at the tick's end, so at duty 95 its
L has the off tick's full 4.6 ms of rest where the stock's best off-period sample has 0–4.6 ms
(median 3.8 ms, simulated over 700 ms cycles); both catch one in every cycle.

**With the radio on, and the in-pulse limit** (D121). While layer 1 runs the check's L is the
cycle's lowest sample taken in a pulse (when it has one), as the stock's camped L mostly is at a
high duty. After the regulator, on both forms: H above 4250 mV keeps the duty from rising, above
4280 lowers it 5 a check, above 4350 by H − 4280 (at least 20); a duty of 20 or below ends the
charge as "full". Each such check logs `powerd: charge peak limit=hold|back-off|hard high=…
duty a>b`. A new cycle rate starts a new cycle.

**Inputs.** Every 5 s with a supply in (`CHARGE_TICK_MS`, the stock's 1083 ticks), powerd reads
the board temperature (`power_temperature_read()`) and runs one check on the last cycle's H and
L. Both get the stock's correction for a cold or warm board (fact 32; T in 0.1 K):
2·(2930 − T)/10 mV below 20 °C, 5·(T − 3130)/10 mV above 40 °C. Two more inputs stand in for
the stock's own:
- **busy:** a call from dialling to held, from `TELEPHONY_EVT_CALL`, for the stock's layer-1
  state 0x10 (fact 49);
- **the sampling health Q:** +1 per cycle with a battery sample and −1 per cycle without, 0–100,
  for the AMC's count (fact 42).

**States** (`enum powerd_charge_state`, numbered as the stock's status values, fact 41):

| State | Entered | Current | Left |
|---|---|---|---|
| none | no supply | 0 | a supply → wait (a wall charger on a supported phone) or inhibited "unsupported" |
| wait | a charger; full and H < 4000 mV; reason `temperature` while the battery is at 40 °C or above | 0 | H > 4150 → full; not OK → inhibited; battery below 40 °C → active (the start) |
| active | the start: elapsed 0, deadline 2160; the path chosen; I = the ceiling and duty 100 if L < 3600, else I = 0 and duty 20 | the regulator's | complete → full; the deadline → full if H > 4150, else fault "timeout"; not OK → inhibited |
| full | above | 0 | H < 4000 → wait |
| inhibited | not OK (the window, the board above 60 °C, Q below 80), no fresh temperature, no battery sample since the supply came, or an unsupported supply | 0 | the next check that is OK → the state before, with no current until the check after |
| fault | L > 4250 for more than 10 checks; the timeout; a refused or failed write | 0 | only the supply taken out |

**The regulator** (facts 37, 38, 44), chosen again at every check:

| Path | When | Ceiling | Each check | Complete |
|---|---|---|---|---|
| stepped | the board correction isn't 0 (below 20 or above 40 °C) | 450 mA (code 4) | L < 4100: I + 450, at most the ceiling; L > 4200: I − 450, or 0 when I ≤ 900 | I = 0 |
| pulsed | not busy | 0xFFFF (code 5) | e = L − (4200 − the battery correction − (100 − Q)·10, at most 4240): e < −500 → duty 100; e < −60 → +20; e < 10 → −e/3; else −e; 0–100, at most 95 with H ≥ 4100 | duty ≤ 20 |
| on/off | busy | 0xFFFF (code 5) | L < 4100: the ceiling; L > 4200: 0 | I = 0 |

As the stock's (fact 52), "complete" is tested after the check's step, and the start duty 20
is the full threshold: a step that doesn't raise it ends the charge.

On the pulsed path the tick's interrupt switches PM_CHARGE_UC: high for 21 ticks (96.9 ms),
then low for (10000/duty − 100) ms in whole ticks (`charge_off_ticks()`: 32 at 40, 1 at
91–95); from duty 96 there is no off period and the current stays on (fact 55). A new duty takes
effect at the next edge. powerd only sets the timing (`power_charge_pulse()`) at each check.

**The writes** (platform/power, facts 15–17, 48): code = the request in mA through the stock's
steps (75/150/300/400/500 → 1–5).
- **0:** PM_CHARGE_UC low, nothing written.
- **Codes 1–4:** CHARGE_CONTROL bits 0, 1 and 4 cleared, then bit 7 and the current (code − 1)
  set.
- **Code 5:** bits 7 and 4 cleared, then an empty set.

Each step is a read-modify-write (`hal_pmic_charge_current()`), done only when the code differs
from the last one written. PM_CHARGE_UC then goes high, unless the pulses run. A USB supply, an unsupported phone or a
failed write drives PM_CHARGE_UC low and returns an error, which powerd makes a fault
("refused").

**Temperature** (fact 33): the battery is taken as the board less 3 K. It is OK when 0 °C <
battery < 45 °C, 5 K narrower on each side after a failed check. A start needs the battery
below 40 °C; until then the state stays at wait. The board may be at most 60 °C. A failed
reading, or none at all, is never replaced by the last good one: charging pauses
("no-temperature").

**Unplugging** clears everything, faults included, and asks for 0.

**FW89's stricter handling** (D98):
- stale readings pause charging;
- the overvoltage guard runs in every state (the stock's runs only with the accessory supply on,
  fact 51);
- a refused write is a fault.

**The S66 and S65** ([hw/sgold-s66-charging.md](hw/sgold-s66-charging.md), D120) run the same
machine in the S66 form (`charge_init_form(CHARGE_FORM_S66, pulse_ms)`), from
`src/sgold_charge.c` in SGOLD powerd's thread with the same sampler:
- **start:** duty 50 and the ceiling (the stock's start with H below 4200), then a step at once;
- **pulsed** (correction 0, not busy): L > 4200 or H > 4280 → duty − 5; else + 5 below L 4000,
  + 1 above; at most 95 until L falls below 3950, 100 after; full at duty ≤ 20;
- **on/off** (busy): the ceiling below L 3950 (less 1 mV per 0.1 K the board is below 25 °C), 0
  above 4200;
- **stepped** (a cold or warm board): + 450 mA below L 3950, − 450 above 4200, at most 450 (code 4);
- **pulses:** high for the stock's row length (100 ms on the S66 = 21 ticks, 102 ms on the S65 =
  22), the period that length · 100 / duty;
- **a pause ends the charge** as the stock's state 9 → 6 → 1: back in wait, it starts again only
  once H < 4000 (`hold`).
Window, deadline, guard, corrections, Q and FW89's stricter handling are the EL71's. Every check
logs `powerd: charge state=<..> reason=<..> mv=<L> ma=<request> temp=<0.1 K> path=<..> code=<..>
duty=<..> high=<..> low=<..> ticks=<..> q=<..> ret=<..>` on the console and in the charging log.
The level while charging comes from L, as on the other phones.

**The PMIC's events** (battery overvoltage, short circuit during supply, unexpected charging)
change nothing, as in the stock (facts 7, 40; D107, owner's decision of 2026-12-17): the charger
thread clears CHARGE_CONTROL bit 3 as the stock does, and powerd logs `powerd: charge pmic events
0x..., charging goes on` and a `pmic events=` line in the charging log. The protection left is the
PMIC's own power-off (TURNOFF_REASON 0x01, "Overvoltage_VBATT" in EXIT at the next start).

**Reports:**
- **Battery event:** `struct powerd_battery` carries `charge` and `charge_reason`, so
  `POWERD_EVT_BATTERY` is published on every change.
- **Serial console:** at every check and on every change, three lines (say() keeps 126 characters):
  `powerd: charge state=<..> reason=<..> path=<..> code=<0-5> current=<mA> duty=<..> high=<mV>
  low=<mV> temp=<board 0.1 K> battery=<0.1 K>`, `powerd: charge timer ticks=<n> deadline=<n>
  q=<..> busy=<0|1> request=<mA> ret=<..>` and `powerd: charge step q=<..> target=<mV> e=<mV>
  duty=<before>><after> samples=<n> in-pulse=<n> rest=<ms> low-rest=<ms>` (the last check's
  step: the cycle's battery samples and those in a pulse; rest is the shortest time from a
  pulse's end to the end of a sampled tick, low-rest the one for L, 0 in a pulse, −1 with no
  pulse before). Each new code also
  gives platform's `charger: code N CHARGE_CONTROL 0xNN`.
- **System log** (`dmesg.log`, D143, `charge_report()`): a full battery's cycle (full, wait,
  active) comes round about once a minute and filled it. In ten minutes each normal state and each
  kind of peak gets one line, and the ten minutes end with `powerd: charge <s> s: state=<..>
  checks=<n> changes=<n> peaks=<n> high=<highest> low=<lowest> duty=<..> temp=<..> ticks=<n>
  q=<..>`. A fault, a pause and another answer from platform/power are logged at every change,
  with all three lines. `powerd: battery` comes when the level, the charger or an alert changes.
- **Status:** `fw89 powerd status` ends with `charge=<state> reason=<reason>`.
- **Diagnostics:** `POWERD_REQ_CHARGE_DIAG` and `POWERD_REQ_CHARGE_HISTORY` feed the view below.
- **UI:** a fault shows as an error ("Charging fault: unplug", until OK) and on the charging screen; a pause
  shows "Charging paused" there, and full shows "Charged".

### EL71 overvoltage event with the cable attached

In the EL71 logs supplied on 16 December 2026, the phone clock shows a charger
connection at 04:43:09. At 04:45:45 the high and low readings were 4576 and
4099 mV. The regulator used the low reading (101 mV below target) and kept
95% duty. The software overvoltage counter also uses the low reading. At
04:45:47 a PMIC overvoltage event stopped the output. Firmware kept requesting
zero current until disconnect at 04:54:50. There is no direct current measurement
or independent measurement of cell voltage in this capture.

At 04:46:09 the estimate still showed 98% at 4111 mV with a raw reading of
3890 mV. At 04:54:10 it showed 0% at 3472 mV with a raw reading of 3339 mV
during playback at 97% CPU use. The old firmware still signalled charging and
only raised LOW when the cable was removed. These percentages cannot establish
how much energy the battery held. The cause of the high readings remains open.

On a latched fault, `charger` retains the physical source, `charge` reports
`fault`, and `charging` clears immediately. This removes the lightning icon
and enables LOW and EMPTY while keeping the fault error. A switch-off request
in this state skips the restart into offline charging, which would clear the
latch.

Since D107 the PMIC's event no longer latches a fault (see above), the
regulator's L is the cycle's lowest sample, and the gauge keeps the plug-in
capacity: [hw/charging-overvoltage.md](hw/charging-overvoltage.md).

## Charging diagnostics

The serial port is the charger's connector, so a charge can't be followed on the console. The
phone's screen shows it instead ([ui/README.md](ui/README.md), "Charging diagnostics"):
- **opening it:** in charge-only mode, the centre key on the charging screen; with the phone on,
  `*#2427#` (C-H-A-R) in the dialler. The right softkey, the centre key or END goes back;
- **refresh:** every 5 s;
- **the lines:**
  - the state and its reason;
  - the path, with "(call)" when busy;
  - the code, and the duty on the pulsed path;
  - the battery's lowest and highest corrected reading;
  - the last check's step: Q, the target and e (pulsed path), the duty before and after, the
    number of readings and how many of them fell in a pulse (always 0, see "Inputs"); while
    pulsing, "rest min / at L": the shortest time from a pulse's end to a reading, and the one
    for L (ms);
  - the board and battery temperatures;
  - the timer as checks of the deadline, and as hours;
  - the last fault, with when it came (seconds since start);
  - the last six state changes, newest first, each with seconds since start, state, reason,
    path and code.

The six changes are kept in RAM (`POWERD_CHARGE_HISTORY`). Each change also goes to the
charging log's file (`charge state=… reason=… path=… code=… high= low= temp=`), so a charge can
be read afterwards with `fw89 powerd charge-log` or from the data drive. A check adds a line too
when the duty or the state moved or the peak limit acted, else once a minute (D143): `check state=… path=… q= target= e= duty=<before>><after> samples= in-pulse= rest= low-rest=
high= low=`.

## First charge on hardware

**EL71 and S68 tests are on hold.** The procedure below is retained for
reference. See the [open overvoltage issue](hw/charging-overvoltage.md)
for the evidence needed before resuming.

The owner, the EL71, a wall charger. There's no current meter, so the comparison is with the
stock.
1. **Stay with the phone for the whole charge.** Unplug at once if the phone or the battery
   gets warm to the touch, or anything below looks wrong.
2. Plug in with the phone off (charge-only mode). Press the centre key for the diagnostics.
   Expect "State: active" within 5–10 s, the path "pulsed" at room temperature, the code
   changing between 5 and 0 as it pulses, and the board temperature plausible.
3. **Watch the screen** every few minutes:
   - the lowest and highest readings should rise slowly;
   - the duty should fall as the battery nears 4.2 V;
   - the timer should count up;
   - the step line: "in pulse" should stay 0 below duty 96; n about 5 s × duty / 10 (one reading
     a pulse) once pulsing; "rest … at L" the off time (`charge_off_ms()`); at duty 96–100 the
     current stays on: n 2–3, all "in pulse", and no "paused, no voltage"; e well below 0 while the battery
     is below 4.2 V; a "full" with the battery near 4.0–4.1 V is the 2026-12-14 bug again;
   - no fault should appear.
4. **Stop at full:** expect "State: full" with the duty at 20 or less. Note the time and unplug.
   If it isn't full after 3 h, the timer's fault stops it; unplug.
5. **Compare the charge time with the stock's,** from the same level: charge once with the
   stock firmware and once with FW89.
6. Afterwards, read the history from the diagnostics or `/data/fw89var/logs/powerd-charge.log`
   and send it with the times.

## Charging log

While a charger is in, in either mode and in every build, powerd appends to
`/data/fw89var/logs/powerd-charge.log` (D97; in the logs folder since D101, under
`/data/fw89var` since D113): a line at start, at each charger change and at "switch on", and one
a minute:

```
2026-12-14 22:13:23 up=61 mode=charge charger=charger mv=3901 raw=3950 percent=55 screen=off playing=0 cpu=3%@6MHz charge=active reason=ok temp=2946
```

`mv` is the gauge's estimate, `raw` the reading, `cpu` the share of time not waiting and the
average clock over the minute (`cpu_load()`, `-` for the first line), `fake` marks faked values.
At 64 KiB the file becomes `/data/fw89var/logs/powerd-charge.old.log` (about 10 hours each).
Read it with `fw89 powerd charge-log` (both files, the old one first),
`cat /data/fw89var/logs/powerd-charge.log` on the debug console, or from the phone's data drive
(Files, OBEX: `fw89var/logs` on the data drive). Files at older places are not moved (D113). The
S65 and S66 write the same file since their charging (D120). The system log beside it,
`/data/fw89var/logs/dmesg.log`, is D101's ([development.md](development.md#logs-on-the-phone)).
At switch-off and restart powerd writes the system log's RAM ring to it before `sync()`. The
backlight times out as usual and the level stops pulsing while the screen is dark; the first key
only lights it again. The keypad doesn't lock.

## Power summary

Two lines in the log show what a long stretch cost. They come every hour, and when the screen goes on
or off or a charger comes or goes, if at least 10 minutes have passed since the last change:

```
powerd: use 3600 s screen=off charger=none percent=85>84 sleep=95% cpu=1% sleeps=6700 radio=0 veto=0
powerd: use refused os=58000 wdt=0 bt=15 by fw89_m:a01c3711=50000 watchdog=10000
```

`sleep` is the share of the time in deep sleep, `radio` whether GSM was on at the end, `veto` the
`CPU_SLEEP_VETO_*` bits at the end. The second line counts the refused sleeps: `os` because a timer was
too close, `wdt` for the PMIC watchdog, `bt` because the Bluetooth controller was awake. After `by`
come the timers that refused or shortened sleeps more than once in ten seconds (a task, or
`task:function address`). The summary is made in the 5 s battery reading and wakes nothing itself.
SGOLD boards have no deep sleep and don't write it.

## Debug

Debug builds only:
- `fw89 powerd status | fake-mv MV|off | fake-charger none|charger|usb|off |
  fake-temp DK|fail|off | fake-events BITS | set brightness|backlight|autolock N | load |
  charge-log` (`services/init/src/power_cmd.c`). A faked voltage restarts the gauge; faked values
  are marked `fake` in the battery line. `fake-temp` replaces the board temperature of the
  charging checks (0.1 K; `fail` a failed reading); `fake-events` hands powerd charger event bits
  (`POWER_CHARGER_EVT_*`: 0x10 short, 0x20 unexpected, 0x40 overvoltage) once, as if the PMIC
  had sent them; with a faked charger the PMIC's own events are not used for the supervision.
- `/data/fw89var/powerd-test.cfg`, read at start: `start=charger` (start as if by the charger, with a
  faked charger), `start=charger-removed` (charger start with no simulated cable),
  `mv=N`, `charger=charger|usb`.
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
  D126: a low first reading (2729, 3211, 3600 mV) then 3800 mV raises the capacity and raises no
  alert, a start's sag is still learned, a really low battery still alerts after the window
  (`test_start_outlier`); a held 100 at a re-plug starts from the voltage's level
  (`test_replug_display`). D141: the owner's 2026-12-19 session as logged and lit throughout
  (`test_owner_2026_12_19`), the diagnostic's threshold and rate limit (`test_diag`).
- `test/emu/gauge_follow_test.py` (three boards, in `scripts/check.sh` as `gauge-follow`): the
  emulator's battery driven through QOM on the phone's clock: an 85 mV load for 40 s in the
  start's learning, 60 mV of discharge over 3 minutes lit, 90 s dark, 60 s lit, then `fw89
  restart`; the level must fall, never rise, and end within 10 points of the next start's.
- `test/host/powerd/test_charge.c`: the stock's state machine:
  - the three paths: their steps, ceilings, the pulse timing and full;
  - the start, the restart, the temperature window with its hysteresis and start margin, and
    system OK;
  - FW89's stricter faults: stale readings, the guard in every state, latched PMIC events,
    refused writes;
  - the timeout and its stretch when busy, USB and unsupported phones;
  - fact 15's codes and fact 48's CHARGE_CONTROL bits.
  - the supply's settle time (fact 76, `test_charger_settle`) and the 03:03:14 check whose peak
    limit doesn't bind.
- `test/emu/gauge_start.py` (EL71, in `scripts/check.sh` as `gauge-start`): a start at 2900 mV
  set to 3800 mV after the first reading (normal start, no alert, about 55 %), a charger in and
  out within milliseconds (not reported), a charger held (reported), then a start at 2900 mV
  throughout (`battery-low-at-start` on the median).
- `test/host/platform/test_charger.c` (per board): `power_charge_request()`'s writes:
  - CHARGE_CONTROL and PM_CHARGE_UC for codes 0, 4 and 5;
  - no rewrite of the same code, a failed write, USB refused, the shadow forgotten at unplug;
  - every phone charges; the S75's and S68's code writes its shadow's value once instead of
    clearing and setting.
- Input parity with the stock (`test_power`, `test_temperature` with `FW89_FULLFLASH_EL71`): block
  67's 3004/6447 and GetAkku(0)'s formula, and the NTC table at the stock's own A01DDDCC.
- `test/emu/charge_test.py` (EL71, S75 and S68, in `scripts/check.sh`): faked supply, temperature and
  events, with the CHARGE_CONTROL writes and GPIO 44 read from the emulator's PMIC and GPIO traces
  and compared with the stock's documented ones:
  - pulsed (code 5, GPIO 44 pulsing) and stepped (code 4, 0x83, GPIO 44 steady);
  - too hot, a fault with its error, USB refused;
  - the diagnostics from `*#2427#` and from the charging screen.

  The S75 and S68 give the same bits and the same GPIO 44 sequence with one write instead of two.
  Screenshots go to `tmp/charge-shots/`.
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

The emulator has no charger and no charger start
([emu-gaps/2026-12-06-pmic-d1094xx.md](emu-gaps/2026-12-06-pmic-d1094xx.md)); its battery voltage
is set at start (`emu.py --battery`, 3800 mV by default) and can be changed with `qom-set`
([emu-gaps/2026-12-06-battery-adc-fixed.md](emu-gaps/README.md#fixed-upstream), fixed),
but doesn't follow a charge or a load: the levels and the charger are faked in powerd, after the
platform layer. Hardware tests are still required to verify
charger events, real discharge, the charger start reason, charge regulation, band and
full detection on a rising voltage, and a changing temperature
([emu-gaps/2026-12-14-charging-supervision.md](emu-gaps/2026-12-14-charging-supervision.md)).

## Battery history

Settings → About → Battery reads a RAM log owned by the UI. It follows powerd
events and existing UI ticks without polling the ADC. A ring
holds 289 bytes of levels, each with an external power flag, covering up to
24 hours at five-minute intervals including the live endpoint. Missing readings
leave gaps. The graph refreshes every 30 seconds while open.

Details estimates time left from the average percentage drop over an uninterrupted
discharge of at least two minutes and one percentage point. Connecting power,
a missing reading or a rising level resets the estimate. CPU idle time sums
the platform's wait counters across clock speeds. Active time is the rest
of the interval covered by those counters. Both totals include saved time from
previous boots. A reboot starts a fresh discharge estimate.

The UI saves a 352-byte snapshot under `/data/fw89var/logs/battery-v1` once
an hour and at normal shutdown or restart. Sudden power loss can cost up to
an hour of readings. The file uses safefile recovery and a checksum. If storage
is unavailable, tracking continues in RAM. At startup, elapsed wall time advances
the graph, leaving missed samples blank. After 24 hours off, only the totals
remain. If the clock moved backwards, the graph resumes at the last saved point.

Usage shares cover all percentage points lost while discharging across boots.
Calls take precedence over audio playback, then the display state. An activity
must account for at least 90% of a sampling window (roughly 30 seconds, or
until the next drop). When no activity dominates or successive windows before
a drop disagree, the drop counts as mixed. These shares describe what the
phone was doing while the level fell. They cannot isolate component current.

## Vibration

Send `POWERD_REQ_VIBRATE` with a `struct powerd_req`. The `id` is strength 0–100 and
`value` is the duration in milliseconds. Zero in either field cancels the sender's pulse.
Siemens Java also uses −1 for continuous operation until cancellation or VM exit.
Native apps call `fw89_app_vibrate(app, strength, ms)` (SDK 0.70). Closing the owning app
cancels its pulse. MIDP returns false on a refused request. Samsung strengths 1–5 select
20–100 in steps of 20 and Nokia's 0–100 argument maps to strength.

The single active request is separate from any profile preference. There is no automatic
key vibration. Each start uses [handset calibration and fresh readings](hw/vibra.md).
The debug console command `fw89 powerd vibrate 100 400` requests a 400 ms pulse.
`fw89 powerd vibrate 0 0` cancels a console pulse. See `test/emu/vibration_test.py` for
the register and timing checks.
