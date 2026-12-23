<!-- SPDX-License-Identifier: MIT -->
# Periodic wake-ups in an idle phone

What wakes a camped, idle phone between its paging blocks, screen on (static) and off, and why.
The owner's rule (2026-12-19): every service waits for events or runs at the stock's period, an
idle screen does not tick, and only the stock's own periodic work is left.

## Measuring

`fw89 wakeups [reset]` (debug builds) counts, since the reset, the OS timers that expired by
owner and the interrupts by VIC number. The tick interrupt (`pmb887x_timer.c`) names each expired
wdog before NuttX runs it: the task's name for a task's timed wait, `name:p:<entry>` for a
pthread's, `w:<worker>` for delayed work, `f:<function>` for any other timer; "instants" counts
the ticks in which at least one timer expired, the CPU's real timer wake-ups.

`test/emu/wakeups_test.py --board el71|s75|s68` boots the debug image, waits until the phone is
registered on the built-in cell, then measures 60 s of the phone's time with the screen lit and
static, and 60 s with it off. It names the pthread entries from the ELF. With `--strict` (the
`wakeups` emu_test in `scripts/check.sh`) each phase fails when a timer owner outside the list
below expires, or one in it more often than its period allows.

## Before and after

EL71, emulated, 60 s a phase; counts are expiries a second. Before: 9d04c121 with the counters;
after: this branch. Screen on and off gave the same counts within one expiry, except where shown.

| Owner | Before | After (on / off) | What it was | Now |
|---|---|---|---|---|
| UI thread | 16.7 | 0.05 / 0 | a 50 ms cap on the loop's wait, LVGL's timers or not | waits on keys, the bus and a wake pipe until LVGL's next timer or the UI's next deadline; the clock's minute while lit |
| audiod | 10.0 | 0 | `bus_recv` every 100 ms; the accessory every 250 ms; the call state | waits for the bus; the accessory and the call polled only while playing or in a call; idle, the accessory is read when a request comes and calls come from telephony's events |
| debug console | 9.1 | 0 | `obexd_readline(..., 100)` to look for the UI terminal's command | waits for the UART; the terminal's command wakes it (`obexd_wake()`) |
| mediad | 5.0 | 0 | 200 ms receive | waits for messages, a scan step, the preload or the position's save |
| powerd | 2.0 | 0.21 | 500 ms loop, a battery reading every 2 s | battery reading every 5 s; the 500 ms loop only with a charger in |
| telephony status | 2.0 | 0 | 500 ms poll of registration, call and SIM | runs when the stack's loop turns (siegsm's loop hook) or a request comes; the SIM's retry deadline |
| watchdog | 2.0 | 0.46 | check every 500 ms | check every 2.2 s, the stock's period |
| logs writer | 1.0 | 0.02 | 1 s poll | waits for the feed's signal; then the batch's age (30 s) |
| telephony report | 1.0 | 0.02 / 0 | 1 s condition wait | no timeout when nothing is due; the one left is its summary 30 s after the start |
| telephony stack (RR) | 0.77 | 0 | osmocom RR's 1 s measurement timer, in idle too | idle: the measurement runs with the first block received a second after the last (`mobile-idle-meas.patch`) |
| input | 0.02 | 0 | a 60 s timeout | no timeout: key interrupts, and a held key's deadlines |
| **instants** | **37.5** | **0.75 / 0.67** | | |

S75: 0.75 / 0.69 instants a second after, the same owners and counts.
S68: 0.72 / 0.70: the same, but the UI thread expired twice in the
dark minute. Its loop has no tick while dark, so these are inferred to be LVGL's refresh after
a status event (the signal level, which moves on the S68's cell); the UI still renders while
dark (a follow-up: skip rendering until lit and redraw all then).

Interrupts, unchanged by this work: the 10 ms tick (100/s), the TPU's two frame interrupts
(216.7/s each: layer 1 runs every TDMA frame while the SCCU sleep is not merged), USART0 RX/TX
(the test's own console commands). DMAC channel 1 (the DIF, `hal/src/dif/dif.c`) shows 0.52/s
on the EL71 and 0.13/s on the S75 with the screen lit and 0 with it off: inferred to be the
minute's redraw sent in DMA blocks (not traced block by block).

## Bluetooth on

Until 2026-12-23 the Bluetooth worker polled every 50 ms, and a phone with Bluetooth on never entered
deep sleep ([field report](field-reports/2026-12-23-s75-battery.md)). Now it sleeps as with
Bluetooth off ([hw/bluetooth.md](hw/bluetooth.md#controller-sleep)). Emulated S75, GSM off, screen
dark, 15 s: 95 % off and 95 % on; before the change 0 % on.

With a quiet PAN connected: 85 % on the EL71, 84 % on the S75 (`bluetooth_test.py`). Until then an open
link polled every millisecond.

## What stays periodic

- **The PMIC watchdog's check, every 2.2 s** (`WATCHDOG_CHECK_MS`): the stock serves the PMIC
  watchdog every 2.2 s ([hw/watchdog.md](hw/watchdog.md) facts 16–17). The lease is 5 s. Clients
  that wait for events say so with `watchdog_idle()` and are not checked while they wait; the
  tick interrupt still toggles the pin every 1 s while a lease runs (see Owner decisions).
- **The battery reading, every 5 s** (powerd's `SAMPLE_MS`): the stock gauge's tick
  ([hw/battery.md](hw/battery.md) fact 40). With a charger in, powerd's 500 ms charging loop runs
  too (not idle).
- **The clock's minute, screen lit**: the UI wakes once a minute to redraw the clock (and LVGL's
  refresh for it); dark, it does not. Toasts, modals, a call's timer and the charging animation
  add their own deadlines only while shown.
- **The watchdog's liveness ping**, every 3 min to an idle client that has not beaten since:
  only the UI with the screen dark (0.006/s).
- **The log batch**: the writer wakes only when lines are pending, then at most every 30 s.
- **Telephony's summaries** at 1, 5 and 30 s after the start, once.

## Owner decisions

- The PMIC watchdog is toggled by the 2.2 s check, as the stock (fw89-sccu-sleep, D86); the
  tick toggles it only during the boot, before the check's first toggle.
- The 10 ms tick and layer 1's per-frame interrupts are the sleep branch's (D86, fw89-sccu-sleep).
  Its screen-off deferral (`cpu_sleep_defer`) was there because the services woke the CPU 37
  times a second; with this branch only the watchdog's check (0.46/s) and the battery reading
  (0.2/s) are left, both the stock's own, and the deferral is gone: the phone sleeps with the
  screen on or off.
- *Owner, 2026-12-19 ("Cover 1 and 2", D34):* a thread hung inside its event wait is caught too:
  input left waiting 10 s ("event not handled") or a 3 min liveness ping unanswered within the
  5 s lease ("no answer to ping"), both from the 2.2 s check ([hw/watchdog.md](hw/watchdog.md),
  "Idle clients"). Cost: a ping wakes only a client idle for 3 min, so the UI with the screen
  dark, 1/180 s = 0.006 wake-ups a second; lit, the clock's minute beats first, and powerd
  beats every 5 s. Worst case from a hang to the switch-off is about 31 s for the UI.
  Emulated EL71, screen dark, 420 s: 0.66 timer wake-ups a second as before (the pings are
  wake-pipe wake-ups of the UI, not timer expiries: two expected in that time, both answered, as the phone stayed on); then `fw89 wdt-hang ping` switched
  off 6.6 s after its ping and `fw89 wdt-hang event` after 11 s.
