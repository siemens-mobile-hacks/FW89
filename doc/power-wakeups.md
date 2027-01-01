<!-- SPDX-License-Identifier: MIT -->
# Periodic wake-ups in an idle phone

What wakes a camped, idle phone between its paging blocks, screen on (static) and off, and why.
The rule: every service waits for events or runs at the stock's period, an idle screen does not
tick, and only the stock's own periodic work is left. What the phone does between the wake-ups is
in [sleep.md](sleep.md).

## Measuring

`fw89 wakeups [reset]` (builds) counts, since the reset, the OS timers that expired by
owner and the interrupts by VIC number. The tick interrupt (`pmb887x_timer.c`) names each expired
wdog before NuttX runs it: the task's name for a task's timed wait, `name:p:<entry>` for a
pthread's, `w:<worker>` for delayed work, `f:<function>` for any other timer; "instants" counts
the ticks in which at least one timer expired, the CPU's real timer wake-ups.

`test/emu/wakeups_test.py --board el71|s75|s68` boots the image, waits until the phone is
registered on the built-in cell, then measures 60 s of the phone's time with the screen lit and
static, and 60 s with it off. It names the pthread entries from the ELF. With `--strict` (the
`wakeups` emu_test in `scripts/check.sh`) each phase fails when a timer owner outside the list
under "What stays periodic" expires, or one in it more often than its period allows.

## What each service waits for

EL71, emulated, 60 s a phase; counts are timer expiries a second.

| Owner | On / off | Waits for |
|---|---|---|
| UI thread | 0.05 / 0 | keys, the bus and a wake pipe, until LVGL's next timer or the UI's next deadline; the clock's minute while lit, and every 50 ms with an editor or Terminal open and lit |
| audiod | 0 | the bus; the accessory and the call state are polled only while playing or in a call |
| debug console | 0 | the UART; the UI terminal's command wakes it (`obexd_wake()`) |
| mediad | 0 | messages, a scan step, the preload or the position's save |
| powerd | 0.21 | requests, and the battery reading every 5 s; a 500 ms loop only with a charger in |
| telephony status | 0 | the stack's loop turning (siegsm's loop hook), a request, or the SIM's retry deadline |
| watchdog | 0.46 | the check every 2.2 s |
| logs writer | 0.02 | the feed's signal, then the batch's age (30 s) |
| telephony report | 0.02 / 0 | nothing when no report is due |
| telephony stack (RR) | 0 | the idle measurement runs with the first block received a second after the last (`mobile-idle-meas.patch`) |
| input | 0 | key interrupts, and a held key's deadlines |
| **instants** | **0.75 / 0.67** | |

S75: 0.75 / 0.69 instants a second, the same owners and counts. S68: 0.72 / 0.70, but the UI thread
expired twice in the dark minute: inferred to be LVGL's refresh after a status event (the signal
level, which moves on the S68's cell), since the UI still renders while dark. Skipping rendering
until the screen is lit is not done.

DMAC channel 1 (the DIF, `hal/src/dif/dif.c`) shows 0.52 interrupts a second on the EL71 and 0.13 on
the S75 with the screen lit and 0 with it off: inferred to be the minute's redraw sent in DMA blocks
(not traced block by block). The 10 ms tick and layer 1's frame interrupts run only while the phone
is not in the SCCU sleep.

## Bluetooth on

The Bluetooth worker waits for events and the controller sleeps
([hw/bluetooth.md](hw/bluetooth.md#controller-sleep)), so the phone sleeps as with Bluetooth off.
Emulated S75, GSM off, screen dark, 15 s: 95 % of the time in deep sleep with Bluetooth off and 95 %
with it on. With a quiet PAN connected: 85 % on the EL71, 84 % on the S75 (`bluetooth_test.py`). A
poll of the worker every 50 ms is enough to refuse every sleep.

The UI doesn't poll the service either: `bluetooth_set_listener()` wakes it for a request to connect or
pair, a device that has paired, and the start and end of a file. It looks every 300 ms only while such
a request is on the screen, as the other device can take it back, or while files arrive.

## What stays periodic

- **The PMIC watchdog's check, every 2.2 s** (`WATCHDOG_CHECK_MS`): it toggles the pin and renews
  the 5 s lease, at the stock's period ([hw/watchdog.md](hw/watchdog.md) facts 16–17). The tick
  toggles the pin only during the boot, before the check's first toggle. Clients that wait for
  events say so with `watchdog_idle()` and are not checked while they wait.
- **The battery reading, every 5 s** (powerd's `SAMPLE_MS`): the stock gauge's tick
  ([hw/battery.md](hw/battery.md) fact 40). With a charger in, powerd's 500 ms charging loop runs
  too (not idle).
- **The clock's minute, screen lit**: the UI wakes once a minute to redraw the clock (and LVGL's
  refresh for it); dark, it does not. Toasts, modals, a call's timer and the charging animation
  add their own deadlines only while shown.
- **The watchdog's liveness ping**, every 3 min to an idle client that has not beaten since:
  only the UI with the screen dark (0.006/s). It catches a thread hung inside its event wait
  ([hw/watchdog.md](hw/watchdog.md), "Idle clients").
- **The log batch**: the writer wakes only when lines are pending, then at most every 30 s.
- **Telephony's summaries** at 1, 5 and 30 s after the start, once.
