# Charger detection, charging control and the start reason

## Summary

The D1094 PMIC ([pmic.md](pmic.md)) contains the charger. The stock firmware **does not run a
charging algorithm of its own**: no part of it switches battery charging on or off by battery
voltage, temperature, battery type or time. Its software touches the charger in four places
only:

1. **Charger detection** from the PMIC's interrupt status (facts 6–9): IRQ_STATUS_1 bit 0 and
   IRQ_STATUS_2 bit 4 move a three-state "charger" variable; both clear moves it back.
2. **CHARGE_CONTROL bit 3** (the bsp calls it CHARGE_EN), set only while no charger is detected,
   during accessory identification and for powered accessories, and cleared on supply faults
   (facts 10–13). Its use fits an accessory supply better than battery charging (fact 14).
3. **A charge current limit for USB** (CHARGE_CONTROL bits 0–1, 4 and 7, and the PM_CHARGE_UC
   GPIO), set only from the USB stack's current negotiation (facts 15–18). Without USB it stays
   at its reset value: no limit programmed, PM_CHARGE_UC low.
4. **A charge-current reading** (CHARGE_STATUS) for its engineering page (fact 19).

Everything else, including current, voltage, termination and the reaction to a hot or
over-voltage battery, is left to the PMIC (facts 20–22). FW89 therefore does only what the stock
does without USB: it keeps PM_CHARGE_UC low and CHARGE_CONTROL bit 3 clear, detects the charger
from the PMIC interrupt with the stock's rules, clears bit 3 on the stock's two fault events, and
reports. It never programs a current or sets bit 3. See "FW89" below.

The start reason (key, charger, RTC alarm) follows the stock's start-mode decision (facts 23–27).

Trace names: "stock trace" is the stock firmware in the emulator with `--trace-io PMIC,GPIO
--trace-time` and the default `data-cable` accessory (T3.5b, both phones, 0–355 s, switched off
with END); "stock trace, no accessory" the EL71 with `--accessory none`; "stock trace, desktop
charger" the S75 with `--accessory desktop-charger`. The emulator's PMIC has no charger and no
interrupt output ([../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md)),
so every trace shows the no-charger case.

## Facts: register access

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | CHARGE_CONTROL (0x10) is written only with bit operations: one I2C message type clears the given bits, the other sets them, each as a read-modify-write in the I2C driver. The EL71 trace shows each as a READ of 0x10 followed by a WRITE. | el71 | Ghidra /es89/EL71 pasic_write_reg A057DB0C (clear, message flag 1), FUN_a057cbe4 (set, flag 0); confirmed by PASIC_ReadChargeStatus A01ABD78, which unmasks IRQ_MASK_1 bit 3 with the clear form; stock trace 0.8406, 0.9408, 1.0614 s | from stock code; verified (emulated) |
| 2 | A plain write of CHARGE_CONTROL is refused with a fatal error (code 0xC); so is a bit operation that touches bit 2 or bit 5 (mask 0x24). The generic register service masks 0x24 out of 0x10. | el71 | Ghidra /es89/EL71 pasic_i2c_transfer A057D920 (mode < 2 on 0x10), pasic_write_reg A057DB0C, FUN_a057cbe4, PASIC_SetRegister A04FA434 (mask 0xDB) | from stock code |
| 3 | The S75 writes CHARGE_CONTROL without a READ before it in the trace (0x00, 0x08, 0x00 at 0.8366, 0.9370, 1.0574 s): the same values as the EL71. | s75 | stock trace | verified (emulated) |
| 4 | CHARGE_CONTROL is 0x00 after reset in the D1094ED dump (the emulated part), so bit 3, the current code and bit 7 are all clear. One older part (D1094BB) has bit 5 set. | D1094 | `/workspace/pmb887x-emu/new-doc/siemens_community_docs/pmb887x-dev_unit_pmic_PASIC.md`, reset dumps | verified (reset dumps) |
| 5 | Stock PMIC interrupt: VIC 56 (SCU PM_INT), priority 3; SCU_EXTI_EDGE \|= 0x10000 (PM_INT rising edge); SCU_PM_INT_SRC \|= 0x4000 (clear), then \|= 0x1000 (enable). The handler starts a high-level task that reads IRQ_STATUS_1 and IRQ_STATUS_2. Before that, at start: IRQ_MASK_1 = 0x0A, IRQ_MASK_2 = 0x40 (a set bit masks). | el71, s75 | Ghidra /es89/EL71 pasic_irq_init A04FA29C, pasic_irq_handler A04FD714, PASIC_ReadIrqStatus A04FD6D4; masks: pasic_init A04FA504; stock trace 0.2696 s (EL71), 0.1874 s (S75) | from stock code; masks verified (emulated) |

## Facts: charger detection

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 6 | The stock keeps a charger state with three values: 1, 2 and 3. It starts at 3. | el71 | Ghidra /es89/EL71 pasic_irq_init A04FA29C (A8D9E7B9 = 3) | from stock code |
| 7 | Each time the two status bytes are read for an interrupt (and once when the accessory layer takes the PMIC's charger resource at start), the stock evaluates them in this order: **(a)** state 1 or 2 and IRQ_STATUS_1 bit 0 and IRQ_STATUS_2 bit 4 both clear → state 3, event 3 (and bit 4 is dropped from its CHARGE_CONTROL shadow); **(b)** IRQ_STATUS_1 bit 0 set and state not 1 → state 1, event 1; **(c)** IRQ_STATUS_2 bit 4 set and state not 2 → state 2, event 2; **(d)** IRQ_STATUS_2 bit 3 → event 4; **(e)** IRQ_STATUS_2 bit 1 → event 5 ("Short circuit during supply") and CHARGE_CONTROL bit 3 cleared; **(f)** IRQ_STATUS_2 bit 2 → event 6 ("Unexpected charging") and bit 3 cleared; **(g)** IRQ_STATUS_2 bit 5 → event 7 ("Battery overvoltage"), no register action. Other bits: IRQ_STATUS_1 bit 2 "Overtemperature ASIC" is a fatal system error; bit 5 audio-regulator undervoltage; IRQ_STATUS_2 bit 0 SIM-regulator undervoltage; IRQ_STATUS_1 bit 3 starts a CHARGE_STATUS read (fact 19). | el71 | Ghidra /es89/EL71 pasic_i2c_completion A057CDB4 (completion tag 1); PASIC_ControlResource A04FD31C (resource 1 reads both bytes with tag 1) | from stock code |
| 8 | Events go to the accessory power layer, which maps event 1 → its state 5, event 2 → 6, event 3 → 3, event 5 → 2 (and a timed retry), event 9 (bit 3 set done) → 0, event 10 (bit 3 cleared done) → 4; event 6 only marks a flag; events 4 and 7 are ignored. Its client, the accessory charger controller, turns states 5, 6, 3 into "charger", "USB charger" and "none" (payload 1, 2, 0 of message 0x1A77). | el71 | Ghidra /es89/EL71 acc_phy_power_pmic_event A04CD6F0, acc_phy_power_on_message A04CD810, FUN_a06f026c (client callback), FUN_a061d2d4 (charger controller, message 0x1A77), FUN_a061d24c, FUN_a061d188 | from stock code; the names "charger" and "USB charger" are an inference |
| 9 | So IRQ_STATUS_1 bit 0 means a charger and IRQ_STATUS_2 bit 4 a USB supply; with both seen, the state ends at 2. Whether the bits are levels or latched events is not known; the stock only reads them at interrupts and at that one start read, so FW89 does the same and never polls them. | el71 | facts 7, 8 | inference |

## Facts: CHARGE_CONTROL bit 3

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 10 | Bit 3 is set only while the charger state is 3 (no charger) and not already set; clearing it is allowed in any state. | el71 | Ghidra /es89/EL71 PASIC_SetChargeEnabled A04FB79C (state check A04FB814–A04FB820) | from stock code |
| 11 | Its users are the accessory layer only: bit 3 is set while an accessory is identified (identification state 3, A06F15BC) and again for some accessory types (A06F1954), and cleared when identification ends with a PHY type below 0x16 or 0x17 (A06F1704), when accessory detection starts (A06F1A6C) and on the PMIC faults of fact 7 (e), (f). | el71 | Ghidra /es89/EL71 acc_detection_process A06F10F8, acc_phy_power_request A04CD248, FUN_a06f19a4, acc_phy_power_on_message A04CD810 (messages 0x1B5B clear, 0x1B5C set) | from stock code |
| 12 | Stock trace: cleared at 0.84 s, set at 0.94 s, cleared at 1.06 s on both phones with the data cable, and the same on the S75 with the desktop charger accessory. Without any accessory the EL71 only clears it at 0.84 s and never sets it. Nothing writes 0x10 later in 200 s (EL71) and 355 s (S75), including the switch-off. | el71, s75 | stock traces | verified (emulated) |
| 13 | No other code writes CHARGE_CONTROL: the callers of the two bit operations are PASIC_SetChargeEnabled, PASIC_SetChargeCurrent, PASIC_ReadChargeStatus (0x03 and 0x11 only), PASIC_SetVoltage (other registers) and PASIC_SetRegister, whose callers are a test service (FUN_a057c83c) and FUN_a04fd730 (registers 0x44 and 0x46). | el71 | Ghidra /es89/EL71 callers of A057DB0C and A057CBE4; PASIC_SetRegister A04FA434 callers | from stock code |
| 14 | Bit 3 is set only with no charger present, while an accessory is being powered, and is cleared on a supply short circuit and on "unexpected charging". That fits an output that powers accessories through the system connector better than "battery charging enable", the bsp's name. | el71 | facts 7, 10–12 | inference |

## Facts: charge current (USB)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 15 | The only source of a charge current is the USB stack: the charger controller passes the negotiated current in mA (message 0x1B5A) and the accessory layer turns it into a code: below 75 → 0, 75–149 → 1, 150–299 → 2, 300–399 → 3, 400–499 → 4, 500 and more → 5. It reports 0, 75, 150, 300, 400 mA for codes 0–4. | el71 | Ghidra /es89/EL71 FUN_a06f047c → acc_phy_power_set_usb A04CD120 → acc_phy_power_on_message A04CD810 (0x1B5A) | from stock code |
| 16 | Codes 1–4 are accepted only in charger state 1 or 2. In state 1: clear bits 0, 1, 4; set bit 7 and the current field = code − 1 (75, 150, 300, 400 mA, the bsp's CURRENT names). In state 2: clear bits 0, 1; set bits 7, 4 and the current field. Code 5 in state 1 clears bits 7 and 4 (no programmed limit); in state 2 it is refused. | el71 | Ghidra /es89/EL71 PASIC_SetChargeCurrent A04FB884 | from stock code |
| 17 | Code 0 writes no register; it drives the PMIC-side port resource 0x5C low. After a programmed current is written (completion tag 0x21), or when it is already in place, resource 0x5C is driven high. | el71 | Ghidra /es89/EL71 PASIC_SetChargeCurrent A04FB884, pasic_i2c_completion A057CDB4 (tag 0x21) | from stock code |
| 18 | Resource 0x5C is GPIO 44, PM_CHARGE_UC (T_OUT1). The stock drives it as an output, low (0x500): from its GPIO table at start (0.2692 s, LR A04D1860), from pasic_init (LR A04FA584), from code 0 at start (LR A04FB92C), and again at switch-off (EL71 207.659 s, LR A04FB92C and A04FA6F0; S75 291.58 s, LR A0243A94). It is never driven high in the traces. | el71, s75 | stock traces; bsp `siemens-sg2-elka.toml:67`, `siemens-sg2-x75.toml:93` | verified (emulated) |
| 19 | CHARGE_STATUS (0x11): the stock unmasks IRQ_MASK_1 bit 3, sets bit 7 of 0x11, and on IRQ_STATUS_1 bit 3 reads 0x11 and converts it: below 0x1F is 0 mA, otherwise ((raw >> 5) + 1) × 200 mA; then it masks bit 3 again. Only the engineering page "Charge-Monitor" (a Minimonitor page, A01D9418) asks for it. | el71 | Ghidra /es89/EL71 PASIC_ReadChargeStatus A01ABD78, pasic_i2c_completion A057CDB4 (tag 5), FUN_a01ab49c, ChargeCurrentStatusCallback A01AB56C | from stock code |

## Facts: what the stock leaves to the PMIC

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 20 | Nothing in the stock switches charging by battery voltage, temperature, battery type (AKKU_TYP), elapsed time or end of charge: no caller of the PMIC charger functions belongs to the battery code, and those functions are the only writers of CHARGE_CONTROL and PM_CHARGE_UC (facts 13, 18). The battery code reads the battery voltage ("AKKU_MESS", GetAkku) and keeps statistics ("ChargeCount", "TimeSinceLastCharge"). | el71 | Ghidra /es89/EL71 callers of A04FB79C (A057D3E8, A057D46C, A04CDA5C, A04CDAE0), of A04FB884 (A04CD8F0, A04CD978, A04CDBB0); strings A01D95CC, A08514BC–A08514F3 | from stock code |
| 21 | The PMIC itself reports "Battery overvoltage" (IRQ_STATUS_2 bit 5), "Unexpected charging" (bit 2) and records turn-off reason 9 (overvoltage) and 2 (undervoltage) ([pmic.md](pmic.md) fact 6): it supervises the battery. | D1094 | fact 7; bsp `D1094XX.cfg` | from stock code (names) |
| 22 | So charging current, voltage, termination, pre-charge of an empty battery and thermal limits are the PMIC's own (and the charger's). Neither the limits nor the PMIC's behaviour are documented anywhere FW89 has. | D1094 | facts 13, 20, 21 | inference |

## Facts: start reason

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 23 | The stock keeps five start sources (A8E276AC, set by FUN_a04d21f4 → FUN_a0548a30): 0 power key held at start; 1 an accessory/USB condition (A8D941B8 set or A8D941B4 = 3); 2 external power, set from the accessory manager's charger messages (A8F57E38); 3 RTC alarm (rtc_service_initialize, then the alarm state A8D809C4); 4 battery above 3200 mV (GetAkku(0, 3) > 0xC80). With no source registered, 0 and 4 count as true. | el71 | Ghidra /es89/EL71 FUN_a04ae458/FUN_a04ae3e8 (0), FUN_a04cb2c0/FUN_a04cb004 (1, 2), FUN_a04b0374/FUN_a04b0304 (3), FUN_a01a3044/FUN_a01a2fdc/FUN_a01a3320 (4), FUN_a0548a44 | from stock code |
| 24 | Power key at start: the ON/OFF line on KP_IN0, read once early as a pulled-up input (low = pressed). FW89's `hal_keypad_end_held()` reads it the same way ([keypad.md](keypad.md) fact 9). | el71 | Ghidra /es89/EL71 pmic_on_off_output_read A0518370, power_key_is_pressed A04B7AB0, FUN_a04ae458 | from stock code |
| 25 | Start-mode decision at power-on: RTC alarm → alarm mode (4); else power key or source 1 → normal mode (2); else external power → charge-only mode (3); else 0 (switch off again). Normal mode then needs the battery above 3200 mV, otherwise charge-only with external power, else 0. | el71 | Ghidra /es89/EL71 FUN_a0548ab4 | from stock code |
| 26 | Mode 3 starts the "ChargeOnlyModeModeMMI" process. In it, losing the charger switches the phone off (SwitchPhoneOff on charger message 0x26). | el71 | Ghidra /es89/EL71 FUN_a050240c, FUN_a05ab7b8; FUN_a04cb2c0 (message 0x1A08 with client 0x25) | from stock code |
| 27 | The first IRQ status read at start (completion tag 2) records IRQ_STATUS_1 bit 1, bit 0 or neither in three flags (A8D9E7A8, A8D9E7AC, A8D9E7A4) and tells the mode manager. Where the flags are used was not found. | el71 | Ghidra /es89/EL71 pasic_init_registers A057C960, pasic_i2c_completion A057CDB4 (tag 2), FUN_a04b04a8 | from stock code; use unknown |

## FW89

`platform/power/charger.c` (`platform/power.h`, "Charger"), on both phones:

1. **At start** (`power_charger_init()` from board start, before the PMIC interrupt is enabled):
   PM_CHARGE_UC output low (fact 18); CHARGE_CONTROL bit 3 cleared with a bit operation, as the
   stock's accessory detection does at start without an accessory (facts 11, 12); IRQ_MASK_1 =
   0x0A, IRQ_MASK_2 = 0x40 (fact 5); one read of both status bytes, evaluated as the stock's start
   read (fact 7). `hal_keypad_end_held()` is latched for the start reason.
2. **PMIC interrupt** (fact 5): the handler only wakes the charger thread
   (`pmb887x_power.c`), which reads both status bytes and evaluates them with fact 7 in
   `power_charger_eval()` (`charger_eval.c`, pure). Fault events (e), (f) clear bit 3 again, as
   the stock does; FW89 never sets it, so this only repeats the stock. Overtemperature (fact 7)
   logs and switches the phone off, FW89's equivalent of the stock's fatal error.
3. **Reports:** `power_charger()` (state); `power_charger_wait()` (events, for powerd, T4.3, to
   publish as `POWERD_EVT_CHARGER` on `BUS_TOPIC_BATTERY`); `pmic_charger()` (present, absent);
   `power_start_reason()` with fact 25's order: alarm (never in v1: FW89 doesn't set RTC
   alarms), key, external power (charger state 1 or 2 at start), none. `fw89 power-info` prints
   `charger=<absent|present> state=<none|charger|usb> start=<reason>`.
4. **Never:** a charge current or limit (facts 15–17: USB only, no USB in v1), setting bit 3
   (facts 10–14), PM_CHARGE_UC high, or CHARGE_CONTROL bits 2 and 5; `hal/pmic` refuses a plain
   write of 0x10 and any bit operation on 0x24 there (fact 2). The charge-only mode and the
   battery checks of fact 25 belong to powerd (T4.3).

Host tests: `test/host/platform/test_charger.c`: every rule of fact 7 and the start reason, and
`hal/pmic` with the charger code on simulated PMIC registers (start-up writes, plug events,
faults, the refused writes, overtemperature).
Emulator: `test/emu/power_test.py` checks the start-up writes on both phones (fact 5 masks,
bit 3 cleared by a READ and a WRITE of 0x10 that keeps the other bits, PM_CHARGE_UC 0x500, no
other write of 0x10). The charger itself can't be exercised there (D13).

## Open questions

- What bit 3 of CHARGE_CONTROL really switches (fact 14) and what bits 4 and 7 do (fact 16).
- Whether IRQ_STATUS bits are levels or latched events (fact 9).
- The PMIC's own charging limits and termination (fact 22): a datasheet or measurement (T7.4).
- Whether the stock behaves differently with a real charger or a USB host (no trace exists: the
  emulator has neither, [../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md)).
- Fact 27's flags, and source 1 of fact 23.
