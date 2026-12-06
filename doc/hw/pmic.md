# PMIC (D1094, "Power ASIC")

## Summary

Both phones have a Dialog D1094 power-management chip ("PASIC" in the stock firmware) on the I2C
bus at 0x31. It switches the supplies, drives the backlight, the audio amplifiers and the window
watchdog ([watchdog.md](watchdog.md)), records why it last switched the phone off, and charges.

FW89 has **one owner of the PMIC's registers**: `hal/src/pmic/pmic.c` (`hal/pmic.h`). Every user
(`hal/light`, `hal/pmic_audio`, `platform/pmic`) reads and writes through it, under one lock that
also covers read-modify-write and register sequences; `hal/i2c` underneath serialises single
transfers only. `platform/pmic` (`pmic_init()` at board start) checks the identification, reads
the turn-off reason and the interrupt status once, before anything else can change them, and logs
them ("pmic: id 0x85 (Dialog model 5 revision 0), last turn-off 0x.. <reason>"). `fw89 power-info`
shows the same. FW89 v1 doesn't charge and doesn't control charging; it only reads.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | I2C address 0x31. The register map is the bsp's D1094XX superset (Dialog Mozart and ST Twigo4). | el71, s75 | bsp `lib/data/board/siemens-el71.toml:15-19`; `lib/data/peripheral/pmic/D1094XX.cfg` | from stock code (map reconstructed from EL71) |
| 2 | IDENTIFICATION (0x00): model in bits 2:0, revision in bits 6:3, vendor in bit 7 (1 Dialog, 0 ST). The stock firmware accepts the signatures 0x84, 0x04, 0x85, 0x05, 0x86 and 0x06; FW89 compares model and vendor (mask 0x87) against them. | D1094 | bsp `D1094XX.cfg:10` and its IDENTIFICATION fields | from stock code; the mask is an inference |
| 3 | Both emulated phones read 0x85 (Dialog, model 5, revision 0). | el71, s75 | `test/hal/suites/pmic.c`, `test/emu/power_test.py` | verified (emulated) |
| 4 | Stock start-up (first 1 s): read 0x00; write IRQ_MASK_1 (0x03) = 0x0A and IRQ_MASK_2 (0x04) = 0x40; read IRQ_STATUS_1/2 (0x01, 0x02); write SUPPLY_ENABLE_1 (0x06) = 0x0D (later 0x1D with audio), 0x0B = 0x12, 0x07 = 0x09; CHARGE_CONTROL read, written 0x00 then 0x08 at 0.94 s. The stock keeps a shadow of POWER (0x0E) initialised to 0x10. | el71 | stock trace (`--trace-io PMIC --trace-time`, see [../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md)); Ghidra /es89/EL71 pasic_irq_init A04FA29C (shadow at A04FA328) | verified (emulated); from stock code |
| 5 | FW89 writes neither the IRQ masks nor the charger registers of fact 4; SUPPLY_MODE and SUPPLY_ENABLE_1 only to add the audio regulator (`hal/pmic_audio`, read-modify-write). Its other PMIC writes are the backlight (`hal/light`) and the switch-off. The rest stays at the PMIC's reset values (the emulator reads SUPPLY_ENABLE_1 = 0x2F before FW89's write). | el71, s75 | `test/emu/power_test.py` PMIC trace | verified (emulated) |
| 6 | TURNOFF_REASON (0x05): 0 undefined, 1 no reason stored, 2 undervoltage VBATT, 3 undervoltage REG3, 4 undervoltage REG2A, 5 undervoltage REG1, 6 shutdown by register, 7 watchdog minimum time, 8 watchdog maximum time, 9 overvoltage VBATT. | D1094 | bsp `D1094XX.cfg` (TURNOFF_REASON values) | from stock code (names) |
| 7 | The stock reads TURNOFF_REASON only on demand, for its turn-off log ("TurnOff_PAsic!"), not at start-up. | el71 | Ghidra /es89/EL71 PASIC_ReadTurnoffReason A04FD4E8 (callers FUN_a04e62e4 → FUN_a0561038), PMIC_GetTurnoffReason A04FD558 used in FUN_a04e6084 | from stock code |
| 8 | The emulator returns 0x20 for TURNOFF_REASON (not a code of fact 6) and never changes it. | el71, s75 | HAL suite pmic; power test | verified (emulated); emulator gap |
| 9 | Switch-off request: POWER (0x0E) \|= POWEROFF (bit 2), written from the shadow: 0x10 → 0x14. | el71 | Ghidra /es89/EL71 PASIC_PowerOff A04FD51C; caller FUN_a04d2778, from the power-state machine FUN_a0549404 at A054983C (target level 0) | from stock code |
| 10 | If the request can't be sent, the stock toggles PM_WADOG every 112.5 ms (0x1B774 µs) without end, which breaks the watchdog's minimum time ([watchdog.md](watchdog.md) fact 18). | el71 | Ghidra /es89/EL71 FUN_a04d2778, trigger_wdt A04D1C74 | from stock code |
| 11 | In the emulator, the stock EL71 switches off (END held 4 s) by writing SUPPLY_ENABLE_1 = 0x0D and toggling PM_WADOG every 0.112 s; the S75 writes SUPPLY_ENABLE_1 = 0x0D and keeps its 2.2 s toggle. No write of POWER was seen in those traces. | el71, s75 | [../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md) | verified (emulated) |
| 12 | PM_CHARGE_UC (GPIO 44) is an output the stock drives low (0x500), not a charger-present input. The stock identifies chargers in its accessory layer ("Acc Phy Charger", "Desktop Charger", "Standard Charger"). IRQ_STATUS_1 bits 0 and 3 and IRQ_STATUS_2 bit 4 are charger events whose meaning is not settled. | el71, s75 | stock trace (GPIO_PIN44 writes); Ghidra /es89/EL71 strings; bsp `D1094XX.cfg` (IRQ_STATUS fields) | verified (trace); inference (meaning) |

## Switching off

`power_off()` (`platform/power/power.c`), called by the UI's shutdown screen
(`ui_port_switch_off()`, after `sync()`) and by `fw89 poweroff`:

1. Stop PCM if it plays; DSP standby (`dsp_power_down()`, PW_DOWN).
2. Backlight off; panel to sleep.
3. Fact 9: POWER \|= POWEROFF.
4. Fact 10, always: IRQs masked, PM_WADOG toggled every 112.5 ms until the power goes.

Step 4 follows the stock's fallback, which is also what the emulated stock EL71 does at every
switch-off (fact 11). If the PMIC honours step 3, the phone is off before step 4 matters, and the
next start's turn-off reason is 6; if not, the watchdog switches it off within the window's
minimum and the reason is 7. Either way the next `fw89 power-info` (or the start log) tells which
one acted, which settles the open question below on the first hardware run. Every PMIC write of
steps 3–4 is checked in `test/emu/power_test.py` on the trace; the emulator doesn't switch off
(D13).

## Charger

`pmic_charger()` returns "unknown" in v1: neither a PMIC status bit nor a GPIO is known to mean
"charger present" (fact 12). FW89 never enables or controls charging and never enters a
charge-only mode; the PMIC's own charging (CHARGE_CONTROL as the stock left it) is untouched.

## Open questions

- Whether the D1094 switches off on POWEROFF alone (fact 9 against fact 11). The first hardware
  switch-off answers it (turn-off reason 6 or 7 at the next start).
- What SUPPLY_ENABLE_1 = 0x0D at the stock's switch-off is for (fact 11): probably the audio
  regulator off. FW89 doesn't write it.
- Which PMIC bit or GPIO says "charger present", and what starts the phone when a charger is
  plugged in (fact 12). Needs a hardware trace with a charger.
- What started the phone (key, charger, RTC alarm): the stock's start reason isn't found yet.
