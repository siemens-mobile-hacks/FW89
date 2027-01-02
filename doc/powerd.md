# powerd

The power service: the battery gauge, the low-battery warning and battery-empty switch-off, the
backlight, the automatic keypad lock, idle DSP clock gating, the clean switch-off, the charge-only
and alarm start modes, the charging supervision and vibration. The code is in `services/powerd`; the interface
(bus messages, structs, console lines) is in
[`services/powerd/include/powerd/powerd.h`](../services/powerd/include/powerd/powerd.h). What the
stock firmwares and the hardware do is in [hw/battery.md](hw/battery.md),
[hw/charging.md](hw/charging.md), [hw/sgold-s66-charging.md](hw/sgold-s66-charging.md) and
[hw/pmic.md](hw/pmic.md); this document cites their facts.

powerd writes no PMIC register itself:

- **Charging:** it reads the charger state (`power_charger()`), passes the PMIC's charger events on
  (`POWERD_EVT_CHARGER`), runs the stock's charging checks and asks platform/power for a current
  (`power_charge_request()`), which makes the register writes or refuses
  ("Charging supervision" below).
- **Backlight:** through `display_backlight_set()` (platform/display, the stock's PWM levels).
- **Switch-off:** through `power_off()` (platform/power, the stock's sequence,
  [hw/pmic.md](hw/pmic.md) facts 13–14).

## Structure

| File | What |
|---|---|
| `src/gauge.c` | The gauge: the board's curve, the stock's capacity formula and display map, the filter. Pure. |
| `src/display.c` | The level shown while charging. Pure. |
| `src/policy.c` | Timers (backlight, dimming, keypad lock), alerts, the start mode. Pure, testable with simulated time. |
| `src/charge.c`, `src/amc.c` | The charging supervision (the stock's checks, FW89's fail-safe choices) and the measurement cycle. Pure. |
| `src/powerd.c` | The main thread: readings, charger, settings, bus, backlight, DSP gating, switch-off, debug fakes (`src/fakes.c`, SGOLD's too). |
| `src/io.c` | powerd's threads' priority and its file writer (D127). |
| `src/power_settings.c` | The keys and ranges of the three settings. |
| `src/vibration.c` | The vibration requests and the thread that switches the motor. |
| `src/sampler.c` | The battery thread collects charging samples and supplies complete cycles to both power services. |
| `src/sgold_powerd.c`, `src/sgold_charge.c`, `src/sgold_low.c` | The SGOLD boards' powerd, its charging, and its low and empty tests (pure). |

`fw89_main` calls `powerd_start()` after the bus check and before the DSP and the UI. It opens
`BUS_EP_POWERD`, reads its settings, takes the first battery reading, decides the start mode and
starts its threads (below). The main one (watchdog client "powerd", 10 s) waits for bus requests,
charger events (a `charger` thread forwards `power_charger_wait()`'s through a pipe), a battery
reading every 5 s (the stock gauge's tick, [battery.md](hw/battery.md) fact 40) and the policy's
timers; only while a charger is in does it also wake every 500 ms for the charging checks. Waiting,
it is idle for the watchdog (`watchdog_idle()`), so an idle phone has no other powerd wake-up
([power-wakeups.md](power-wakeups.md)).

### Priorities and file writes

Every FW89 thread runs under SCHED_FIFO without time slices, so a busy thread holds off every
thread at or below its priority: a search for free space on a full `/data` takes 10 s without a
wait. powerd's threads (`powerd`, `charger`, and `battery`, the charging sampler; the SGOLD powerd's
alike) therefore run at 215, above every FW89 thread but the watchdog's (220). The start-up threads
at 240 and 241 end before powerd starts.

At that priority powerd does no long work and touches no file. The three settings are read once at
start and kept in memory; a change holds at once. Its save and the charging log's lines go to the
`powerd-io` thread at 80, the background writers' level:

- The log's queue holds 16 lines. A full queue drops lines, and the next line says how many.
- A setting that can't be saved (a full `/data`) gets its saved value back: `powerd-io` tells
  powerd, which applies it and publishes `POWERD_EVT_UNSAVED`, and the UI says so.
- While a USB host holds `/data` (-EBUSY), queued lines and settings stay queued and are tried again
  every 5 s, and once more at the switch-off.
- At switch-off and restart powerd waits up to 6 s for the queue (one block's reclaim takes about
  2 s), then writes the system log and syncs at its own priority.
- **Reclaiming ahead:** on a nearly full `/data` about every 18th small save has to move 100 KB and
  erase a block, 1.5–1.8 s with the volume locked, and keys wait for it. So when the screen goes off
  and nothing plays, `powerd-io` calls `platform_volume_tidy()` (sieffs's `sieffs_gc_ahead()`) until
  64 KiB can be written without a reclaim, one block at a time, and stops when the screen comes on.
  On a copy of a phone's full volume, none of 600 saves waited any more and it took half the erases.
  A volume with little to reclaim can take up to twice as many.

NuttX's priority inheritance is off here. powerd takes locks that lower threads hold briefly (the
bus, the PMIC's I2C, the console's stdout, the backlight), so a thread below 100 that is preempted
by a busy thread at 100 while it holds one could still hold powerd up. None is held across file I/O.

`fw89 wdt` gives each watchdog client's longest gap between heartbeats (`fw89 wdt reset` clears
them). The console's `fw89 fs` commands run at 80 too, so a fill never holds off the UI;
`fw89 fs -p PRIO ...` runs one at another priority.

## Battery gauge

From the calibrated battery voltage (`power_battery_read()`). The method is the stock's
([hw/battery.md](hw/battery.md), "Facts: the stock's battery gauge"):

1. **Used capacity** in per mille from the board's idle curve, linear between points
   (`[battery] curve` in `boards/<board>.toml`): EL71 fact 15, S75 fact 16.
2. **Capacity** = 100 − 100 · used(mV) / used(cut-off), clamped to 0–100 (fact 17). Cut-off:
   "The empty voltage" below.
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
   - **Learning** holds the estimate at the rested voltage before it for 2 minutes; the offset kept
     is the drop at the end of the 2 minutes, not the largest one: a load that ran for part of them
     (the camera) must not raise every later reading. It runs from the first reading (the services
     starting, the screen lighting), after a load that lasted at least 2 minutes ends or begins, and
     after a **step**: the median moving 30 mV or more within 5 readings of one load (the camera, a
     CPU clock change; discharge is far slower). Shorter loads (a key every minute) reuse the
     learned offsets. Offsets are at most 300 mV.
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
6. **Empty** (D45). Without a charger, either condition below
   triggers the empty alert.
   - for 30 s (`GAUGE_EMPTY_HOLD_MS`): the median reading **without load** at or below the idle
     cut-off ("The empty voltage" below), or the **estimate** (step 4) at or
     below it once the held level has come down to 0;
   - for 10 s (`GAUGE_FLOOR_HOLD_MS`): the median reading **at any load** at or below the
     **floor**, the lowest loaded cut-off the stock adapts to (fact 19: EL71 3210, S75 3190;
     S68 3180, [hw/board-s68.md](hw/board-s68.md) fact 17), `cutoff_floor_mv` in the board file.

   - at once, without the countdown: a **collapse in transmit bursts** (fact 46): the lowest reading
     taken in a burst since the last check at or below 3050 mV, and the highest of the last six ordinary
     readings, those between bursts, below 3510 mV. The six are the stock's cycle of 30 s: without them
     (after the start, after charging) there is no collapse, and readings less than 4 s apart count as
     one, the higher. The bursts' readings come from the strobe in layer 1's transmit window
     (`hal/adc_burst.h`), one in 12 bursts; without any the test isn't made. powerd logs `powerd:
     battery collapses in transmit bursts: low=… of <n> high=…` and switches off as "battery-empty".

   Above the floor, one reading under any other load cannot trigger shutdown. The stock firmware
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
   and never raises the level by itself. With a supply that gives nothing it converts on its own every 5 s,
   as on the battery: such a cycle lasts 30 s, and one low sample in it (a transmit burst), read
   six times, would pass the empty test's 10 s hold and switch the phone off.
   - **Charger in:** a capacity below 7 becomes 7; then a measurement at the gauge voltage before
     the plug + 30 mV, which only lowers it; the result is the plug-in capacity.
   - **Every 5 s check** (`gauge_charge_tick()`, the charging status of fact 41: 1 waiting,
     2 charging, 3 full, 4 fault, 5 paused; 1 in the rounds after an end that wasn't full, see
     "Full, or only ended"): full after a lower status → 100; charging after
     full → 100; charging after a fault or a pause restarts the estimate, and after any of the three
     the plug-in capacity is the capacity. **Charging raises the plug-in capacity** by 1 a minute up to
     80, and to 81 (or the capacity) when the pulsed path is near its target (−60 ≤ e < 10; FW89:
     not with an L from inside a pulse, which gets there at 60 to 70 %, so with the radio on never); a
     capacity below 80 becomes the plug-in capacity. So an unplug after a partial charge from nearly
     empty isn't low at once, and the first measurements take away what the voltage doesn't bear. Then, except while full, a measurement every 60 s (5 s at
     10 or below) that only lowers it.
   - **Charger out:** the capacity is kept (100 after a full charge) and falls from there as
     without a charger.
   A faked value restarts the gauge and its capacity.
8. **A fault with the cable in** (status 4) keeps the capacity, only lowered by the
   measurements, as the stock's. FW89 adds the empty test of step 6 there, so the alerts and the
   switch-off still come.

**Across a restart** (fact 47) powerd keeps the capacity, the estimate in mV and whether a charger was
in, packed in one number in FW89's own file `/data/fw89var/settings/battery` (not the stock's EEPROM
block). It is saved when the level shown passes a step of ten and at a switch-off or restart, never
for a faked battery. The next start's first readings keep the saved capacity when it is lower than the
voltage's and the voltage's level moved by no more than 25 points up or 33 down since, or a charger was
in at the save; otherwise the voltage decides, as after a change of battery. So a rest doesn't raise
the level at a restart, and a start with a charger in doesn't take the charging voltage's. The learned
offsets are not kept.

**The level shown while charging** (D121; `src/display.c`). Reporting only: `percent` rises while a
supply charges, `capacity` and everything the gauge decides (alerts, switch-off) stay the stock's,
whose gauge rises in steps of 1 a minute (step 7). From the plug-in level the estimate rises, never
falling while plugged, at most 2 % a minute at duty 100 (scaled by the duty), toward the curve's
level of L − 200 mV and, on the pulsed path below the cap, the duty's taper (90 at duty 95 to 99 at
duty 20); at most 99 until "full", 100 at "full". The 200 mV is L's lift over the resting voltage
while charging (224 mV measured at an E71's plug-in). With a supply that charges nothing, as
unplugged, it never rises: it holds while the voltage's level is as high, and never goes below the
gauge. SGOLD (no stock gauge yet) holds the level at plug-in as its gauge and shows the same
estimate. A held level at a plug-in (a 100 from a "full") starts at most at the voltage's level
before the plug, and at least at the gauge's plug-in value. The level after a charging check is the
same estimate as after a reading.

**Full, or only ended** (D121; `charge_end_tick()` in `src/display.c`). The regulator and the in-pulse
limit judge by the voltage in the pulses, which on a battery with a high resistance is 320 to 480 mV
above the resting one, so "full" can come at 60 to 80 %; the charge starts again below 4000 mV, a
round of full, wait and active about once a minute. The state machine, its logs and the history keep
their states. What the user is told waits for the first cycle after the end that lies at least 10 s
after the last current, pulsed or steady (30 to 60 s after "full"):

- **L at or above 4100 mV: full.** 100 %, "Charged", the gauge at 100, kept until the charger comes
  out or the charge stops for a fault or a pause; a top-up (the restart below 4000 mV) doesn't change
  it.
- **Below: ended early.** The state published stays "active" ("Charging") through full, wait and
  active. The level shown is the curve's level of that L, once it is higher than what was shown; each
  round's reading at rest can raise it. The gauge's capacity and plug-in value are raised to the same
  level, not to 100, and don't rise by the minute or by "near the target" (the in-pulse L says
  nothing about such a battery), so an unplug shows the same level as before it.
- 5 minutes of charging without an end is no round: the estimate goes on from there.

Between 4000 and 4100 mV the charge doesn't start again, and the screen still says "Charging" at 92
to 98 %. The verdict is logged once: `powerd: charge ended early|full rest=<mV>`. The SGOLD phones
use the same code with their own thresholds for the level.

**The level shown is about 10 above `capacity`:** that is the stock's own map (step 3):
`capacity=70 percent=80` is a stock pair.

**Why an estimate and not the reading** (steps 4–6): a cell's drop under load is large against the
curve. On an EL71 with an old battery, receive-only radio and the screen at level 1, the readings
fell from 3861 to 3777 mV in the first 20 s and to 3704 mV by 150 s, which is 69 → 16 % on the idle
curve, while 2.5 minutes at even 0.5 A take about 3 % of a 700 mAh cell. The curve is steep there
(3787 mV → 598 ‰, 3867 mV → 399 ‰ used): 150 mV of sag is 45 capacity points. With the screen on,
playback and the receiver scanning, readings under load fell to 3368 mV while the estimate was
3668 mV, so the stock's loaded cut-off (3400 mV) can't be tested against single loaded readings
([hw/battery.md](hw/battery.md) fact 39).

**The start's readings** (D126). One bad reading must not decide the session: the capacity it seeds
can only fall.
- **A low first reading is replaced:** for a fresh start's first 5 readings without a supply
  (`gauge_seeding()`), a median above the anchor raises the anchor, the estimate and the capacity
  to it; a median below it is the start's load, learned as in step 4. Never lowered here.
- **No low alert from them:** the policy takes the level as above the low alert while the gauge is
  seeding (5 readings, about 20 s). The empty rule keeps its own 10 s and 30 s holds (step 6).
- **The start's switch-off** (`battery-low-at-start`, charging.md fact 23) needs the median of
  5 readings 400 ms apart at or below `start_min_mv`, not one reading: the stock decides on the
  AMC cycle's mean, GetAkku(0, 3). Console: `powerd: low at start, median=<mV>`.
- **Diagnostics:** the session's first 5 readings log their ADC codes:
  `powerd: first reading <n> mv=… nominal=… codes=<normal>,<inverted> cal=<0|1> ret=…`, so a bad
  reading after a reset can be told from a conversion fault.

**Diagnostics:** without a supply, once the start's readings are in, a line when the level shown
and the level of the median reading without an offset are more than 20 points apart, at most
every 10 minutes: `powerd: gauge differs shown=<%> volt=<%> est=<%> mv=<estimate>
median=<mV> load=<0|1> offset=<without>/<under load> capacity=<n>`. Under a heavy load it is
expected (the offset at work); in a rested phone it shows the gauge and the battery disagreeing.
The regular line `powerd: battery mv=<estimate> raw=<reading> offset=<mV> load=<0|1> ...` shows the
offset in use. `mv − raw` is the offset plus the median's distance from that reading plus the
average's lag behind a falling voltage, so it can be well above `offset` while the readings fall.

**Limits:** the anchor is a reading under the boot's own load (the CPU, the display), so the
level can be a little high; discharge during a 2-minute learning goes into the offset under load
and shows at the next rested minute (the screen off) or the next start; a load FW89 doesn't
classify that comes on slower than a step (a dedicated GSM channel, which FW89 doesn't open in
receive-only) shows as discharge, at the stock's average's rate; a lasting step under load is
taken as load until the next rest, at most 300 mV. A phone used without a screen-off minute for a
long time keeps the offset learned at its start, so a heavy load running at the end of those 2
minutes keeps the level high until the next rest. The level can fall several points at one
measurement, as the stock's does.

**Emulator levels:** the tests run at `tools/emu/emu.py`'s 3800 mV, each with the cut-off its
dump's stock learned: EL71 3802 mV → 52 %, S75 3772 mV → 37 %, S68 3830 mV → 63 %. At 3700 mV:
EL71 3715 mV → capacity 15 → 18 %; S75 3686 mV → capacity 11 → 13 %; S68 3631 mV → capacity 3 → 3
%, low, not empty. The stock EL71 shows 15 % at its own reading of 3746 mV (fact 23), with its
adapted cut-off; the stock S68 shows 2 % at the same 3631 mV and runs on (fact 27).

**The empty voltage** (`src/cutoff.c`; hw/battery.md facts 48-51) adapts to the phone's battery as the
stock's does. powerd starts with the pair of cut-offs it learned itself (`/data/fw89var/settings/battery`),
else the pair the phone's stock firmware learned (EEFULL block 0x13E5, only read), else the board's
defaults (idle: EL71 3480, S75 3450, S68 3485 mV); a pair outside the board's limits isn't taken. On a
dedicated channel without a charger each sample gives a drop, from the reading between transmit bursts to the
lowest in them (at least 11 readings), and its power control level. From the third drop of the session on
every sample, in a call or not and with a charger too, works out the loaded cut-off from the last drops and
from it and the present temperature the idle one, so the empty voltage rises when the phone cools after a
call. Of the last three drops and of the last three temperatures the middle one counts: one wrong reading
changes nothing, also when it is a call's last. The idle one is the gauge's
cut-off in steps 2 and 6, always within the board's limits (EL71 3260-4050 mV). powerd logs `powerd: empty
voltage idle=<mV> loaded=<mV> from <FW89|the stock|the board|bursts>` at the start and at a change of 10 mV.
Unlike the stock: one pair for all bands; the drops expected at the lower levels stay the board's table,
they aren't learned; the rise from the loaded to the idle cut-off is the EL71's battery type 2 on every
board, as FW89 doesn't identify the battery; the band is the serving cell's; the loaded cut-off isn't
compared itself, step 6's floor stays the lowest one.

Not used, and why:
- the loaded curve and the loaded cut-off under load: they depend on the stock's measurement of the
  load, which FW89 doesn't have; FW89 learns the load's offset instead (step 4) and uses the
  lowest loaded cut-off as the floor of step 6;
- the battery type (the curves per type, fact 14): FW89 uses the curve the stock picked on each
  phone; identifying the type on real phones is an open question in battery.md;
- the stock's two class averages: FW89 keeps one, of the estimate (step 4), with the limits of
  the stock's class without load, which is what the estimate stands for.

**Open:**
- To test on a phone: a call of some minutes on battery; the `empty voltage` lines should settle near the
  pair at the start, when that came from the stock.
- To test on a phone: an empty battery in a call. `powerd: radio off 0 in <ms> ms` should stay below
  2000, the call end for the other side, and the last lines and the settings be saved.
- To test on a phone: after a call, `battery collapses` lines should be rare; many of them on a good
  battery would mean that the collapse voltage is reached by a normal burst's sag.
- To confirm on a phone: the screen's real sag (under 20 mV in one EL71 log), and that a minute with
  the screen off is enough rest for the readings to stand for the rested voltage.
- Whether the floor leaves enough margin for flash writes on an aged cell.
- Starts that read far too low without a load: an EL71 read 3600 mV unloaded and 3440 mV with the
  screen after a PMIC watchdog switch-off (3777 mV before, 3861–3902 after), and once 2729 mV at a
  plug-in. The drop came only without charge current, so the battery was under an extra load or
  behind a resistance (a re-seated battery, or a load left on by the reset). The codes in the
  start's lines will tell a conversion from a real voltage.

## Alerts and switch-off

As in the approved UI design ([ui/README.md](ui/README.md), low-battery and battery-empty):

| Level | Without a charger | powerd | UI |
|---|---|---|---|
| > 10 % | – | re-arms the low alert | – |
| ≤ 10 % | once, then once more after 5 min | `POWERD_EVT_ALERT` LOW | "Battery low" dialog |
| at the cut-off (any level) | once | `POWERD_EVT_ALERT` EMPTY | the 10 s countdown dialog, then the switch-off |

While the level stays low without a charger, "Battery low" comes once more after 5 minutes
(`POLICY_LOW_REPEAT_MS`). After the second warning powerd schedules no more reminders until
the low state clears. Charging cancels the timer. If the level is still low at unplug and the
reminder is still pending, its five minutes start over. The empty alert takes precedence.
An alert that comes
while the UI's boot screen is up, or before the UI started (it reads the level from
`POWERD_REQ_STATUS`), is shown when the boot screen closes.

When the empty level clears (a charger, a faked value above the cut-off), powerd cancels its own
switch-off and its next `POWERD_EVT_BATTERY` says so (`alert` no longer EMPTY): the UI closes the
countdown dialog, as the stock sends "empty off" when charging starts (facts 25–26).
A charger that charges (not a latched fault, not inhibited) clears the countdown even when the
voltage read fails.

**A supply that charges nothing** (D120): USB from a PC, a
paused charger (`inhibited`: the temperature, no reading, Q) and a phone whose stock charging
isn't decoded (`inhibited` "unsupported") count as no charger for the alerts, and so does a charger
that waits for a battery of 40 to 45 °C to cool (`wait`, reason `temperature`): the gauge falls as
on the battery, the low alert and its single reminder come, and the empty alert switches the phone off.
`policy_sample()` hands the gauge `GAUGE_FAULT` for them, as for a fault; `charging` is false.
Only wait (for any other reason), active and full are a supply that powers the phone
(`charge_supplies()`). The
last reading stays visible. A failed read by itself does not cancel the countdown. If nothing
has switched the phone off 15 s after the EMPTY alert (no UI, a stuck UI), powerd does it itself
("battery-empty").

### SGOLD battery protection

SGOLD samples every 2 s. During discharge the displayed percentage uses the median of five
readings under the same load (`src/sgold_gauge.c`). The first reading supplies the initial level.
While the window refills at a load change, the previous level stays on screen. A dark screen with
no playback gives a rested baseline. The first full window with the screen lit or audio playing
measures the drop from that baseline. The display adds back up to 60 mV of that drop for this
load, capped at the rested voltage and half the margin above the low threshold. Further falls
count as discharge. A 6 mV margin on either side of a voltage step prevents
the percentage oscillating at the boundary. Charging clears the estimate.

The raw voltage and capacity remain available. Updates require both the displayed percentage
and the uncompensated level to meet the minimum when discharging. The alerts and cut-offs use
the uncorrected median (`src/sgold_low.c`). During low and empty alerts the display also uses
that median directly.

- **Low:** the level at 10 % or less (below 3676 mV), until it is back at 20 % (3700 mV): a load
  alone moves the voltage by more than one step.
- **Empty:** at or below 3450 mV without load for 30 s, or at or below 3180 mV at any load for 10 s.
  Both are FW89's choice: below the stock's 0 % (3550 mV) and at the lowest cut-offs of the SGOLD2
  boards. They have not been checked against a real battery running out.
- A supply that charges ends both. One that charges nothing doesn't, as above.
- There is no start check: a phone started with an empty battery shows the alert and switches off.
- A phone no board knows has no battery reading, so no protection either. The UI then shows no level
  (`FW89_BATTERY_UNKNOWN`), and Erase drives and Drive sizes ask for a full charge first.

Empty is the cut-off only, as in the stock (facts 20–21): its 0–10 level reaching 0 (≤ 5 %)
raises its low message, not the empty one. A level alone never switches off: the stock S68 shows
2 % at 3631 mV and runs on (fact 27).

**Start check** ([hw/charging.md](hw/charging.md) fact 25): a battery at or below 3200 mV
(`start_min_mv`) switches off at once without a charger ("battery-low-at-start") and starts in
charge-only mode with one. For a start by an alarm the empty voltage counts instead if it is higher
(the stock doesn't look at the battery): the phone would ring, switch off empty and start again for
the snooze. A reading below 2500 mV is taken as a broken measurement and ignored.

**Switch-off** (`POWERD_REQ_POWEROFF` from the UI, or powerd's own reasons), in this order:

1. Charging stopped, since nothing supervises it from here on, vibration off, `POWERD_EVT_SHUTDOWN`,
   the radio off, Bluetooth off. The network gets 5 s to answer the detach, as in the stock, and with an
   empty battery 2 s: each burst until then may be the one the battery collapses in, before anything is
   saved. In a call the detach goes out on the open channel and is answered well within that. If layer 1
   doesn't stop, powerd goes on after 2 s more. A restart does the same: the
   reset comes with every window closed, as in the stock
   ([hw/watchdog.md](hw/watchdog.md) fact 36). From here on nothing turns the radio on again, also not the restart of
   layer 1 after a DSP that hung.
2. For powerd's own reasons, 1 s since step 1's event for the UI's shutdown screen.
3. audiod stopped.
4. Work on files that runs is waited for (at most 3 minutes), so that none is cut:
   - Files' operations and the SDK's background work, which the UI has cancelled with its shutdown
     screen, and a change to the installed packages, which ends (an update that still downloads is
     cancelled). Who does such work says so (`safefile/unfinished.h`), and from here on nothing new
     begins.
   - What a PC wrote to the USB drive is saved (`storaged_usb_finish()`).
5. mediad's queue and place (the UI has asked for them already, before the battery history: on a full
   `/data` there isn't time for them after it), the queued settings and the charging log written, then the system log, then `sync()`.
6. `power_off()`: flash writes stopped (at most 5 s for a running operation), PCM stop, DSP down,
   supplies off, backlight off, panel sleep, PM_CHARGE_UC low, PMIC POWEROFF
   ([hw/pmic.md](hw/pmic.md#switching-off)).

A switch-off requested in normal mode with any supply in (USB and a paused charger too) and no
latched charging fault goes into charge-only mode instead: powerd leaves an empty
`/data/fw89var/.offline-charge` and restarts. The next start removes it and enters charge-only mode,
or switches off if the supply has gone. SGOLD does the same.

The UI stops drawing once it asked, so the panel isn't written while it is put to sleep. When the UI
switches off (*Switch off* in the idle screen's Phone menu, the end of the countdown), its shutdown
screen shows the steps in this order: "Stopping audio" while the UI stops audiod itself (only if
something is playing or paused), then "Saving files"; it draws that last frame and then asks powerd.
For powerd's own reasons the UI can draw only once and shows the first step that applies.

**Time limit** (`off_limit.h`): a write on a full `/data` can take the file system many seconds. So
the steps before "sync" have 12 s together, and the saving and `sync()` 12 s more; step 4
has its own limit. A thread at 216 gives the heartbeats of every
watchdog client meanwhile, since the UI may be waiting for the same file system. When a limit
passes, it logs "files not saved in 12000 ms, going on" and does step 6 (or the restart) itself.
`power_off()` stops the flash writes first, so what was saved before stays whole; a file being
written keeps its old version (`lib/safefile`). The SGOLD's powerd has one 12 s limit for its steps,
and so has the UI where it switches off without powerd (the S66's RAM image).

The limit ends where `power_off()` or `power_restart()` begins. Their steps after the flash is stopped
(charge gate, sound, light, panel, the PMIC's request) wait for locks without a limit, and a busy thread
can keep the one that holds them from running (there is no priority inheritance). So the PMIC's watchdog
is served once more before them and then no longer (`platform/power/going_off.c`, on every phone): if they
hang, the PMIC switches the phone off about 3 s later. Before that the console's queue is sent, at most
178 ms of it ([hw/pmic.md](hw/pmic.md#switching-off), step 1), so a tester's log has the last lines.

The UI saves the battery history on a thread of its own and waits 2 s at most for it before it asks
powerd.

**Restart** (`POWERD_REQ_RESTART`, *Restart* in the Phone menu; `fw89 restart` on the debug console
without powerd): the same steps with "Restarting…" on the UI's screen (`powerd_shutdown`'s `restart`
field set), then `power_restart()`: flash writes and PCM stopped, the SIM shut down (2 s), the
backlight off (on the EL71 and E71 with the boost confirmed off), and the stock's SCU reset
([hw/watchdog.md](hw/watchdog.md) facts 24–26). The DSP is sent nothing, as in the stock. If the SIM
doesn't shut down or the boost isn't confirmed off, the phone switches off instead. The SGOLD phones
restart the same way with their own stock's reset
([hw/sgold-s66-power.md](hw/sgold-s66-power.md#restart)), but not from a RAM boot, which has no *Restart*.
The supplies stay on and the PMIC keeps the phone
running through the reset; the boot ROM and the bootcore start the flash's firmware again. A
RAM-boot FW89 can't be reloaded that way, so the phone comes back in its stock firmware. Before the
sync powerd leaves an empty `/data/fw89var/.restart`. The next start removes it. On SGOLD2
the pair of retained SRAM words written just before the SCU reset confirms a restart. A request
that ended in a power cut is logged as `requested but no warm reset`. Only a confirmed restart
overrides the cable start reason. A battery at or below
the start minimum still gives charge-only mode, or a switch-off without a supply. Console:
`powerd: restart request`, `powerd: sync`, `power: restart`. No SGOLD phone's restart is proven yet, so
their next start also says how it went, from the SCU's reset status: `powerd: restart worked, reset status
........`, or `powerd: restart FAILED: the phone went off and was switched on, reset status ...`. Any other start logs
`powerd: reset status ........` alone.

**Update** (`POWERD_REQ_UPDATE`, an `.upd89` file installed from Files): refused below 30 %, with a
charger too, else the restart's steps with the radio off, then the updater in place of the reset
([updates.md](updates.md)). On SGOLD at any level where FW89 can't read the battery.

## Backlight, keypad lock, sleep

Settings, namespace `power` (`SETTINGS_NS_POWER`, `/data/fw89var/settings/power`), through
`fw89_sys_get/_set` (`FW89_SYS_BRIGHTNESS`, `_BACKLIGHT_S`, `_AUTOLOCK_S`):

| Key | Default | Range | Source |
|---|---|---|---|
| brightness | 5 (1 in RAM-boot images, D38) | 1–5 | D26 |
| backlight_s | 30 | 5–600 | the UI mockup's default (list 10/15/30/60/120/300 s) |
| autolock_s | 0 (never) | 0 (never)–3600 | FW89's choice (list never/30 s/1/2/5 min) |

`erase_suspend` (0, 0–1) in the same file isn't in Settings: it lets a read of `/data` suspend an
erase ([storage.md](storage.md), "Reading while a block is erased"). `fw89 powerd set erase-suspend 1`
sets it.

- The screen stays dark at start until the UI has drawn its first frame and sends its first
  activity.
- Every key the UI receives restarts the timers (`POWERD_REQ_ACTIVITY`).
- After `backlight_s` without keys the backlight dims to level 1; 5 s later it goes off.
- While the backlight is off the UI draws nothing and its animations stand still (`set_dark()` in
  `ui/sdk/sdk_ui.c`): a title that scrolls on the player's screen would keep the CPU awake for
  nobody. The key or event that lights the screen has all of it drawn anew.
- With the backlight off, the first press of a key only lights the screen: the UI drops the press,
  its repeats and its release. Volume, play/pause and END act at once.
- After `autolock_s` without keys powerd sends `POWERD_EVT_AUTOLOCK` and the UI locks the keypad,
  but only on the idle screen with no overlay or system dialog. An error or a notice there doesn't
  hold it off: it waits behind the lock. Anywhere else the UI keeps the event until the next key and
  locks when the idle screen comes back by itself, after a call for example. After a key powerd
  sends it again once `autolock_s` has passed.
- When audiod isn't playing, powerd idles the DSP and stops its clock (`dsp_power_down()`, D29) 4 s
  after its last user, as the stock does, and at once when the backlight goes off. Anything that
  needs the DSP wakes it: `dsp_pcm_start()` and every DSP command hold it awake
  (`dsp_power_hold()`), and `dsp_power_down()` refuses (-EBUSY) while a hold or PCM is active. With
  the screen on powerd looks once a minute while something holds the DSP, and as soon as the
  backlight goes off. While the screen is off it tries again only after an event it gets (a bus
  message, a charger event, a policy action), at the earliest 5 s after the last try: whatever woke
  the DSP reports its change on the bus. That covers playback, a beep, layer 1 (which holds the DSP
  while the radio is on) or a call that ends after the screen went off. `powerd: dsp busy -16` is
  logged once per screen-off, and `powerd: dsp gated 0` each time it succeeds. To test on a phone, with the radio off and the screen on: 10 s without
  sound, then a key beep, a song and a ringtone preview each start whole and without a click, on the
  loudspeaker and on a headset.
- `POWERD_REQ_SCREEN_OFF` turns the screen off after the delay in its `value` (ms), which any
  activity cancels (D143). The UI sends 0 for a key's action *Screen off* (D213) and 3000 when
  the keypad locks, by # or by the auto-lock: the backlight state goes to off as after the timeout
  (published, the DSP gated as above), the keypad lock's timer goes on, and the next key lights it
  as above.
- `POWERD_REQ_SLIDER` (EL71, SL65) says where the slider is, from the UI at its start and on each move.
  Closed, the keypad's light stays off at every level ([hw/backlight.md](hw/backlight.md) fact 12);
  opening it counts as a key, so the screen lights. The UI adds the keypad lock
  ([ui/README.md](ui/README.md#conventions)).
- `POWERD_REQ_INHIBIT` stops the timeouts: the UI sends it while a test holds the screen
  (`test-cfg hold=1`) or while it is paused (`ui-pause`).
- A backlight write that fails (`display_backlight_set()` < 0) is logged
  (`powerd: backlight level=N error E`) and tried again every 100 ms, up to 5 times, also while
  inhibited; a refusal that stays (-EPERM: the S75's boost without the W2182, D46; -ENODEV;
  -EINVAL) is not.
  Keys on a screen powerd counts as lit change nothing, so without the retry a failed "screen on"
  would stay dark until the next screen change. After any failed write `hal_light_display()` writes
  the stock's whole on sequence again ([hw/display.md](hw/display.md) facts 34, 49).

On SGOLD2 the display and keypad fade together from dim level 1 (PWM 8) to zero
at the end of the five seconds. Each step takes 28 ms ([hw/display.md](hw/display.md)
fact 35). Late ticks skip steps. A key restores the configured level immediately.
Explicit screen-off requests bypass the fade. The timeout remains configurable.
With the light off the JBT6K71 (EL71, E71) goes into the stock's reduced power mode, which keeps the
picture and takes drawing, and is back in full power before the light comes on, about 15 ms later
([hw/display.md](hw/display.md) fact 88). The other panels stay awake.

The SGOLD flash image's powerd (`src/sgold_powerd.c`) runs the same
policy for the screen: activity, screen-off, inhibit and the three settings. The brightness levels,
the dim level and the fade write the same PWM values as on SGOLD2, on the stock's 0x50 scale (the
CX70's level 5 is the full 0x50) ([hw/backlight.md](hw/backlight.md) fact 10, "What FW89 does"). On
phones without a battery reading (one no board knows, `platform/power/sgold_battery.c`) it runs the screen policy alone and answers the status request
with -ENODEV. The SGOLD RAM image has no powerd; its input thread turns the light off after 15 s.
With the light off and the idle screen in front (`POWERD_REQ_MAIN`), it puts the panel into the
stock's reduced mode after that phone's time and back when either ends
([hw/sgold-small-panels.md](hw/sgold-small-panels.md#the-panels-reduced-mode)).

## Start, boot screen, charge-only and alarm mode

`fw89_main` starts the UI right after powerd in every mode: `powerd_start()` has brought
the display up for the backlight, so the boot screen is on from that point. In a normal start the
DSP, audiod and mediad start under it; `ui_started()` then lets it close (after at least 1.5 s),
and `fw89_main` prints `fw89_main: ui <ret>`. Telephony, USB and cable OBEX start after this
line on a normal boot. Tests that need them must wait for the respective service.

The charger start reason (`POWER_START_CHARGER`) is latched early in boot. If the cable is already
absent when powerd samples it, powerd syncs and switches off with `charger-removed` before starting
the UI. Waiting for a disconnect event would miss [removal during startup on the
S68](hw/board-s68.md#charger-removal-during-startup). When the charger alone started the phone and
is still present ([hw/charging.md](hw/charging.md) facts 23, 25), `powerd_start()` returns
`POWERD_MODE_CHARGE`. The UI shows the charging screen (battery with the level pulsing, percentage,
"Hold END to switch on"); the DSP, audiod and telephony wait on a thread in `powerd_wait_normal()`.
Holding END sends `POWERD_REQ_SWITCH_ON`: powerd publishes `POWERD_EVT_MODE` normal, the rest of the
start runs and the UI shows the boot screen until that thread calls `ui_started()`. In charge-only
mode powerd calls `power_charge_only()` before the rest of the start can run (D97): SUPPLY_ENABLE_1
= 0x0D, the stock's value at start ([hw/pmic.md](hw/pmic.md) fact 4), and the clock of the DSP that
isn't booted gated (`dsp_park()`); console `power: charge-only supplies <ret> dsp <ret>`. Switching
on boots the DSP, which clocks it again, and the audio set-up writes 0x1D. Taking the charger out in
charge-only mode switches off ("charger-removed", fact 26).

**Alarm mode** (`POWERD_MODE_ALARM`) is a start by the RTC's alarm
([hw/alarm-stock.md](hw/alarm-stock.md) facts 16-19; what the user sees is in
[ui/README.md](ui/README.md#alarm)). The DSP and audiod start for the sound
(`powerd_wait_sound()`); mediad, telephony and the rest wait in `powerd_wait_normal()`. The UI ends the mode
with `POWERD_REQ_ALARM` 0: powerd switches off ("alarm"), or goes to charge-only mode with a charger
in. `POWERD_REQ_SWITCH_ON` leads to the normal mode, as from charge-only mode. An alarm that rings in
charge-only mode makes it alarm mode (`POWERD_REQ_ALARM` 1).

- **No loop of starts:** `rtc_start()` disables the alarm that has fired before anything else runs.
  The next one is armed by the UI only once it has read its alarms.
- **A restart by FW89** (`power_restart()`) is a normal start, also when an alarm came due meanwhile:
  the UI then rings it over the idle screen. After a crash or a watchdog reset in the second of an
  alarm the phone is in alarm mode, as in the stock: the RTC doesn't tell whether it was off.
- **The SGOLD's powerd** has the same start modes, from its phones' own decision, which is the EL71's
  ([hw/sgold-s66-power.md](hw/sgold-s66-power.md#the-start)). It leaves the supplies as they are in
  charge-only mode, and a phone whose battery it can't read always starts normally, as does one whose
  storage has yet to be set up. The SIM waits with the telephony for the normal mode.

## Charging supervision

> **Safety.** Charging on hardware is not bench-checked, and tests on the EL71, S68 and S66 are on hold.
> See the [open overvoltage issue](hw/charging-overvoltage.md) and "First charge on hardware" below.

**Policy** (D98): FW89 charges exactly as the phone's own stock does (requests, register writes,
thresholds, timers, conditions), with stricter fault handling. A phone is not charged until its
stock's inputs are decoded: `charging.enabled` in `boards/<b>.toml` (`R65_CHARGE_ENABLED` for the
SGOLD) and `power_charge_supported()`; elsewhere the supply shows as paused, "unsupported".

| Phones | Charging | Hardware |
|---|---|---|
| EL71, S68 | enabled | **tests on hold** ([overvoltage](hw/charging-overvoltage.md)) |
| E71 | enabled (its stock is the EL71's code and tables) | charged; the PMIC once switched it off on overvoltage with the radio on |
| S75, C81 | enabled | not recorded |
| the 16 SGOLD phones | enabled ([D120](decisions.md), [charging](hw/sgold-s66-charging.md#the-phones)) | S66 reported a previous [overvoltage shutdown](hw/charging-overvoltage.md) |

RAM-boot images never charge. Only a wall charger (class 1, IRQ_STATUS_1 bit 0) charges: USB needs
the USB stack's negotiation and the car kit (class 4) an accessory identification that FW89 doesn't
have, so they are refused and logged ("unsupported").

**The supply's settle time** ([hw/charging.md](hw/charging.md) fact 76, D126): a charger or a USB
supply is reported to powerd's charging and gauge after the PMIC's state has held 397 ms (the
stock's 86 OS ticks), its going at once (`charger_settle()`; the loop waits for the deadline). The
PMIC's USB bit seen for a moment as a plug comes out is never reported. platform/power's
`charger: …, events` lines still show every event.

**A "none" stops the current at once** (fact 77): platform/power stops the pulses and drives
PM_CHARGE_UC low before anything else, and powerd (the SGOLD's too) reports "none" for any such
event since it last looked, even when the charger is back by then, so the charge starts again after
the charger's 397 ms.

**The machine** is the stock EL71v45's (facts 28–51), in `src/charge.c`, on the stock's AMC cycle
(`src/amc.c`). powerd asks `power_charge_request()` for the current in mA; platform/power turns it
into the stock's code and register writes. The EL71's and E71's stocks clear, then set
CHARGE_CONTROL's bits; the S75's, S68's, C81's and the SGOLD's write its value once.

**The charging tick and the AMC cycle** (D107; facts 54, 55, 69–75). While a charger is in, GPTU1
interrupts every 60/13 ms, the stock's OS tick (`hal/charge_tick.h`; its clock measured against the
STM as the system tick's). The interrupt walks the stock's 89-slot channel ring (fact 71) and, on
the 44 battery slots, converts the battery at the end of the tick, before it switches PM_CHARGE_UC
(`hal_adc_measure_irq()`; skipped while a thread converts). powerd's `battery` thread sorts the
samples into cycles: 700 ms while waiting or charging, 30 s otherwise (fact 69), a slow cycle
converting only its last lap. The last cycle's lowest sample is L; H is the highest sample of every
cycle since the last check (`amc_take_high()`, facts 32, 56), so a peak anywhere in the 5 s counts. A
cycle without a battery sample keeps the last values (fact 73), as does H at 2800 mV or less. This is
the stock's charge-only sampling (ADC mode 2, fact 74) in every mode; the stock's sampling once per
paging block when camped (fact 73) is not done. The stock's mode 2
converts every 5.188 ms, free of the pulses (fact 74); FW89 converts one slot a tick, at the tick's
end, so at duty 95 its L has the off tick's full 4.6 ms of rest where the stock's best off-period
sample has 0–4.6 ms (median 3.8 ms, simulated over 700 ms cycles); both catch one in every cycle.

**Samples in transmit bursts** (fact 78). A burst pulls the voltage down by its current through the
battery, so a sample in one shows the battery emptier than it is and would keep the current on longer.
The TPU driver knows the running window's TXON and TXOFF (`hal_tpu_transmitting()`), and the tick marks
a conversion that overlaps them or the half millisecond after. A marked sample stays out of L and the
in-pulse L; H still takes it. A cycle with nothing else counts as one without a battery sample. The tick
is as long as a GSM frame, so one that meets a burst would meet every one: after a marked sample one
tick is 2 ms short, which moves the next samples (and once, by 2 ms, the pulse) out of the burst.

**With the radio on, and the in-pulse limit** (D121). While layer 1 runs the check's L is the
cycle's lowest sample taken in a pulse (when it has one), as the stock's camped L mostly is at a
high duty. After the regulator, on both forms: H above 4250 mV keeps the duty from rising, above
4280 lowers it 5 a check, above 4350 by H − 4280 (at least 20); a duty of 20 or below ends the
charge as "full". Each such check logs `powerd: charge peak limit=hold|back-off|hard high=…
duty a>b`, only when the limit lowers the regulator's duty. A new cycle rate starts a new cycle, so
the first slow cycle after "full" holds no sample from the last pulses. With the radio on FW89
therefore charges more slowly near the top and may stop at a lower voltage, then restart. The
PMIC's VBATT overvoltage threshold is not known: 4426 mV in a pulse has been seen without a trip,
and it trips on in-pulse peaks FW89 may not sample.

**Inputs.** Every 5 s with a supply in (`CHARGE_TICK_MS`, the stock's 1083 ticks), powerd reads
the board temperature (`power_temperature_read()`) and runs one check on H and L. Both get the stock's correction for a cold or warm board (fact 32; T in 0.1 K):
2·(2930 − T)/10 mV below 20 °C, 5·(T − 3130)/10 mV above 40 °C. Three more inputs stand in
for the stock's own:
- **busy:** a call in any state from ringing or dialling to held, from `TELEPHONY_EVT_CALL`, for the
  stock's layer-1 state 0x10, a dedicated channel (facts 43, 49);
- **channel:** a dedicated channel without a call (a location update, an SMS, a supplementary
  service), as layer 23 has it at the check (`telephony_dedicated()`). It selects the on/off path only
  while L is below 4100 mV: above that the on/off path would go on with the full current up to 4200,
  without the in-pulse limit, and FW89 stays pulsed where the stock doesn't. It doesn't stretch the
  deadline;
- **the sampling health Q** (`amc_health()`), 0–100, the AMC's count (facts 42, 83): +1 per cycle with
  a battery sample; without one −1 per 8 fast cycles (5.6 s) or per slow one. It goes by the time, so it
  also falls when the sampler thread itself has stopped.

**States** (`enum powerd_charge_state`, numbered as the stock's status values, fact 41):

| State | Entered | Current | Left |
|---|---|---|---|
| none | no supply | 0 | a supply → wait (a wall charger on a supported phone) or inhibited "unsupported" |
| wait | a charger; full and H < 4000 mV (or the lower level of "The steady path"); reason `temperature` while the battery is at 40 °C or above | 0 | H > 4150 → full; not OK → inhibited; battery below 40 °C → active (the start) |
| active | the start: elapsed 0, deadline 2160; the path chosen; I = the ceiling and duty 100 if L < 3600, else I = 0 and duty 20; L ≥ 3900 → the steady path | the regulator's | tested in this order: the deadline → full if H > 4150, else fault "timeout"; not OK → inhibited; complete → full |
| full | above | 0 | H < 4000 → wait |
| inhibited | not OK (the window, the board above 60 °C, Q below 80), no fresh temperature, no battery sample since the supply came, or an unsupported supply | 0 | the next check that is OK → the state before, with no current until the check after |
| fault | L > 4250 for more than 10 checks; the timeout; a refused or failed write | 0 | only the supply taken out |

**The regulator** (facts 37, 38, 44), chosen again at every check:

| Path | When | Ceiling | Each check | Complete |
|---|---|---|---|---|
| stepped | the board correction isn't 0 (below 20 or above 40 °C) | 450 mA (code 4) | L < 4100: I + 450, at most the ceiling; L > 4200: I − 450, or 0 when I ≤ 900 | I = 0 |
| pulsed | else | 0xFFFF (code 5) | e = L − (4200 − the battery correction − (100 − Q)·10, at most 4240): e < −500 → duty 100; e < −60 → +20; e < 10 → −e/3; else −e; 0–100, at most 95 with H ≥ 4100 | duty ≤ 20 |
| on/off | busy, or channel with L < 4100 | 0xFFFF (code 5) | L < 4100: the ceiling; L > 4200: 0 | I = 0 |
| steady (FW89's own, SGOLD2) | another path complete or H > 4280; a start with L ≥ 3900 | 400 mA (code 4) | L > 4200 or H > 4280: I − 100, or 0 when I ≤ 200, and that is the new ceiling; L < 4100: I + 100 | I = 0 |

**The steady path** (D208; `regulate_steady()`). The end of a charge on the EL71, E71, S75, S68 and C81.
The PMIC's own current lifts the voltage in a pulse by 320 to 480 mV over the resting one at any duty
([hw/charging.md](hw/charging.md) fact 81), so pulses meet the in-pulse limit at 3.7 to 3.95 V at
rest. When another path is complete or H passes 4280 mV, the charge goes on with a programmed current
and PM_CHARGE_UC high throughout: I = 400, 300, 200 mA, which are codes 4, 3 and 2 (400, 300, 150 mA),
one step down at each check above 4200 mV, off from the last. The numbers are the stock's USB rule
(facts 30 and 37: 100 mA steps, 4100 and 4200 mV); only the ceiling never rises again, because code 2 is
50 mA below its step and the current would go to and fro. A charge that starts with the battery at 3900
mV or more takes this path at once. It lasts to the end of the charge, in a call and on a cold or hot
board too: it is below the current of every other path and has no pulses. Everything around the
regulator stays: the temperature window, the deadline and its stretch in a call, the overvoltage guard,
lost readings, a refused request, and what drives PM_CHARGE_UC low.

- **The probe**, before each steady stretch, a check for each L: no current, 150 mA, no current, 150 mA,
  and at a plug-in's first one 400 mA after that. The phone's own load only lowers L, so the highest of
  the readings count, and "not limited" needs every comparison of two neighbours to say so, in up to four
  rounds.
  - 150 mA lift L by 170 mV or more: that is 1.1 ohm, or the PMIC's own 650 mA through 0.26 ohm; the
    batteries measured have 0.3 to 0.45. Not limited. Above 4280 mV one reading is enough, and with the
    probe's current on a cycle with L above 4280 mV brings the check at once: an ignored limit lasts
    up to about 2 seconds there instead of 5.
  - 400 mA would come over 4280 mV by the resistance found (0.6 ohm at 4.10 V at rest: 4340): 150 mA
    stay, `powerd: charge steady current stays at 150 rest=<mV> code2=<mV>`. The probe comes again after
    10 minutes, as the phone's load may have misled it.
  - 400 mA lift L by less than a quarter of their whole lift over 150 mA's (250 of 400 parts are due), and
    by 100 mV or more over the one at rest (less is a weak charger): not limited.

  The result is in the log when it is found: `powerd: charge steady current limited|NOT limited rest=<mV>
  code2=<mV> code4=<mV>` (−1: not tried). A later "NOT limited" replaces "limited".
- **Not limited:** until the next plug-in the phone charges as it did before the steady path: the
  stock's pulses with the in-pulse limit, a restart below 4000 mV, no hold-off. A model of 6 hours from
  3.7 V gives the same level as without the steady path, within 1 %. The charge that found it goes on
  with pulses in the time it has left, unless its pulses had already come to their own end. One thing is
  added in that charge only: if the pulses' peak would pass 4350 mV (1.7 times the lift found), it ends
  instead. That matters from 4000 mV up, where the battery then waits for the restart; below, the next
  charge follows at once, and later charges start with pulses without an estimate.
- **What misleads the probe.** With load changes of 250 to 400 mA from check to check, a model gives "not
  limited" wrongly in up to 0.6 % of the charges begun at 3.95 V and 1.7 % near full; an ignored current
  is always found from 0.26 ohm up while the load is steady. A battery above about 1.13 ohm is always
  judged "not limited", as 150 mA lift it by 170 mV: it can't be told from an ignored current at 0.26
  ohm. It then charges as before the steady path, no worse and no better.
- **No round a minute:** while the current is limited or not yet judged: if H is below 4000 mV within 30
  minutes of the end of a charge shorter than 5 minutes, the next start waits until H has fallen 80 mV
  more (`powerd: charge starts again below <mV>`). After any other end the restart is the stock's, 4000
  mV.
- **Expected** (a model of two batteries, `test_charge.c`): from 13 % the pulses end after 33 min on the
  S75's battery (3 min on an EL71's), full after about 90 (110) min at 4.14 (4.12) V at rest, H at most
  4.28 V once and 4.2 V after; three charges in 12 hours with the phone taking 30 mA.
- The path doesn't depend on the tick's speed (fact 82): it has no pulses, and L, H and the 5 s come from
  the readings and the system clock.

**The ceiling** is the path's at the start (fact 37). Later a change of path only lowers it: a charge
begun with the board below 20 or above 40 °C stays at 400 mA to its end, as the stock's, and one whose
board gets cold or hot later drops to 400 mA for good, which the stock doesn't do. A pause keeps it; a
new start (a replug, or the restart after "full") sets it again. At 400 mA a large battery can reach
the 3 h deadline, which stops the charge.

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

On the EL71 and E71 the clear and the set are a read-modify-write each
(`hal_pmic_charge_current()`); the other phones write the resulting value once
(`hal_pmic_charge_write()`). Either is done only when the code differs from
the last one written. PM_CHARGE_UC then goes high, unless the pulses run. A USB supply, an
unsupported phone or a failed write drives PM_CHARGE_UC low and returns an error, which powerd makes
a fault ("refused").

**Temperature** (fact 33): the battery is taken as the board less 3 K. It is OK when 0 °C <
battery < 45 °C, 5 K narrower on each side after a failed check. A start needs the battery
below 40 °C; until then the state stays at wait. The board may be at most 60 °C. A failed
reading, or none at all, is never replaced by the last good one: charging pauses
("no-temperature").

**When the battery isn't measured any more** the last L and H hold, as in the stock (facts 83–85):
- the pulses go on by them, and from the last reading on Q takes 10 mV off their target every 5.6 s. With
  L above about 4040 mV the charge ends as full on the way, at 4100 mV after 80 s; below that it pauses
  with Q at 79 ("no-voltage"), at most 124 s after the last reading, and goes on once Q is back at 80;
- the steady path, which the stock doesn't have, ends by the same rule: the threshold of 4200 mV falls with Q
  in the same way, and at 79 it pauses. So with any L its current, at most 400 mA, ends no later than the
  pulses' would (`test_unread`). An old reading never raises it, nor decides the probe: while the limit
  isn't proven the current goes off at the next check and the probe starts again with the next reading;
- a charge that ended this way starts again below 4000 mV, without the hold-off after a short round.

A measurement that goes on but always gives the same value isn't noticed, by the stocks neither: the
charge then goes on by it until the 3 h limit.

**Unplugging** clears everything, faults included, and asks for 0. The code last written is
forgotten, so the next charge writes it again (the stock's shadow keeps it, except for bit 4).

**FW89's stricter handling** (D98):
- charging pauses without a temperature, and until the first battery sample since the supply came;
- on the steady path, the probe has no current without a new reading (above);
- the overvoltage guard runs in every state (the stock's runs only with the accessory supply on,
  fact 51);
- a refused write is a fault.

**The SGOLD phones** ([hw/sgold-s66-charging.md](hw/sgold-s66-charging.md), D120) run the same
machine in one of two forms (`charge_init_form()`: `CHARGE_FORM_S66` on the S66 and C6V,
`CHARGE_FORM_S65` on the others, from the board's `charge_s65_regulator`), from
`src/sgold_charge.c` in SGOLD powerd's thread with the same sampler:
- **start:** duty 50 and the ceiling (the stock's start with H below 4200), then a step at once;
- **pulsed** (no call): L > 4200 or H > 4280 → duty − 5; else + 5 below L 4000, + 1 above; full at
  duty ≤ 20. The duty passes 95 in the S66 form once L fell below 3950, until L rises above 4200; in
  the S65 form while H is below 4200;
- **on/off** (a call): the ceiling below L 3950 (less 1 mV per 0.1 K the board is below 25 °C), 0
  above 4200, the line left as it is in between;
- never stepped: a cold or warm board only corrects the readings, unlike on the EL71;
- **pulses:** high for the stock's row length (100 ms = 21 ticks, or 102 ms = 22), the period that
  length · 100 / duty, starting with the low phase at every check. In the S65 form the low phase is a
  tick longer, and every 644 ticks one lasts at least 12;
- **the time limit:** 3 hours of checks on every phone, though the newest stocks of the C72, C75, CF75,
  CX75, M75 and ME75 allow 4: a timed-out charge can be started again, one that lasts too long can
  harm the battery;
- **the readings** are less the ADC's zero offset (`platform/power/sgold_battery.c`, facts 18–20
  there), measured before the first one and every 5 s; without a first offset there is no reading;
- **readings that don't get newer** pause the charge: no completed sampling cycle for
  `CHARGE_STALE_CHECKS` checks (10 s) counts as no battery voltage until there is one;
- **a pause ends the charge** as the stock's state 9 → 6 → 1: back in wait, it starts again only
  once H < 4000 (`hold`).

"Busy" and the limits with the radio on apply on SGOLD too, as on the EL71; the SGOLD stocks' own rules
during a call have not been read.
Window, deadline, guard, corrections, Q and FW89's stricter handling are the EL71's. Every check
logs `powerd: charge state=<..> reason=<..> mv=<L> ma=<request> temp=<0.1 K> path=<..> code=<..>
duty=<..> high=<..> low=<..> ticks=<..> q=<..> ret=<..>` on the console, and in the charging log on
a change or once a minute.
The level while charging comes from L, as on the other phones. Not done on SGOLD: the S66's own
AMC ring (FW89 uses the EL71's slots), charge-only mode and USB.

On every phone, when the PMIC's interrupt can't be attached or the charger thread doesn't start, FW89
doesn't charge: nothing would tell it that the charger went (`power_charge_supported()`).

**The PMIC's events** are logged on all phones. As in stock, battery overvoltage, a supply
short or unexpected charging leave the regulator state unchanged (D107). The charger thread
clears CHARGE_CONTROL bit 3 for the latter two. PMIC overtemperature switches the phone off.
TURNOFF_REASON 0x01 records a previous shutdown. The measured voltage guard remains
independent of these events ([S66 details](hw/sgold-s66-charging.md#s66-overvoltage-handling)).

On SGOLD powerd starts with the present charger state and logs fault bits queued during
mounting. This prevents an old removal event from ending a new charge-only session.
The initial gauge uses the measured voltage. Only the reading during a charge cycle gets
the lift correction.

**A latched fault with the cable in:** `charger` keeps the physical source, `charge` reports `fault`
and `charging` clears at once, which removes the lightning icon and enables LOW and EMPTY while the
fault error stays. A switch-off request in this state skips the restart into offline charging, which
would clear the latch.

**Reports:**
- **Battery event:** `struct powerd_battery` carries `charge` and `charge_reason`, so
  `POWERD_EVT_BATTERY` is published on every change.
- **Serial console:** at every check and on every change, three lines (say() keeps 126 characters):
  `powerd: charge state=<..> reason=<..> path=<..> code=<0-5> current=<mA> duty=<..> high=<mV>
  low=<mV> temp=<board 0.1 K> battery=<0.1 K>`, `powerd: charge timer ticks=<n> deadline=<n>
  q=<..> busy=<0|1> request=<mA> ret=<..>` and `powerd: charge step q=<..> target=<mV> e=<mV>
  duty=<before>><after> samples=<n> in-pulse=<n> bursts=<n> rest=<ms> low-rest=<ms>` (the last
  check's step: the cycle's battery samples outside transmit bursts, those of them in a pulse, and
  those in bursts; rest is the shortest time from the current's end to the end of a sampled tick,
  low-rest the one for L, 0 in a pulse or under a steady current, −1 with no current before). Each new
  code also gives platform's `charger: code N CHARGE_CONTROL 0xNN`.
- **System log** (`dmesg.log`, D143, `charge_report()`): a full battery's cycle (full, wait, active)
  comes round about once a minute and would fill it. In ten minutes each normal state and each kind
  of peak gets one line, and the ten minutes end with `powerd: charge <s> s: state=<..> checks=<n>
  changes=<n> peaks=<n> high=<highest> low=<lowest> duty=<..> temp=<..> ticks=<n> q=<..>`. A fault,
  a pause and another answer from platform/power are logged at every change, with all three lines.
  Each step of the steady path's current gets the state's line, about ten in a charge.
  `powerd: battery` comes when the level, the charger or an alert changes.
- **Status:** `fw89 powerd status` ends with `charge=<state> reason=<reason>`, the state for the user
  ("Full, or only ended"); the log lines above have the state machine's.
- **Diagnostics:** `POWERD_REQ_CHARGE_DIAG` and `POWERD_REQ_CHARGE_HISTORY` feed the view below.
- **UI:** a fault shows as an error ("Charging fault: unplug", until OK) and on the charging screen;
  a pause shows "Charging paused" there, and a full battery shows "Charged" ("Full, or only ended").

## Charging diagnostics

The serial port is the charger's connector, so a charge can't be followed on the console. The
phone's screen shows it instead ([ui/README.md](ui/README.md), "Charging diagnostics"):
- **opening it:** in charge-only mode, the centre key on the charging screen; with the phone on,
  `*#2427#` (C-H-A-R) in the dialler. The right softkey, the centre key or END goes back,
  Up and Down scroll;
- **refresh:** every 5 s;
- **the lines:**
  - the state and its reason;
  - the path, with "(call)" when busy;
  - the code, and the duty on the pulsed path;
  - the battery's lowest and highest corrected reading;
  - the last check's step: Q, the target and e (pulsed path), the duty before and after, the
    cycle's number of battery samples and how many of them fell in a pulse; while
    pulsing, "rest min / at L": the shortest time from a pulse's end to a sample, and the one
    for L (ms; 0 in a pulse);
  - the board and battery temperatures;
  - the timer as checks of the deadline, and as hours;
  - the last fault, with when it came (seconds since start);
  - the last six state changes, newest first, each with seconds since start, state, reason,
    path and code.

The six changes are kept in RAM (`POWERD_CHARGE_HISTORY`). Each change also goes to the
charging log's file (`charge state=… reason=… path=… code=… high= low= temp=`), so a charge can
be read afterwards with `fw89 powerd charge-log` or from the data drive. A check adds a line too
when the duty or the state moved or the peak limit acted, else once a minute (D143):
`check state=… path=… q= target= e= duty=<before>><after> samples= in-pulse= bursts= rest= low-rest=
high= low=`. The steady path's steps are `steady code= current= high= low=`; the probe's result, the
end's verdict and a delayed restart are there as in the system log. A whole charge takes about 50 KiB
of the log's 128.

## First charge on hardware

**EL71 and S68 tests are on hold.** The procedure below is retained for
reference. See the [open overvoltage issue](hw/charging-overvoltage.md)
for the evidence needed before resuming.

For the steady path (D208) see "To test on a phone" below. With a wall charger and no current meter, the
comparison is with the stock.
1. **Stay with the phone for the whole charge.** Unplug at once if the phone or the battery
   gets warm to the touch, or anything below looks wrong.
2. Plug in with the phone off (charge-only mode). Press the centre key for the diagnostics.
   Expect "State: active" within 5–10 s, the path "pulsed" at room temperature, the code
   changing between 5 and 0 as it pulses, and the board temperature plausible.
3. **Watch the screen** every few minutes:
   - the lowest and highest readings should rise slowly;
   - the duty should fall as the battery nears 4.2 V;
   - the timer should count up;
   - the step line: 74–86 samples a cycle in the emulator; with GSM off, "rest … at L" is not 0
     while there are off periods (L is not a sample in a pulse); at duty 96–100 the current stays
     on, all samples are "in pulse", and there is no "paused, no voltage"; e well below 0 while the
     battery is below 4.2 V; with GSM off, a "full" with the battery near 4.0–4.1 V means L was
     taken in a pulse, which is a fault in the sampling;
   - no fault should appear.
4. **Stop at full:** expect "State: full" with the duty at 20 or less. Note the time and unplug.
   If it isn't full after 3 h, the timer's fault stops it; unplug.
5. **Compare the charge time with the stock's,** from the same level: charge once with the
   stock firmware and once with FW89.
6. Afterwards, read the history from the diagnostics or `/data/fw89var/logs/powerd-charge.log`
   and send it with the times.

### To test on a phone: the steady path

Start with the battery at about 3.7 V at rest (10 to 15 %), not nearly full: there the voltage has the
least room if the PMIC ignores the program. Someone stays beside the phone until it is full. On the
diagnostics (`*#2427#`):

1. Path "pulsed" first. When "highest" comes to about 4280 mV: path "steady", code 0, 2, 0, 2, then 4,
   5 s each. "highest" is now well below the pulses'.
2. **The line to look for** in `powerd-charge.log` and `dmesg.log`: `steady current limited rest= code2=
   code4=`. On an S75's battery code2 is about 50 mV over rest and code4 about 130 (70 and 180 on an old
   EL71's). Code 4 then stays.
   - `steady current NOT limited …`: the PMIC ignores the program. The phone goes on charging as before
     the steady path, about a round a minute near the end, and the battery stays partly charged; nothing
     is broken. Send the log.
   - `steady current stays at 150 …`: a worn battery near full, or the phone was busy; it looks again
     every 10 minutes.
3. Code 4 for half an hour to an hour, code 3 and code 2 near 4200 mV, "full" after 1.5 to 2 hours in
   all. Within a minute "Charged" and 100 %.
4. Leave it plugged in for the night once: a new charge only every few hours, "Charged" throughout.

**Unplug at once** if

- the phone or the battery gets warm to the touch;
- "lowest" stays above 4200 mV for more than about 20 s with the current on (at the end 15 s are normal:
  code 4, 3, 2, off);
- the screen goes dark by itself with the phone off;
- there is no "full" after 3 hours.

Send `powerd-charge.log`, `powerd-charge.old.log` and `dmesg.log` of the day.

## Charging log

While a charger is in, in either mode and in every build, powerd appends to
`/data/fw89var/logs/powerd-charge.log` (D97; the charger's socket is the serial cable's, so a charge
can't be followed on a console): a line at start, at each charger change and at "switch on", and one
a minute:

```
2026-12-14 22:13:23 up=61 mode=charge charger=charger mv=3901 raw=3950 percent=55 screen=off playing=0 cpu=3%@6MHz charge=active reason=ok temp=2946
```

`mv` is the gauge's estimate, `raw` the reading, `cpu` the share of time not waiting and the
average clock over the minute (`cpu_load()`, `-` for the first line), `fake` marks faked values.
At 64 KiB the file becomes `/data/fw89var/logs/powerd-charge.old.log` (about 10 hours each).
Read it with `fw89 powerd charge-log` (both files, the old one first),
`cat /data/fw89var/logs/powerd-charge.log` on the debug console, or from the phone's data drive
(Files, OBEX: `fw89var/logs` on the data drive). The SGOLD boards that charge write the same file.
Each charging session starts with `boot turnoff=0x.. <reason> irq=..`, the start's TURNOFF_REASON
and IRQ status. The system log beside it,
`/data/fw89var/logs/dmesg.log`, is D101's ([debug-console.md](debug-console.md#logs-on-the-phone)).
At switch-off and restart powerd writes the system log's RAM ring to it before `sync()`. The
backlight times out as usual and the level stops pulsing while the screen is dark; the first key
only lights it again. The keypad doesn't lock.

## Power summary

Two lines in the log show what a long stretch cost. They come every hour, and when the screen goes
on or off or a charger comes or goes, if at least 10 minutes have passed since the last change:

```
powerd: use 3600 s screen=off charger=none percent=85>84 sleep=95% cpu=1% sleeps=6700 radio=0 veto=0
powerd: use refused os=58000 wdt=0 bt=15 by fw89_m:a01c3711=50000 watchdog=10000
```

`sleep` is the share of the time in deep sleep, `radio` whether GSM was on at the end, `veto` the
`CPU_SLEEP_VETO_*` bits at the end ([sleep.md](sleep.md)). The second line counts the refused
sleeps: `os` because a timer was too close, `wdt` for the PMIC watchdog, `bt` because the Bluetooth
controller was awake. After `by` come the timers that refused or shortened sleeps more than once in
ten seconds (a task, or `task:function address`). The summary is made in the battery reading and wakes
nothing itself. The SGOLD phones write a third line:

```
powerd: use busy keys=13400 flash=353 order=A late=0 abandoned=0 stop=0
```

What kept the phone awake, the routine, the sleeps that ended late or were given up, and `stop` other than
0 when FW89 stopped sleeping ([sleep.md](sleep.md#the-sgold-phones)).

## Debug

Builds only:
- `fw89 powerd status | fake-mv MV|off | fake-charger none|charger|usb|off |
  fake-temp DK|fail|off | fake-events BITS | set brightness|backlight|autolock|erase-suspend N | load |
  charge-log | vibrate STRENGTH MS` (`services/init/src/power_cmd.c`). A faked voltage restarts the
  gauge; faked values are marked `fake` in the battery line. `fake-temp` replaces the board
  temperature of the charging checks (0.1 K; `fail` a failed reading); `fake-events` hands powerd
  charger event bits (`POWER_CHARGER_EVT_*`: 0x10 short, 0x20 unexpected, 0x40 overvoltage) once, as
  if the PMIC had sent them; with a faked charger the PMIC's own events are not used for the
  supervision.
- `/data/fw89var/powerd-test.cfg`, read at start (`src/fakes.c`): `start=charger` (start as if by the charger, with
  a faked charger), `start=charger-removed` (charger start with no simulated cable), `mv=N`,
  `charger=charger|usb`.
- `load` prints `/proc/cpuload` (`CONFIG_SCHED_CPULOAD_EXTCLK` in the debug configurations).
- `fw89 power audit` (`services/init/src/power_cmd.c`, `platform/power/audit.c`): one block to
  paste from a phone, all reads, no writes. The PMIC's supply, RF, light, charger, vibra and
  amplifier registers (`power-audit: reg 0x06 SUPPLY_ENABLE_1=0x1d`; left out because reading
  them changes something: IRQ_STATUS 0x01/0x02, TURNOFF_REASON 0x05, CHARGE_STATUS 0x11), the
  board's power pins with their control register and level (LED_FL_OFF, LED_FL_EN, LED_FL_TRIG
  or MM_EN, LIGHT_PWM3, PM_CHARGE_UC, PM_RF2_EN, MMC_VCC_EN, SERIAL_EN), the backlight level and
  whether PCM runs, `cpu-info`'s lines (the governor's time at each level), powerd's status line
  (with `offset=` and `load=`) and five raw battery readings 200 ms apart. On SGOLD the only pin is
  PM_CHARGE_UC, and the readings have no nominal value and no inverted code (both 0).

## Tests

- `test/host/powerd` (per board, ASan/UBSan): the curve and formula, the display map, the filter
  (outliers, held level, charger restarts), the unloaded-voltage estimate on an EL71 log with an old
  battery (`test_owner_log`), a key every minute during a slow discharge (`test_toggles`), an
  unexplained lasting drop (`test_fall_rate`), a simulated noisy 4 h discharge (`test_discharge`:
  one low alert and one reminder, one empty alert, the switch-off 15 s later, the level never rises),
  the empty rule (`test_owner_2026_12_12`, `test_empty_at_rest`, `test_empty_estimate`,
  `test_floor_hold`), the alert rules (empty only at the cut-off, kept until the charger changes),
  the low alert's reminder (charger, unplugged at a low level, empty; also across the clock's wrap),
  the timers (also across the millisecond clock's wrap), the start mode; on the S68 also its
  emulated 3631 mV (3 %, low, never empty) and a phone's 3895 mV (76 %). A low first reading (2729,
  3211, 3600 mV) then 3800 mV raises the capacity and raises no alert, a start's sag is still
  learned, a really low battery still alerts after the window (`test_start_outlier`); a held 100 at
  a re-plug starts from the voltage's level (`test_replug_display`); the owner's S75 whose charge
  ended early for 77 minutes shows about 80 to 87 % and "Charging", never falls and stays there at the
  unplug (`test_early_end`, `test_early_end_sgold`), and a real full (`test_real_end`); a logged session with the
  camera running in the start's learning, which must fall from 51 % to within 10 points of the next
  start's 24 % (`test_owner_2026_12_19`); the diagnostic's threshold and rate limit (`test_diag`).
- `test/host/powerd/test_powerd_off.c`: `powerd.c` itself on a simulated battery and clock: empty in a
  call with the network answering (off 2.0 s after the decision), with layer 1 stuck (5.3 s) and with
  telephony never returning (12 s, `off_limit.h`), the radio off before anything is written; single wrong
  readings in and between the bursts, a loaded start, the empty voltage after a call and at another
  temperature, and a whole discharge with and without a call.
- `test/emu/gauge_follow_test.py` (three boards, in `scripts/check.sh` as `gauge-follow`): the
  emulator's battery driven through QOM on the phone's clock: an 85 mV load for 40 s in the
  start's learning, 60 mV of discharge over 3 minutes lit, 90 s dark, 60 s lit, then `fw89
  restart`; the level must fall, never rise, and end within 10 points of the next start's.
- `test/host/powerd/test_powerd_charge.c`: `powerd.c`'s charging checks on real sample cycles: an ignored
  limit is cut within 2 s, a kept one gets its 5 s a step; a sampler without samples, or one that stopped,
  ends the current within about two minutes, and charging comes back with the readings.
- `test/host/powerd/test_charge.c`: the stock's state machine:
  - the three paths: their steps, ceilings (the start's, only lowered later: `test_ceiling`), the
    pulse timing and full;
  - H over all cycles since the last check (`test_high_since_check`);
  - the start, the restart, the temperature window with its hysteresis and start margin, and
    system OK;
  - readings that stop (`test_health`, `test_unread`, `test_unread_probe`);
  - FW89's stricter faults: no temperature, the guard in every state, refused writes; and
    the PMIC's events changing nothing;
  - the timeout and its stretch when busy, USB and unsupported phones;
  - fact 15's codes and fact 48's CHARGE_CONTROL bits;
  - the supply's settle time (fact 76, `test_charger_settle`) and a logged check whose peak
    limit doesn't bind;
  - the S66 form; the in-pulse L and limit; the level shown while charging;
  - the steady path (`test_steady_*`): the owner's readings of 2026-12-26, the steps, the probe with an
    ignored program, a weak charger, odd readings and changing load, the check before its time, the 150 mA
    that stay, the return to pulses against a run without the steady path, the restart's hold-off, every guard at every step, and whole charges on
    two modelled batteries, warm, cold, hot, with calls, overnight and with the program ignored.
- `test/emu/gauge_start.py` (EL71 or E71, in `scripts/check.sh` as `gauge-start`): a start at 2900
  mV set to 3800 mV after the first reading (normal start, no alert, about 55 %), a charger in and
  out within milliseconds (not reported), a charger held (reported), then a start at 2900 mV
  throughout (`battery-low-at-start` on the median).
- `test/host/platform/test_charger.c` (per board): `power_charge_request()`'s writes:
  - CHARGE_CONTROL and PM_CHARGE_UC for codes 0, 4 and 5;
  - no rewrite of the same code, a failed write, USB refused, the shadow forgotten at unplug;
  - every phone charges; the S75's and S68's code writes its shadow's value once instead of
    clearing and setting.
- Input parity with the stock (`test_power`, `test_temperature` with `FW89_FULLFLASH_EL71`): block
  67's 3004/6447 and GetAkku(0)'s formula, and the NTC table at the stock's own A01DDDCC.
- `test/emu/charge_test.py` (EL71, E71, S75, S68 and C81, in `scripts/check.sh`): faked supply,
  temperature and events, with the CHARGE_CONTROL writes and GPIO 44 read from the emulator's PMIC
  and GPIO traces and compared with the stock's documented ones:
  - pulsed (code 5, GPIO 44 pulsing) and stepped (code 4, 0x83, GPIO 44 steady);
  - too hot, a fault with its error, USB refused;
  - the steady path from the probe to full, the verdict at rest and the restart's hold-off (the
    emulator's battery doesn't react to the current, so the probe finds a weak charger);
  - the diagnostics from `*#2427#` and from the charging screen.

  The S75 and S68 give the same bits and the same GPIO 44 sequence with one write instead of two.
  Screenshots go to `tmp/charge-shots/`.
- `test/ui/battery.walk` on the host (`ui.battery.<board>`): powerd's events handed to the UI; the
  countdown stops when the empty alert clears (back above the cut-off, a charger) and switches off
  when it stays.
- `tools/re/charge_compare.py FULLFLASH...`: the stock's own charging code, executed from the
  fullflash, against `charge.c`, the pulse generator and the battery's measurement
  (`sgold_battery.c`) on the same ADC codes and readings; it says what it doesn't run and which test
  does. It needs Unicorn
  (GPL-2.0), which is optional and not part of FW89. Run it on a user's
  fullflash of a version not listed in [hw/sgold-s66-charging.md](hw/sgold-s66-charging.md#the-phones).
- `test/emu/sgold_charge.py` (all 16 phones, `--phone`): charging in the emulator's charger.
- `test/emu/sgold_restart.py` (the same phones, `--phone`): *Restart* and `fw89 restart` with the stock's
  steps, which `tools/re/stock_restart.py` reads from the stock and compares with FW89's code; the order
  and a SIM that fails in `test/host/platform/test_sgold_power.c`.
- `test/emu/sgold_battery.py` (the same phones): low, empty, a charger that cancels the switch-off, and
  the switch-off. The rules alone are in `test/host/powerd/test_sgold_low.c`.
- `test/emu/disk_fill_test.py` (`disk-fill`): powerd's longest heartbeat gap stays under 2.5 s while
  `fw89 fs -p 100 fill` fills `/data`, the phone switches off in time with `/data` full, and on the
  S66 a key still answers after an OBEX push larger than `/data`. `--own` (`disk-fill-own`) does it on
  FW89's own drive, which must also mount nearly full and take files to the end.
- `test/emu/powerd_test.py` (in `scripts/check.sh`): the gauge for the emulated voltage, the status,
  backlight timeout and dimming on the PMIC trace, the DSP gating, the keypad lock, a dark key,
  settings kept over a reset, a faked charger, faked low and empty levels (empty at the cut-off) to
  the switch-off on the PMIC trace, a low alert held over the boot screen, charge-only mode (the
  backlight timing out on the charging screen, the pulse stopping and a key lighting it), switching
  on (the boot screen until mediad has started) and the charger taken out. Screenshots in
  `tmp/powerd-shots/`.
- `test/emu/reminder_test.py` (`reminder`): the same for an appointment's reminder.
- `test/emu/alarm_start_test.py` (`alarm-start`): the RTC's alarm armed at every switch-off, and starts
  by it that ring, ask, switch on, snooze, go off unanswered or stay silent on an empty battery.
- `test/emu/power_test.py`: the boot screen from right after powerd until the start is done; the
  UI's switch-off during playback through powerd (both shutdown steps, no assertion). Screenshots
  in `tmp/power-shots/`.

The emulator's battery voltage is set at start (`emu.py --battery`, 3800 mV by default) and can be
changed with `qom-set`, but doesn't follow a charge or a load. On the SGOLD2 tests the levels and
the charger are faked in powerd, after the platform layer
([emu-gaps/2026-12-06-pmic-d1094xx.md](emu-gaps/2026-12-06-pmic-d1094xx.md),
[emu-gaps/2026-12-14-charging-supervision.md](emu-gaps/2026-12-14-charging-supervision.md)).
Hardware tests are still required to verify charger events, real discharge, the charger start
reason, charge regulation, band and full detection on a rising voltage, and a changing temperature.

## Battery history

Settings → Battery reads a RAM log owned by the UI. It follows powerd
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
Siemens Java also uses −1 for continuous operation until cancellation or VM exit. With
`POWERD_VIBRATE_PATTERN` and a number in `id` the stock's pattern plays for that time, or once with
`POWERD_VIBRATE_ONCE`; `POWERD_REQ_PATTERNS` tells which the phone offers. With `POWERD_VIBRATE_JAVA`,
as Java sends it, the request follows
[the stock's rules for a MIDlet](hw/vibra.md#the-same-midlet-on-both): short pulses, whole steps of
60 ms, nothing under 60 ms or with a cable or a charger in. The reply's `value` is the motor's drive,
0–84.
Native apps call `fw89_app_vibrate(app, strength, ms)` (SDK 0.70; `FW89_VIBRATE_JAVA` and the drive as its
result: 0.94). Closing the owning app
cancels its pulse. MIDP returns false on a refused request. Samsung strengths 1–5 select
20–100 in steps of 20 and Nokia's 0–100 argument maps to strength.

**No request drives the motor harder than the stock does:** longer pulses are cut, and the motor
rests after each, whoever asks ([the limit](hw/vibra.md#the-limit)). A second thread, `vibguard`, switches
it off if the first one hangs, and a crash does so at once.

The single active request is separate from any profile preference. There is no automatic
key vibration. Each start uses [handset calibration and fresh readings](hw/vibra.md). A thread of
its own, `vibra`, starts and stops the motor on the system tick, so powerd's work can't lengthen a pulse.
The debug console command `fw89 powerd vibrate 100 400` requests a 400 ms pulse.
`fw89 powerd vibrate 0 0` cancels a console pulse. See `test/emu/vibration_test.py` for
the register and timing checks.

## Flashlight

On EL71 and S75, press END briefly at home and choose the fifth row to toggle the
[steady rear LED](hw/torch-control.md). The setting lasts until switched off or the
phone shuts down. Display timeout leaves it on. The battery gauge treats it as a load
even when the display is dark. A low or empty battery alert switches it off. Enabling
it at 10% or less requires a charger. No high-current flash pulse is used.
