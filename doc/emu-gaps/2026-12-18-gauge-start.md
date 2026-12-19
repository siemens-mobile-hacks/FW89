# No PMIC watchdog switch-off, no supply state across it, one battery voltage for every load

- Phone(s): el71 (any SGOLD2 phone)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the PMIC's watchdog switch-off is modelled (qemu 4d69f11d20: the emulator
  exits, see test/emu/power_test.py), but nothing starts the phone again with the reasons, no supply
  state survives it, and the battery has one voltage for every load (source). Filed on
  /workspace/pmb887x-emu, commit 2f6ddc8e2e, binary build-fresh/pmb887x-emu
- Found by: fw89-gauge, the owner's EL71 start after a watchdog switch-off (D126)
- Status: partly fixed upstream: the watchdog switch-off exists; restart with supply state and a
  loaded battery still missing; the test works around it

## What happens
The owner's EL71 read 3600 mV unloaded and 3440 mV with the screen at the start after the PMIC's
watchdog switch-off (turn-off 0x02, start reason none), where the sessions before and after read
3777–3902 mV. To test FW89's answer, the emulator would need to:
- switch the phone off when PM_WADOG stops toggling and start it again with the PMIC's turn-off
  reason and start reason as the phone keeps them (the emulator models neither the PMIC's
  watchdog nor its switch-off, [2026-12-06-pmic-d1094xx.md](2026-12-06-pmic-d1094xx.md));
- keep a supply's state (a load left on, the charger's) across it;
- give the battery a voltage that falls with the phone's load (its BATTERY peripheral has one
  voltage, set by `voltage`, whatever is switched on).

## Workaround
`test/emu/gauge_start.py` starts at 2900 mV and sets 3800 mV through QOM after powerd's first
reading, then starts again at 2900 mV throughout. It checks FW89's handling of a bad first
reading, not the cause of the owner's. The charger is toggled through QOM `PMIC.charger` twice
without a wait for the settle time.

## Would close it
A PMIC watchdog model with a switch-off and a start reason, and a battery whose voltage takes a
series resistance and the supplies' load.
