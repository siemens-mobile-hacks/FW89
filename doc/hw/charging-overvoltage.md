# Open charging issue on EL71 and S68

**Status on 17 December 2026 — cause found for the EL71; the stock's behaviour implemented
(D107) and passing in the emulator on the EL71, S75 and S68; not bench-checked.** Pause
FW89 charging tests on the EL71 and S68, including offline charging and benchmarks with a charger
attached. The EL71 reported an overvoltage event during a charge. The S68 reported a previous
overvoltage shutdown on its next boot. Both sessions ran in normal mode.

## EL71 stopped charging while the cable remained connected

The EL71 evidence comes from `el71-bad-charing-logs.zip`, supplied 16 December. Times below
use the handset clock on 17 November. The charge log spans multiple
sessions. Use uptime to identify this one.

| Handset time | Uptime (s) | Evidence |
|---|---:|---|
| 04:43:09 | 2723 | Charger detected, normal mode, screen on, 3643 mV, 4 %. Pulsed charging started five seconds later. |
| 04:43:24 | 2738 | First check: duty 100 → 95; from here on `low-rest=10` and L 3797 mV. |
| 04:45:09 | 2843 | Raw 4393 mV, estimated 3992 mV, displayed 90%. |
| 04:45:45 | 2879 | High 4576 mV, low 4099 mV, target 4200 mV. Duty stayed at 95%. |
| 04:45:47 | 2881 | PMIC overvoltage event. The controller latched a fault and selected no charge path. |
| 04:46:09 | 2903 | Raw 3890 mV, estimated 4111 mV, displayed 98%. |
| 04:54:10 | 3384 | Raw 3339 mV, estimated 3472 mV, displayed 0%. Playback active, CPU 97%. |
| 04:54:50 | 3424 | Cable removed. The first low-battery warning followed. |

## Cause: FW89 regulated on a rested voltage where the stock doesn't

The pulsed path regulates on L (facts 37, 54 in [charging.md](charging.md)). At duty 91–95 the
current is off one OS tick (4.6 ms) of every 104.6 ms (fact 55). FW89 (D99) took L only from a
reading at the end of each off period, after ≥ 10 ms without current (powerd's loop), and H from
the 2 s readings. In the log L rose 3797 → 4099 mV while H rose 4149 → 4576 mV; e stayed between
−400 and −100 mV, so the duty stayed at the cap of 95 for 140 s until the PMIC raised battery
overvoltage (fact 70). The 400–500 mV between H and L is the drop across the cell's resistance,
contacts and protection at the PMIC's code-5 current: large on this pack.

The stock's L is the lowest no-load sample of its AMC cycle, and when it samples depends on the
phone's mode ([charging.md](charging.md) facts 69–75):

| Mode | What triggers a conversion | Battery samples per 700 ms cycle | The stock's L at duty 91–95 |
|---|---|---|---|
| Normal, camped | layer 1, once per paging block (0.47–2.12 s, the cell's BS_PA_MFRMS) | 1–2, none for ≈ 22 s of every ≈ 42 s schedule lap | mostly in-pulse; held stale through the gaps |
| Normal, searching / no network | layer 1, every frame during a search (≈ 12–15 s), then none for 30 s | many, then none | rested in a burst; stale for 30 s; Q falls ≈ 1 a 5.6 s, lowering the target 10 mV a point, pausing charging below 80 |
| Charge-only | the ADC itself, back to back (mode 2) | many | about the voltage at the end of a 4.6 ms off tick |

Both incidents ran in normal mode, where the stock regulates on an in-pulse L and backs off early.
In charge-only mode the stock's L is close to D99's, so on this battery the stock would hold duty
95 with H near 4.5 V there too.

## The battery level jumps (4 % → 98 % → 0 %)

FW89's gauge followed the voltage while charging (doc/powerd.md, gauge step 7). The 2 s readings
fed to it were mostly in-pulse, so the 2-minute filter climbed to 4111 mV (98 % on the curve)
within three minutes, while about 40 mAh at most went in. After the fault the phone ran from the
battery with the cable in; step 8 let the level follow the real, loaded voltage down at once.
The battery was near empty throughout: 3339 mV under playback at the end.

The stock never raises the level from the voltage while charging ([battery.md](battery.md) facts
40–45, on all four phones): plugging in raises a capacity below 7 to 7 and stores it; measurements
(60 s, 5 s at 10 % or below, on the lowest no-load sample) only lower it; status "full" sets
100 and stops measurements; a resumed charge puts a capacity below 80 back to the plug-in value;
unplugging keeps the capacity. In this session the stock would have shown about 8 % throughout.

## S68 lost power during charging

The S68 evidence comes from `20261216 s68 turn off powerd-charge.log` and
`20261216 s68 turn off dmesg.log`, build `2d421490-dirty`.
The handset clock showed 6 December.

At 12:46:02 (uptime 7176 s) the last recorded check showed 100% duty,
3951–3953 mV and a 4200 mV target. The session ran in normal mode (from 12:43:54, uptime 7048 s). The capture contains no orderly
shutdown or measurement at power loss. At 12:54:11 the next boot read
`TURNOFF_REASON=0x01`, decoded as VBATT overvoltage
([PMIC fact 20](pmic.md)). The reason register alone cannot establish
the peak voltage, the time of the event or why the phone lost power.

The [charging screen after unplugging](board-s68.md#charger-removal-during-startup)
was a separate startup race. Charger removal occurred 580 ms into boot,
before the power service selected the startup mode.

## The stock's own "Overvoltage_VBATT" exits

The stock writes an exit record "TurnOff!" (or "TurnOff_PAsic!", "TurnOff_Exit!") with reason
"Overvoltage_VBATT" at the start after the PMIC switched the phone off with TURNOFF_REASON 0x01
([pmic.md](pmic.md) fact 43). Its software sets nothing that causes it: it is the PMIC's own
power-off on VBATT above its threshold. A real EL71 running the stock logged it 24 times (the
EL71v45 dump) and 43 times in a later dump of the same phone; the owner's EL71 dump has none. The
records don't say whether the phone was charging. So the stock's charging does not prevent PMIC
overvoltage power-offs on every pack; the stock's handling of the IRQ_STATUS_2 bit 5 event is
none at all (facts 7, 40).

## What changed and what remains open

- `aadc2c16` clears the charging indication on a latched fault, restores
  battery warnings and empty shutdown with the cable connected, and
  prevents a normal switch-off request from restarting into charging.
  See [powerd fault handling](../powerd.md#el71-overvoltage-event-with-the-cable-attached).
- `e531d13b` handles removal before the power service starts on a
  charger-only boot.
- Neither change modifies the regulator, charge thresholds or PMIC
  settings. Host and emulator tests verify software responses only.
- The stock's mode-2 rate is traced since pmb887x-emu f9718681db: one conversion every 5.188 ms
  (fact 74). Not traced: where in a frame a triggered (mode 1) conversion falls against the pulse
  timer. At duty 95 the stock's best off-period sample has 0–4.6 ms of rest (median 3.8 ms),
  FW89's 4.6 ms.

## The change (D107, implemented 2026-12-17)

1. **Pulse timing in OS ticks** (4.615 ms) from a hardware timer: on 21 ticks, off in whole ticks
   (fact 55), not powerd's 10 ms loop.
2. **L and H from a 700 ms cycle** (30 s after full and while stopped), the lowest and highest
   battery sample of the last completed cycle, a cycle without a battery sample keeping the
   previous values; replaces D99.
3. **Sampling while SieGSM isn't running** (charge-only, and normal mode with GSM off): dense,
   as the stock's mode 2. When camped: one conversion per paging block over the stock's 89-entry
   schedule (fact 71), later; until then the dense sampling, with transmit samples included,
   recorded as a known difference.
4. **The gauge as the stock's** (battery.md facts 40–44), on the same cycle's L; gauge step 8's
   immediate fall is dropped, a fault keeps the capacity and only lowers it.
5. **The PMIC's battery-overvoltage event is ignored, as the stock does** (owner, 2026-12-17):
   charging continues and the event is only logged. The same for "short circuit during supply"
   and "unexpected charging": FW89 only clears CHARGE_CONTROL bit 3, as the stock does. The
   protection left is the PMIC's own power-off. It landed together with items 1–4: with D99's
   L still in place it would have repeated the EL71 session without the stop.

**Verified in the emulator** (`test/host/powerd`, `test/emu/charge_test.py`, `powerd_test.py`):
the pulses measure 21.00 ticks high and whole ticks low on the GPIO trace (32.00 at duty 40) on
all three phones; each 700 ms cycle has 74–86 battery samples, some in the off ticks with 4 ms of
rest; the PMIC event leaves the state active and the pulses running; host tests replay the duty-95
case (the cycle's L is an off-tick sample in every phase of the lap), the stock's gauge statuses,
and the EL71 session's gauge (the plug-in level kept instead of 98 %). Not verified: the GPTU1
tick's clock on hardware (measured at start like the system tick's, timers.md fact 9), and the
regulation and cut-off on a cell (below).

Before resuming handset charging tests, verify regulation against the applicable battery
specifications and confirm fault cutoff under controlled conditions (instrumented bench with a
battery simulator and independent protection). A correct icon or a successful emulator run
cannot verify either electrical behavior. For the S68, capture the last events before power loss
independently of filesystem flushes.

## E71 with GSM on (2026-12-18, D121)

The E71 tester's log (hwid 413, build ab50356e): radio on at 21:36:28, the charger in again at
21:36:31, pulsed path with code 5; the duty went 20 → 40 → 60 → 80 → 94 in 20 s (+20 per check
while e < −60, on a rested L 3936 → 4156) while H rose 3957 → 4273; the log ends at 21:36:57 and
the next start reads `turn-off seq 507 Overvoltage_VBATT`. In charge-only mode an hour earlier the
same phone held H at 4300–4426 mV for 20 minutes without a trip, so the trip came from peaks the
5 s checks didn't see, with the radio's bursts on top. D121 takes L from the in-pulse samples
while layer 1 runs, as the stock's camped L is, and adds an in-pulse limit on H on every phone.

The same log answers two other questions. **The level stays at the plug-in value while charging**
(68 % for 25 minutes): that is the stock's gauge ([battery.md](battery.md) facts 40–45: no rise
from the voltage while charging, 100 at "full"), already FW89's since D107. The owner then asked for a rising level shown,
reporting only (D121 amendment). The `capacity=100` at the unplug (21:22:15) was powerd's own:
it reset the gauge on every charger change, so the capacity started again from the 4150 mV just
after charging; the stock keeps it (fact 44), and so does FW89 now.
**high=4342 at code 0 after "full"** (21:27:47–21:28:17) was the last fast cycle's pulse sample
held into the first 30 s slow cycle; the next cycle read 4135. A new AMC rate now starts a new
cycle.

