# Open charging issue on EL71, S68 and S66

The S66 logged TURNOFF_REASON 01 (overvoltage-vbatt) at startup at 19:06:58 on 29 December.
This is separate from the undervoltage entries attributed to loss of battery contact.
Replaying the ten logged checks at uptime 641–686 s from the preceding charge through
the S66v34 and FW89 regulators gave identical duty (55 to 100%) and the same charge pin
level at each of 10,830 simulated ticks. The last logged H and L were 3925 and 3785 mV.
There is no measurement at cutoff. The electrical cause remains open.
See [S66 overvoltage handling](sgold-s66-charging.md#s66-overvoltage-handling).

Evidence of PMIC battery overvoltage while FW89 charged, its cause as far as known, and what has to
be checked before charging tests on hardware resume. FW89's charging is described in
[../powerd.md](../powerd.md#charging-supervision), the stock's in [charging.md](charging.md).

**Status: the cause is found for the EL71, and the stock's behaviour is implemented (D107, D121) and
passes in the emulator on the EL71, S75 and S68; it is not bench-checked.** Pause
FW89 charging tests on the EL71, S68 and S66, including offline charging and benchmarks with a charger
attached. The EL71 reported an overvoltage event during a charge. The S68 reported a previous
overvoltage shutdown on its next boot. Both sessions ran in normal mode.

**Before resuming handset charging tests,** verify regulation against the applicable battery
specifications and confirm fault cutoff under controlled conditions (instrumented bench with a
battery simulator and independent protection). A correct icon or a successful emulator run
cannot verify either electrical behavior. For the S68, capture the last events before power loss
independently of filesystem flushes.

## EL71 stopped charging while the cable remained connected

The EL71 evidence comes from `el71-bad-charing-logs.zip`, an image that regulated on a rested L
(next section). Times below use the handset clock on 17 November. The charge log spans multiple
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

There is no direct current measurement or independent measurement of the cell voltage in this
capture, and the displayed percentages cannot establish how much energy the battery held. The
battery was near empty throughout: 3339 mV under playback at the end, with about 40 mAh at most put
in.

## Cause: regulating on a rested voltage where the stock doesn't

The pulsed path regulates on L (facts 37, 54 in [charging.md](charging.md)). At duty 91–95 the
current is off one OS tick (4.6 ms) of every 104.6 ms (fact 55). The image took L only from a
reading at the end of each off period, after ≥ 10 ms without current. In the log L rose 3797 →
4099 mV while H rose 4149 → 4576 mV; e stayed between −400 and −100 mV, so the duty stayed at the
cap of 95 for 140 s until the PMIC raised battery overvoltage (fact 70). The 400–500 mV between H
and L is the drop across the cell's resistance, contacts and protection at the PMIC's code-5
current: large on this pack.

The stock's L is the lowest no-load sample of its AMC cycle, and when it samples depends on the
phone's mode ([charging.md](charging.md) facts 69–75):

| Mode | What triggers a conversion | Battery samples per 700 ms cycle | The stock's L at duty 91–95 |
|---|---|---|---|
| Normal, camped | layer 1, once per paging block (0.47–2.12 s, the cell's BS_PA_MFRMS) | 1–2, none for ≈ 22 s of every ≈ 42 s schedule lap | mostly in-pulse; held stale through the gaps |
| Normal, searching / no network | layer 1, every frame during a search (≈ 12–15 s), then none for 30 s | many, then none | rested in a burst; stale for 30 s; Q falls ≈ 1 a 5.6 s, lowering the target 10 mV a point, pausing charging below 80 |
| Charge-only | the ADC itself, back to back (mode 2) | many | about the voltage at the end of a 4.6 ms off tick |

Both incidents ran in normal mode, where the stock regulates on an in-pulse L and backs off early.
In charge-only mode the stock's L is a rested one, so on this battery the stock would hold duty
95 with H near 4.5 V there too.

FW89 takes L from the stock's 700 ms cycle and H from every cycle since the last check, with an
in-pulse L while the radio is on and a limit on H that the EL71's stock doesn't have (D121): above
4250 mV in a pulse the duty no longer rises, above 4280 it falls, and on the SGOLD2 phones a steady
400 mA takes over there (D208). It still samples densely when camped, where the stock converts once
per paging block.

## S68 lost power during charging

The S68 evidence comes from `20261216 s68 turn off powerd-charge.log` and
`20261216 s68 turn off dmesg.log`, build `2d421490-dirty`.
The handset clock showed 6 December.

At 12:46:02 (uptime 7176 s) the last recorded check showed 100% duty, 3951–3953 mV and a 4200 mV
target. The session ran in normal mode (from 12:43:54, uptime 7048 s). The capture contains no
orderly shutdown or measurement at power loss. At 12:54:11 the next boot read `TURNOFF_REASON=0x01`,
decoded as VBATT overvoltage ([PMIC fact 20](pmic.md)). The reason register alone cannot establish
the peak voltage, the time of the event or why the phone lost power.

The [charging screen after unplugging](board-s68.md#charger-removal-during-startup)
was a separate startup race. Charger removal occurred 580 ms into boot,
before the power service selected the startup mode.

## The stock's own "Overvoltage_VBATT" exits

The stock writes an exit record "TurnOff!" (or "TurnOff_PAsic!", "TurnOff_Exit!") with reason
"Overvoltage_VBATT" at the start after the PMIC switched the phone off with TURNOFF_REASON 0x01
([pmic.md](pmic.md) fact 43). Its software sets nothing that causes it: it is the PMIC's own
power-off on VBATT above its threshold. A real EL71 running the stock logged it 24 times (the
EL71v45 dump) and 43 times in a later dump of the same phone; another EL71's dump has none. The
records don't say whether the phone was charging. So the stock's charging does not prevent PMIC
overvoltage power-offs on every pack; the stock's handling of the IRQ_STATUS_2 bit 5 event is
none at all (facts 7, 40). FW89 follows it: the event is logged and charging goes on. The protection
left is the PMIC's own power-off.

## The switch-offs side by side

| Phone | Last H and L saved | Duty | What came |
|---|---|---|---|
| EL71, 6 December 01:45 | 4677 / 4195 (highest 4727) | 91 | TURNOFF_REASON 0x01, within 19 s |
| EL71, 6 December 01:48 | 4686 / 4146 (highest 4701) | 89 | TURNOFF_REASON 0x01 |
| EL71, 17 November | 4576 / 4099 | 95 | the PMIC's event, no switch-off |
| E71, 18 December | 4273 / 4156, rising | 94 | TURNOFF_REASON 0x01, within 2 minutes |
| E71, an hour before | H 4300–4426 for 20 minutes | not known | nothing |
| S68, 6 December | 3953 / 3951, up to 8 minutes old | 100 | TURNOFF_REASON 0x01 |

The EL71's fit a threshold between about 4.6 and 4.7 V in a pulse. The S68's at 3.95 V doesn't fit any
threshold on the battery's voltage: there the battery was more likely cut off from the phone for a moment
(its contacts, or the protection circuit in the pack), which leaves VBATT to the charger. That fits the
E71's too. H says nothing about it beforehand, so no limit on H prevents it; less current makes it less
likely and smaller.

## Verified, and what remains open

In the emulator (`test/host/powerd`, `test/emu/charge_test.py`, `powerd_test.py`): the pulses
measure 21.00 ticks high and whole ticks low on the GPIO trace (32.00 at duty 40) on the EL71, S75
and S68; each 700 ms cycle has 74–86 battery samples, some in the off ticks with 4 ms of rest; the
PMIC event leaves the state active and the pulses running; host tests replay the duty-95 case (the
cycle's L is an off-tick sample in every phase of the lap).

Not verified:

- the regulation and cut-off on a cell;
- the charging tick's clock on hardware (GPTU1, measured at start like the system tick's,
  [timers.md](timers.md) fact 9);
- where in a frame a triggered (mode 1) stock conversion falls against the pulse timer;
- the PMIC's VBATT overvoltage threshold.

## E71 with GSM on

An E71 (hwid 413, FW89 ab50356e, before the in-pulse L and limit of D121): radio on at 21:36:28, the
charger in at 21:36:31, pulsed path with code 5; the duty went 20 → 40 → 60 → 80 → 94 in 20 s (+20
per check while e < −60, on a rested L 3936 → 4156) while H rose 3957 → 4273; the log ends at
21:36:57 and the next start reads `turn-off seq 507 Overvoltage_VBATT`. In charge-only mode an hour
earlier the same phone held H at 4300–4426 mV for 20 minutes without a trip. The radio only
received (scans without a cell; transmitting was refused), so its bursts add nothing. The switch-off
came up to 2 minutes after the last saved line, with the duty at 94 and H still rising. What H was then
isn't known.
