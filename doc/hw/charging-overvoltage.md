# Open charging issue on EL71 and S68

**Status on 16 December 2026 — unresolved.** Pause FW89 charging tests
on the EL71 and S68, including offline charging and benchmarks with a
charger attached. The EL71 reported an overvoltage event during a charge.
The S68 reported a previous overvoltage shutdown on its next boot.
The two reports do not establish a common cause.

## EL71 stopped charging while the cable remained connected

The EL71 evidence comes from `el71-bad-charing-logs.zip`, supplied 16 December. Times below
use the handset clock on 17 November. The charge log spans multiple
sessions. Use uptime to identify this one.

| Handset time | Uptime (s) | Evidence |
|---|---:|---|
| 04:43:09 | 2723 | Charger detected. Pulsed charging started five seconds later. |
| 04:45:09 | 2843 | Raw 4393 mV, estimated 3992 mV, displayed 90%. |
| 04:45:45 | 2879 | High 4576 mV, low 4099 mV, target 4200 mV. Duty stayed at 95%. |
| 04:45:47 | 2881 | PMIC overvoltage event. The controller latched a fault and selected no charge path. |
| 04:46:09 | 2903 | Raw 3890 mV, estimated 4111 mV, displayed 98%. |
| 04:54:10 | 3384 | Raw 3339 mV, estimated 3472 mV, displayed 0%. Playback active, CPU 97%. |
| 04:54:50 | 3424 | Cable removed. The first low-battery warning followed. |

The controller used the **low** reading for regulation. Its error was
4099 − 4200 = −101 mV. The software guard counts consecutive checks
with a low above 4250 mV and trips after more than ten. The high reading
alone cannot trip that guard. The PMIC event is a separate protection
path. See [charging facts 21, 36 and 37](charging.md) and
[the controller](../../services/powerd/src/charge.c).

The high and low came from the last completed check before the event.
They cover different samples in a window. There is no independent cell measurement.
The repeated 4576/4099 values during the fault are retained readings.
The later diagnostic lines show a zero current **request**. The capture
contains no current measurement. The 98% to 0% change cannot establish
how much charge the battery actually lost in eight minutes.

## S68 lost power during charging

The S68 evidence comes from `20261216 s68 turn off powerd-charge.log` and
`20261216 s68 turn off dmesg.log`, build `2d421490-dirty`.
The handset clock showed 6 December.

At 12:46:02 (uptime 7176 s) the last recorded check showed 100% duty,
3951–3953 mV and a 4200 mV target. The capture contains no orderly
shutdown or measurement at power loss. At 12:54:11 the next boot read
`TURNOFF_REASON=0x01`, decoded as VBATT overvoltage
([PMIC fact 20](pmic.md)). The reason register alone cannot establish
the peak voltage, the time of the event or why the phone lost power.

The [charging screen after unplugging](board-s68.md#charger-removal-during-startup)
was a separate startup race. Charger removal occurred 580 ms into boot,
before the power service selected the startup mode.

## What changed and what remains open

- `aadc2c16` clears the charging indication on a latched fault, restores
  battery warnings and empty shutdown with the cable connected, and
  prevents a normal switch-off request from restarting into charging.
  See [powerd fault handling](../powerd.md#el71-overvoltage-event-with-the-cable-attached).
- `e531d13b` handles removal before the power service starts on a
  charger-only boot.
- Neither change modifies the regulator, charge thresholds or PMIC
  settings. Host and emulator tests verify software responses only.

## Evidence needed to resolve the issue

1. Compare stock and FW89 sampling times, pulse timing, guard inputs and
   PMIC interrupt handling. Check which readings contribute to each
   high and low and how long the output was off before each sample.
2. On an instrumented bench with a battery simulator and independent
   protection, correlate terminal voltage and current with PM_CHARGE_UC,
   PMIC status, ADC samples and monotonic timestamps. Verify that a fault
   actually stops current. Avoid provoking overvoltage on a phone battery.
3. For the S68, capture the last events before power loss independently
   of filesystem flushes. Keep the earliest PMIC reason and interrupt
   bytes from the next boot. Establish whether that reason can persist
   across boots.
4. Resolve each board separately. Before resuming handset charging tests,
   verify regulation against the applicable battery specifications and
   confirm fault cutoff under controlled conditions. A correct icon or
   a successful emulator run cannot verify either electrical behavior.
