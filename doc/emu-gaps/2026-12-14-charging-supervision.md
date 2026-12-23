# Charging can't be exercised: no charge current, no battery response, no faults

- Phones: all
- Status: open, seen in the source of 631b8405c5. The charger event with its interrupt is modelled
  (`/machine/peripheral/PMIC` property `charger`), and tests can set the battery voltage
  (`/machine/peripheral/BATTERY` `voltage`, mV) and the board temperature
  (`/machine/peripheral/VCXO_TEMP` `temperature`, °C) while the phone runs

## What happens

| Input of the charging supervision | Emulator |
|---|---|
| The PMIC's faults: IRQ_STATUS_2 bit 1 (short), bit 2 (unexpected charging), bit 5 (battery overvoltage) | never set, no interrupt |
| The battery's response to a current: the voltage rising towards the 4100/4200 mV band | the voltage changes only when a test sets it; CHARGE_CONTROL and PM_CHARGE_UC change nothing |
| The charge current: CHARGE_STATUS (0x11), PM_CHARGE_UC | not modelled |
| The supply sagging under the current ([../hw/charging.md](../hw/charging.md) fact 77: IRQ_STATUS_1 bit 0 drops while the current flows) | never happens |
| A USB charger on the SGOLD phones | not modelled |

The EL71 board has no charger accessory, and the S75's `--accessory desktop-charger` sets no PMIC
status bit.

## What should happen

On the phones the D1094 reports a charger by interrupt and charges the battery (charging.md facts
28–41). A pulse's current lifts the battery's reading (facts 52, 53): a full detection that takes
readings during pulses ends a charge too early, which can't be reproduced here.

## Minimal reproducer

```sh
E="python3 tools/emu/emu.py"
$E start gap-chg --device siemens-el71 --flash <debug FW89 fullflash> --serial --trace-io PMIC --trace-time
$E mon gap-chg 'qom-set /machine/peripheral/PMIC charger true'
$E serial gap-chg --send 'fw89 power-info\r'   # charging, but the battery's voltage never moves
$E stop gap-chg
```

## Effect on FW89

- `test/emu/charge_test.py` fakes the supply, the temperature and the fault events in powerd
  (`fw89 powerd fake-charger`, `fake-temp`, `fake-events`); the CHARGE_CONTROL writes and GPIO 44
  are FW89's real ones, compared with the stock's documented writes. `test/emu/sgold_charge.py` runs
  the S66 and S65 through the charger, battery and temperature properties, where the stock also
  charges, pauses, reaches full and faults
  ([../hw/sgold-s66-charging.md](../hw/sgold-s66-charging.md)).
- Only on a phone: the voltage rising under charge, full detection and the timeout (simulated in
  `test/host/powerd/test_charge.c`, `test_pulse_readings`), the sagging supply, and what the PMIC
  does with the current. First charges are attended ([../powerd.md](../powerd.md), "First charge on
  hardware").
