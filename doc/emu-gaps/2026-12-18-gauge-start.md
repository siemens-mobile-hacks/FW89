# No supply state across a watchdog switch-off, and one battery voltage for every load

- Phones: any SGOLD2 phone (seen on the el71)
- Status: open, seen in the source of 631b8405c5

## What happens

The PMIC's watchdog switches the emulated phone off, which ends a flash boot's emulator: it can't be
started again with the turn-off reason and supply state a phone keeps. (With `--wait-for-serial` the
machine waits for another cable boot instead and keeps TURNOFF_REASON, but no supply state.) The
BATTERY peripheral has one voltage, whatever is switched on.

## What should happen

The owner's EL71 read 3600 mV unloaded and 3440 mV with the screen on at the start after a watchdog
switch-off (turn-off 0x02, start reason none), where the sessions before and after read 3777–3902
mV. To test that start the emulator needs:

- a flash boot's restart after the switch-off with the PMIC's turn-off and start reasons
  ([2026-12-06-pmic-d1094xx.md](2026-12-06-pmic-d1094xx.md));
- the state of a supply (a load left on, the charger's) kept across it;
- a battery whose voltage falls with the load, through a series resistance.

## Minimal reproducer

`fw89 wdt-hang 1000` in a debug image: the emulator exits.

## Effect on FW89

`test/emu/gauge_start.py` starts at 2900 mV and sets 3800 mV through QOM after powerd's first
reading, then starts again at 2900 mV throughout. It checks the handling of a bad first reading, not
its cause.
