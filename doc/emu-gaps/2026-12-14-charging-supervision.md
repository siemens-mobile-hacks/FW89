# Charging can't be exercised: no charger, no fault interrupts, no charge current, fixed analog inputs

- Phone(s): el71, s75, s68, e71
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the charger event and its interrupt (PM_INT) are modelled (qemu 25b692773d,
  823f18d299) and the battery voltage and board temperature can be set while the phone runs; still
  no charge current, no battery response to it and no fault bits (source). Filed on
  /workspace/pmb887x-emu, binary /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: the charging supervision task (doc/powerd.md, "Charging supervision"), 2026-12-14
- Status: partly fixed upstream: charger event and interrupt; no charge current, battery response or
  faults

**Update 2026-12-18 (S66, S65):** pmb887x-emu 2f6ddc8e models the D1094's charger on the SGOLD
devices: the `charger` property of `/machine/peripheral/PMIC` raises PM_INT and IRQ_STATUS_1 bit 0,
`/machine/peripheral/BATTERY voltage` (mV) and `/machine/peripheral/VCXO_TEMP temperature` (°C)
change while the phone runs, and the stock S66 charges, pauses, reaches full and faults there
([../hw/sgold-s66-charging.md](../hw/sgold-s66-charging.md); `test/emu/sgold_charge.py` runs FW89
through the same cases). Still missing there: the battery's response to the current (the voltage
is set by hand), USB, the PMIC's fault bits and the charge current. The rest of this note stands
for the el71, s75 and s68.

## What happens

powerd's charging supervision reacts to five inputs. The emulator gives none of them a way to
change while FW89 runs:

| Input | FW89 uses | Emulator |
|---|---|---|
| Charger plugged in or out | PMIC interrupt (VIC 56), IRQ_STATUS_1 bit 0, IRQ_STATUS_2 bit 4 ([../hw/charging.md](../hw/charging.md) facts 5–9) | no interrupt output and no charger presence ([2026-12-06-pmic-d1094xx.md](2026-12-06-pmic-d1094xx.md)); `--accessory desktop-charger` on the S75 sets no status bit |
| The PMIC's faults | IRQ_STATUS_2 bit 1 (short), bit 2 (unexpected charging), bit 5 (battery overvoltage) | plain registers, never set, no interrupt |
| The battery's response to a current | the voltage rising towards the 4100/4200 mV band and full at 4150 mV | the battery's voltage changes only when a test sets it (`qom-set`, since pmb887x-emu 2f6ddc8e2e: [2026-12-06-battery-adc-fixed.md](README.md#fixed-upstream)), not with a current; CHARGE_CONTROL and PM_CHARGE_UC change nothing |
| The board temperature | M_0 (TVCXO NTC) through FW89's single conversions | set by a test only (`VCXO_TEMP`'s `temperature`, since pmb887x-emu 2f6ddc8e2e), not by the charge; FW89 read 21.6 °C on the EL71 (2026-12-14) |
| The charge current | CHARGE_STATUS (0x11), PM_CHARGE_UC | not modelled |

**No stock trace with a charger either** (follow-up 2026-12-14): the EL71 board has no charger
accessory and the S75's `desktop-charger` sets no PMIC status bit, so the stock firmware never
grants a class, never asks for a current and never writes CHARGE_CONTROL bits 0–1/4/7 or drives
PM_CHARGE_UC high in the emulator. Its board temperature there is the stale 2430 (−30 °C,
[2026-12-11-stock-temperature-stale.md](README.md#fixed-upstream)), which would also
force the stepped path (charging.md fact 44) instead of the pulsed one a real phone takes at room
temperature. Stock RAM 75 s after start (EL71v45 copy, data cable): Q 100, layer-1 state 0x09,
battery row A01DDB30, charger state 8.


Since 2026-12-19 it also hides the case of [../hw/charging.md](../hw/charging.md) fact 77: with
no charge current there is no supply to sag, so IRQ_STATUS_1 bit 0 never drops while the current
flows; FW89's reaction (pulses stopped, the charge started again after 397 ms) is checked only by
hardware.

## What should happen

On the phones the D1094 reports a charger by interrupt and charges the battery
([../hw/charging.md](../hw/charging.md)); the owner's EL71 charged under FW89 (D97). The stock
firmware reads every input above (charging.md facts 28–41).

## Minimal reproducer

```sh
E="python3 tools/emu/emu.py"
$E start gap-chg --device siemens-s75 --flash build/s75-debug/powerd-test/flash.bin --serial \
    --accessory desktop-charger --trace-io PMIC --trace-time
$E serial gap-chg --send 'fw89 power-info\r'   # charger=present? state=none: no charger
$E stop gap-chg
```

`power-info` prints `state=none`, and the PMIC trace shows no read of IRQ_STATUS after the start
read: no interrupt ever comes.

## Effect on FW89

`test/emu/charge_test.py` fakes the supply, the temperature and the fault events in powerd
(`fw89 powerd fake-charger / fake-temp / fake-events`). The fake supply is passed on to
platform/power, so the CHARGE_CONTROL writes and GPIO 44 are FW89's real ones, read from the
emulator's PMIC and GPIO traces. They are compared with the stock's *documented* writes (D98),
because the stock can't be traced with a charger. Untested in the emulator:
- the real interrupt path;
- the voltage rising under charge, and with it full detection and the timeout (simulated in
  `test/host/powerd/test_charge.c`);
- what the PMIC does with the current.

The owner's first charges are attended ([../powerd.md](../powerd.md), "First charge on
hardware").

## The battery's voltage doesn't follow the charge current (2026-12-14)

On hardware, a pulse's current lifts the battery's reading; the first EL71 charge in charge-only
mode ended as full at 4070 mV because its readings fell in pulses ([../hw/charging.md](../hw/charging.md)
facts 52, 53). The emulator's battery ADC gives the same value whatever GPIO 44 and CHARGE_CONTROL
do, so that charge can't be reproduced there. `test/host/powerd/test_charge.c`
(`test_pulse_readings`) reproduces it with the readings, and `test/emu/charge_test.py` checks
only that no reading is taken during a pulse (`in-pulse=0`) and that no full comes.
