# Charger detection, charging control and the start reason

## Summary

**Open hardware issue.** See [EL71 and S68 overvoltage evidence](charging-overvoltage.md)
before planning charging tests. The charging regulator remains unverified on these phones.

The D1094 PMIC ([pmic.md](pmic.md)) contains the charger. **The stock firmware runs a charging
algorithm** (facts 28–41; until 2026-12-14 this page said it didn't, see "Corrections"). Its
software touches the charger in five places:

1. **Charger detection** from the PMIC's interrupt status (facts 6–9): IRQ_STATUS_1 bit 0 and
   IRQ_STATUS_2 bit 4 move a three-state "charger" variable; both clear moves it back.
2. **CHARGE_CONTROL bit 3** (the bsp calls it CHARGE_EN), set only while no charger is detected,
   during accessory identification and for powered accessories, and cleared on supply faults
   (facts 10–14). Its use fits an accessory supply better than battery charging.
3. **The charging state machine** of the battery process (facts 28–41): every 5 s it reads the
   battery's highest and lowest voltage and the board temperature, gates on a temperature window
   with hysteresis, starts only below 4150 mV, keeps the voltage in a 4100/4200 mV band (or
   pulses towards 4200 mV), stops when its request falls to 0 (full), restarts below 4000 mV,
   gives up after 2160 checks (3 h), and faults on a battery above 4250 mV for more than 10
   checks.
4. **The charge current and PM_CHARGE_UC** (facts 15–18): the state machine's request in mA goes
   through the accessory layer to `PASIC_SetChargeCurrent`; any non-zero code drives PM_CHARGE_UC
   high, code 0 drives it low. For a standard charger outside the stepped path the request is
   0xFFFF, code 5: no programmed limit (fact 37).
5. **A charge-current reading** (CHARGE_STATUS) for its engineering page (fact 19).

What the PMIC does by itself (limits, termination, pre-charge, its reaction to a hot or
overvoltage battery) and what PM_CHARGE_UC low really means are not known: the owner's EL71
charged under FW89 with PM_CHARGE_UC low ([../decisions.md](../decisions.md) D97). **FW89
charges as the stock does** (D98): on every phone (the EL71, E71, S75 and S68; facts 61–66),
with a wall charger, the same state machine, requests, CHARGE_CONTROL writes and PM_CHARGE_UC,
with stricter fault handling. CHARGE_CONTROL bit 3 stays clear. See "FW89" below.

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

## Facts: charge current

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 15 | The charge current comes from the battery process's charging state machine (facts 28–41), not only from USB: its regulator calls the callback at *(A8E09978 + 0x10) with the request in mA on every change (FUN_a01aba08, FUN_a01ab8f0, the pulse timer's submit FUN_a01ab5bc); the callback A061DB70 → A06F04E0 → acc_phy_power_set_usb A04CD120 posts message 0x1B5A, and acc_phy_power_on_message A04CD810 turns it into a code: below 75 → 0, 75–149 → 1, 150–299 → 2, 300–399 → 3, 400–499 → 4, 500 and more (0xFFFF included) → 5, and calls PASIC_SetChargeCurrent A04FB884, its only caller of that kind. It reports 0, 75, 150, 300, 400 mA for codes 0–4. The accessory controller FUN_a0541bc4 hands the callback over with its grants for the standard charger, USB, limited USB and the car kit (the class names: research, inference). | el71 | Ghidra /es89/EL71 A04CD810 (0x1B5A), FUN_a01aba08, FUN_a01ab8f0, FUN_a0541bc4 | from stock code (corrected 2026-12-14) |
| 16 | Codes 1–4 are accepted only in charger state 1 or 2. In state 1: clear bits 0, 1, 4; set bit 7 and the current field = code − 1 (75, 150, 300, 400 mA, the bsp's CURRENT names). In state 2: clear bits 0, 1; set bits 7, 4 and the current field. Code 5 in state 1 clears bits 7 and 4 (no programmed limit); in state 2 it is refused. | el71 | Ghidra /es89/EL71 PASIC_SetChargeCurrent A04FB884 | from stock code |
| 17 | Code 0 writes no register; it drives the PMIC-side port resource 0x5C low. After a programmed current is written (completion tag 0x21), or when it is already in place, resource 0x5C is driven high. | el71 | Ghidra /es89/EL71 PASIC_SetChargeCurrent A04FB884, pasic_i2c_completion A057CDB4 (tag 0x21) | from stock code |
| 18 | Resource 0x5C is GPIO 44, PM_CHARGE_UC (T_OUT1). The stock drives it as an output, low (0x500): from its GPIO table at start (0.2692 s, LR A04D1860), from pasic_init (LR A04FA584), from code 0 at start (LR A04FB92C), and again at switch-off (EL71 207.659 s, LR A04FB92C and A04FA6F0; S75 291.58 s, LR A0243A94). It is never driven high in the traces. | el71, s75 | stock traces; bsp `siemens-sg2-elka.toml:67`, `siemens-sg2-x75.toml:93` | verified (emulated) |
| 19 | CHARGE_STATUS (0x11): the stock unmasks IRQ_MASK_1 bit 3, sets bit 7 of 0x11, and on IRQ_STATUS_1 bit 3 reads 0x11 and converts it: below 0x1F is 0 mA, otherwise ((raw >> 5) + 1) × 200 mA; then it masks bit 3 again. Only the engineering page "Charge-Monitor" (a Minimonitor page, A01D9418) asks for it. | el71 | Ghidra /es89/EL71 PASIC_ReadChargeStatus A01ABD78, pasic_i2c_completion A057CDB4 (tag 5), FUN_a01ab49c, ChargeCurrentStatusCallback A01AB56C | from stock code |

## Facts: what is left to the PMIC

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 20 | *Corrected 2026-12-14:* the battery process does switch charging by battery voltage, temperature and elapsed time (facts 28–41). Its callers of the PMIC functions are indirect, through the callback of fact 15, which is why the direct callers of A04FB884 (A04CD8F0, A04CD978, A04CDBB0, all in the accessory layer) didn't show it. | el71 | facts 15, 28–41 | from stock code |
| 21 | The PMIC itself reports "Battery overvoltage" (IRQ_STATUS_2 bit 5), "Unexpected charging" (bit 2) and records turn-off reason 9 (overvoltage) and 2 (undervoltage) ([pmic.md](pmic.md) fact 6). | D1094 | fact 7; bsp `D1094XX.cfg` | from stock code (names) |
| 22 | *Corrected 2026-12-14:* the stock sets the current and the voltage band, the temperature window, the full and restart voltages, the timeout and an overvoltage guard itself (facts 28–41). What the PMIC adds on its own (a current limit with code 5, termination, pre-charge of an empty battery, any thermal cut-off) is not documented anywhere FW89 has; the research cites the D1094ED datasheet §11.1.2.6 for a trickle charge below 3.2 V (20–100 mA, 1 h limit), unverified. | D1094 | facts 21, 37 | inference |

## Facts: the charging state machine

Ghidra /es89/EL71 (read only) and the EL71v45 fullflash. The process is the battery process's
charger part; its periodic message is message 3 of FUN_a01a6c80. "H" is the highest and "L" the
lowest battery reading of the interval, "T3" the board temperature (AMC channel 3,
[battery.md](battery.md) facts 28–33) and "Tb" the battery temperature the stock derives from
it, all in mV and 0.1 K. "P" is the battery parameter row (fact 29). Status values are those the
machine posts with FUN_a01a7138 (fact 41).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 28 | **The check:** message 3 (A01A6F70) counts the check (FUN_a01a7048), restarts its timer with 1083 ticks while charging (0x43B, literal A01A7038; other states through A01D4B34), then measures (FUN_a01ac568, fact 32), checks the temperature (FUN_a01ab304, fact 33) and runs one step of the state (FUN_a01a694c, branch table A01A6994, 13 entries). The OS tick is 60/13 ms = 4.615 ms (the pulse timing divides by 4615, FUN_a01ab8f0), so a check comes every 4.998 s. | el71 | Ghidra FUN_a01a6c80, A01A6F70–A01A6FE4 | from stock code |
| 29 | **The battery parameter rows:** A01DD108, 30 rows of 100 bytes: +0 an index, +4 an identification resistance in Ω, +8 most likely the capacity in mAh (600–1000). In EL71v45 the words +0x0C..+0x60 are the same in every row: +0x0C 4000, +0x10 4250, +0x14 3000, +0x18 4050, +0x1C 4150, +0x20 4100, +0x24 4200, +0x28 4200, +0x2C 4280, +0x30 2730, +0x34 3180, +0x38 0, +0x3C 1000, +0x40 100, +0x44 1000, +0x48 0, +0x4C 100, +0x50 5, +0x54 20, +0x58 20, +0x5C 1, +0x60 0. The words used by the code read here are named in facts 33–38; +0x14, +0x18, +0x2C, +0x44 and +0x48 were not seen used. | el71 | fullflash bytes 0x1DD108–0x1DDC7F; Ghidra A01DDB30 (row 27) | verified (fullflash) |
| 30 | **The supply records:** A01D938C, 5 records of 24 bytes: +0 class, +4 (6500, 5000, 5000, 12000: most likely the nominal input in mV), +8 current limit, +0xC step, +0x10 pulse allowed, +0x14 stepped. Class 1 (standard charger) 450 / 450 / 1 / 0; class 2 (USB) 400 / 100 / 1 / 1; class 3 (limited USB) 75 / 75 / 0 / 1; class 4 (car kit) 700 / 700 / 1 / 0; class 0 all 0. | el71 | fullflash bytes 0x1D938C; used by FUN_a01abbec, FUN_a01aba08, FUN_a01ab8f0 | verified (fullflash); class names: inference |
| 31 | **The time limit:** the start of charging sets the elapsed count to 0 and the deadline to 0x870 = 2160 checks (A01A6A64–A01A6A70), 3 h. FUN_a01a7048 adds 1 to the elapsed count every check, and 1 to the deadline when a layer-1 flag is set, the supply class is 3 or the state is 10 (paused), so time paused or in limited USB doesn't count. | el71 | Ghidra A01A6A6C, FUN_a01a7048 | from stock code |
| 32 | **The measurements** (FUN_a01ac568): T3 = GetAkku(3, 3); correction = 2·(2930 − T3)/10 below 2930, 5·(T3 − 3130)/10 above 3130, else 0 (factors 2 and 5 from the profile A01D9580 = 1000, 1000, 1000, 3330, 2, 5, 0), added to both readings; H = the battery channel's peak (FUN_a01a7248(0, 2, …)) + correction, taken only above 2800 mV (0xAF0) and the peak then cleared; L = GetAkku(0, 6) + correction, taken only below 6000 mV (0x1770); otherwise the old value stays. "System OK" = a counter Q (FUN_a01a7564) ≥ 80 and T3 ≤ 3330 (60 °C); drop = (100 − Q)·10 mV. | el71 | Ghidra FUN_a01ac568; bytes A01D9580 | from stock code; Q's meaning unknown |
| 33 | **The temperature window** (FUN_a01ab304): Tb = GetAkku(1, 3), which is channel 4's (= channel 3's) converted value less 30 (A01B0DC8 subtracts 0x1E), so the battery is taken 3 K below the board. Battery OK when P+0x30 + h < Tb < P+0x34 − h, h = 50 after a failed check, 0 after a passed one: 2730 < Tb < 3180 (0 to 45 °C, the board 3 to 48 °C), 5 K narrower on both sides after a failure. A battery correction of 5·(2830 − Tb)/10 below 2830 and 5·(Tb − 3130)/10 above 3130 lowers the pulse target (fact 37). The machine is "OK" when battery OK and system OK (FUN_a01a7110). | el71 | Ghidra FUN_a01ab304, A01B0DC8, FUN_a01a7110 | from stock code |
| 34 | **Start** (state 3, A01A69F4): H > P+0x1C (4150) → status 3 (full), state 6; else not OK → status 5, paused (state 10, back to 3); else Tb + 50 ≥ P+0x34 (above 40 °C for the battery) → wait in state 3; else command 0x3D (accept the grant), elapsed 0, deadline 2160, the regulator started (fact 37). | el71 | Ghidra A01A69F4–A01A6AD4 | from stock code |
| 35 | **Charging** (state 5, A01A6AD8): one regulator step, then: elapsed ≥ deadline → stop and slow sampling, and full (status 3) if H > 4150, else status 4 (fault, A01A6BFC); not OK → stop, status 5, paused (state 10, back to 5); the regulator complete (fact 38) → status 3, state 6. State 6 (A01A6B90): stop, command 0x3E (release), state 1. State 1 (A01A6BAC, full): H < P+0x0C (4000) → command 0x3C (request again), status 1, state 2 (waiting for the grant). State 10 (A01A6C4C): when OK again, status 2 and back to the saved state, with no current until the next check. State 0 (A01A69C8): stop, slow sampling. | el71 | Ghidra A01A69C8–A01A6C7C | from stock code |
| 36 | **The overvoltage guard** (FUN_a01a68b0): L > P+0x10 (4250) adds 1 to a count (A8D8411C), anything else clears it; above 10 it is a fault (status 4). It runs only in states 0 and 1 and only while the word at offset 4 of the block at *A01A7018 is set (accessory events; the research says events 0x24/0x25, unverified). | el71 | Ghidra FUN_a01a68b0, A01A69D4–A01A69F0, A01A6BE0–A01A6BF8 | from stock code |
| 37 | **The regulator** (start FUN_a01abbec, each check FUN_a01abab4). Ceiling: when the stepped path applies, min(P+0x3C, the supply's limit, the profile's first word) = min(1000, 450 or 400 or 75 or 700, 1000); otherwise 0xFFFF (code 5, no limit programmed). At the start the request I is the ceiling when L < 3600 (0xE10), else 0. Three paths: **stepped** (FUN_a01aba08) when the board correction, the supply's +0x14 or P+0x60 is non-zero: L < P+0x20 (4100) → I + step, at most the ceiling; L > P+0x24 (4200) → I − step, or 0 when I ≤ 2·step; in between I is kept. **Pulsed** (FUN_a01ab8f0) when a layer-1 flag, the supply's +0x10 and P+0x5C are all set: target = P+0x28 (4200) − the battery correction − the drop, at most 4240; e = L − target; the duty D (start P+0x4C = 100 below 3600 mV, else P+0x54 = 20) is set to 100 for e < −500, raised by 20 for e < −60, lowered by e/3 for e < 10, else by e; clamped to 0–100, and to 95 (P+0x4C − P+0x50) when H ≥ 4100; the current is switched on for 100 ms (21 ticks) of every 10000/D ms. **On/off** otherwise: L < 4100 → I = ceiling, L > 4200 → 0, in between kept. | el71 | Ghidra FUN_a01abbec, FUN_a01abab4, FUN_a01aba08, FUN_a01ab8f0 | from stock code |
| 38 | **Full** (FUN_a01abc8c): the pulsed path when D ≤ P+0x58 (20); the stepped and on/off paths when I = 0; any other path at once. The decision uses the request, not a measured current. | el71 | Ghidra FUN_a01abc8c | from stock code |
| 39 | **The output:** every change of I calls the callback of fact 15 with I, so PM_CHARGE_UC goes high with any request of 75 mA or more and low with 0 (facts 16–17); the pulsed path switches between the ceiling and 0. Stopping (FUN_a01ab8b8) requests 0. | el71 | Ghidra FUN_a01aba08, FUN_a01ab8f0, FUN_a01ab8b8; facts 15–17 | from stock code |
| 40 | **Faults in the accessory layer** (acc_phy_power_pmic_event A04CD6F0, acc_phy_power_on_message A04CD810): event 5 (supply short) posts 0x1B56, which holds back setting CHARGE_CONTROL bit 3 for 0xD8 = 216 ticks (≈1.0 s, message 0x1B5E) and does a set asked for meanwhile after it; event 6 (unexpected charging) only sets a flag; events 4 and 7 (battery overvoltage) are ignored. None of them reaches the charging state machine directly: the stock's own overvoltage handling is the guard of fact 36. | el71 | Ghidra A04CD6F0, A04CD810 (0x1B56, 0x1B5E) | from stock code |
| 41 | **Status values** posted with FUN_a01a7138: 1 when asking for a grant again, 2 when a pause ends, 3 full, 4 fault (timeout without full, the guard), 5 paused (not OK); 0, 6 and 7 from the supply events. Their names (waiting, charging, full, fault, inhibited) come from the research's reading of the indicator code and are not verified. | el71 | Ghidra FUN_a01a694c's states, FUN_a01a6c80 | from stock code; names: inference |

## Facts: the state machine's inputs (follow-up, 2026-12-14)

Ghidra /es89/EL71 (read only), and the stock EL71v45 in the emulator on a copy of the fullflash
(default data cable, RAM read with `emu.py mon NAME xp` 75 s after start; "stock RAM" below).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 42 | **Counter Q** (fact 32) is the AMC's sampling-health count: FUN_a01ad554 keeps A8E09E84 in 0..100, adding 1 per AMC cycle while the AMC state A8E09E8A is 0, 4, 5 or 6 and, in state 3, taking 1 off at a reload interval (A8E09E86); with fewer than 10 samples outside states 2 and 3 a second count (A8E09E85) falls and below 0x52 raises a non-fatal pickoff. It copies both counts to *A8E09EA8, which is A8D84368, the word FUN_a01a7564 returns. Stock RAM: A8D84368 = 0x0064 (Q = 100), AMC state 0x0F. So with the AMC running normally Q = 100, system OK holds (≥ 80), and the drop is 0 mV. | el71 | Ghidra FUN_a01ad554 (A01AD744), FUN_a01a7564; stock RAM | from stock code; verified (emulated) |
| 43 | **The layer-1 flag** (fact 32, M+0x04, and its inverse M+0x24) is FUN_a09846ac: the byte A8EA2F1C equals 0x10. The byte is the state of a Thumb state machine whose handlers (A0A71AE4–A0A71FC0) store 0, 1, 2, 4, 5, 7, 8, 0xC, 0xD, 0xE and 0xF; 0x10 is stored only at A0A71FC0, after a message send in the handler at A0A71FA4. Stock RAM: 0x09 in 16 samples at idle (camped, data cable). So at idle the inverse flag is set and the pulsed path is allowed; what state 0x10 is (a call, a transfer, sleep) is not decoded. | el71 | Ghidra FUN_a09846ac, writes to A8EA2F1C (A0A71AEE … A0A71FC0); stock RAM | from stock code; verified (emulated); meaning of 0x10 unknown |
| 44 | **The path a wall charger takes** (facts 37, 30, 45): class 1 has +0x14 = 0 and P+0x60 = 0, so the stepped path needs the board correction to be non-zero, i.e. the board below 20 °C (2930) or above 40 °C (3130). Between them, with the layer-1 state not 0x10 (idle), the supply's +0x10 = 1 and P+0x5C = 1 select the **pulsed path with ceiling 0xFFFF** (code 5); in layer-1 state 0x10 the on/off path, also with 0xFFFF. Stepped (board outside 20–40 °C): ceiling min(1000, 450, 1000) = 450, step 450, so the request jumps 0 → 450 mA, code 4 (400 mA). | el71 | facts 30, 37, 42, 43 | from stock code |
| 45 | **Supply classification.** The PMIC event (fact 8) reaches the charger controller as message 0x1A77: payload 1 (IRQ_STATUS_1 bit 0) → local state 4, 2 (IRQ_STATUS_2 bit 4) → 5, 0 → 3 (FUN_a061d2d4). FUN_a061d188 reports, when the controller is enabled and ready and its settle timer isn't running: state 4 → 9 (charger), or 12 when +0xF is set; state 5 → 10 with the USB stack's 0x1A74 (normal), 11 with 0x1A75 (limited); anything else 13 (none). +0xF is set from message 0x1A7A, an accessory-mask event with bit 0x10000 (registered with FUN_a04ca96c(0x10000, 0x1A7A)): an identified accessory. FUN_a0541bc4 turns 9, 10, 11, 12, 13 into events 0x1E, 0x22, 0x21, 0x1F, 0x23 for the battery process, whose handler (A01A6D74, table A01A6D88) selects the class with FUN_a01ab49c: 0x1E → 1, 0x1F → 4, 0x20 and 0x22 → 2, 0x21 → 3. The USB stack's commands 0x31/0x32/0x33 become 0x1A73 (off), 0x1A75 (limited), 0x1A74 (normal) (FUN_a0541bc4). So **a plain wall charger is class 1 (450 mA limit, step 450, pulse allowed) from IRQ_STATUS_1 bit 0 alone**: no ADC or GPIO input takes part; class 4 (car kit, 700 mA) needs the accessory identification's mask bit 0x10000. | el71 | Ghidra FUN_a061d2d4 (0x1A77, 0x1A7A), FUN_a061d188, FUN_a0541bc4 (cases 9–13, 0x31–0x33), A01A6D74–A01A6EB8, FUN_a01ab49c | from stock code; "car kit" for mask 0x10000: inference |
| 46 | **At a grant** FUN_a01ab49c also sets the measured-current index A8E09960: 1 for class 2, 0xFFFF for classes 0 and 3, and for classes 1 and 4 it starts a CHARGE_STATUS read (PASIC_ReadChargeStatus with ChargeCurrentStatusCallback, fact 19). Where the index is used was not traced. | el71 | Ghidra FUN_a01ab49c | from stock code; use unknown |
| 47 | **The battery row** (fact 29) is chosen once by FUN_a01ab3b0 from the identification resistance on AKKU_TYP: GetAkku(2, 3) (AMC channel 2, M_7), from row 20 on GetAkku(11, 3); the first row whose midpoint to the next row's resistance is above the reading wins (the last at 29). Stock RAM: 14686 Ω (A8E09938 = 0x395E) → row A01DDB30 (14500 Ω). Since every row has the same words +0x0C..+0x60 (fact 29), **the row changes none of the state machine's thresholds** in EL71v45; only +4 and +8 differ. | el71 | Ghidra FUN_a01ab3b0; stock RAM A8E09938, A8E0993C | from stock code; verified (emulated) |
| 48 | **Code 5 and the bits.** PASIC_SetChargeCurrent A04FB884: codes 1–4 clear bits 0–1 (mask 3) and set bit 7 with the current field 0–3; code 5 clears bit 7 and sets nothing. In charger state 1 bit 4 is added to the clear mask, in state 2 it is added to the set mask, and code 5 is refused in state 2 (no bit 7). Only after the clear and the set both complete (tag 0x21), or when the shadow already holds the result, is resource 0x5C (PM_CHARGE_UC) driven high and the client told event 8; code 0 drives it low at once and reports event 10. So, as far as the stock's use shows: **bits 0–1 the current (75, 150, 300, 400 mA), bit 7 "use the programmed current"** (code 5 = bit 7 clear = no programmed limit), **bit 4 set only for a USB supply** (an input selection or limit for USB), **PM_CHARGE_UC the charge on/off gate**; bit 3 is the accessory supply of facts 10–14 and is never touched here. What the PMIC does with bit 7 clear (its own current) is not known. | el71 | Ghidra PASIC_SetChargeCurrent A04FB884; pasic_i2c_completion A057CDB4 (tag 0x21) | from stock code; register meaning: inference |

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 49 | **Layer-1 state 0x10 is the dedicated-channel state.** A8EA2F1C is the state of the layer-1 baseband control machine (pickoff file "l1bbcs", A0C4998C; dispatcher FUN_a0984552: per state an index at A0C6A904 + 4·state into (event, handler) pairs at A0C6A98C). State 0x10 (index 0xC1, pairs from A0C6AF94) is entered only from state 0x0F on event 0x22, by the handler A0A71FA0 (not marked as code in the Ghidra program; read from its bytes), which stops a DSP loop mode if one is set (dsp_set_loop_mode, A0B1F442), sends a message and stores 0x10. Stock EL71v45 on the emulated Osmocom network (fullflash copies; EL71 calls the S75; A8EA2F1C sampled every 2 s): idle 0x09; 0x10 once around the location update and for about 20 s through dialling, ringing and answering, then 0x09 again. The emulated call reached "answered" but got no speech channel, so a TCH wasn't seen; the samples show 0x10 while the phone holds a dedicated channel (SDCCH, and by the state's events presumably TCH). | el71 | Ghidra FUN_a09846ac, FUN_a0984552, tables A0C6A904/A0C6A98C, bytes A0A71FA0–A0A71FC3; stock run with `tools/gsmnet/stock_check.py --skip sms,gprs --call-seconds 40` | from stock code; verified (emulated); TCH not seen |
| 50 | **The measured-current index** A8E09960 (fact 46) is set by ChargeCurrentStatusCallback A01AB56C (0/200/400/600/800 mA → 0–4, else 0xFFFF) and read only by FUN_a01a6888, which copies it to A8D84138; FUN_a01ab250 turns that back into mA (0→100, 1→200, …, 4→800) for FUN_a01a9e1c, which, with no current (0) and a short-lived voltage condition (FUN_a01ab0f4), posts message 0x14C0 to its subscribers at most every 0xFDE8 ticks. **It doesn't reach the charging state machine.** | el71 | Ghidra ChargeCurrentStatusCallback, FUN_a01a6888, FUN_a01ab250, FUN_a01a9e1c | from stock code |
| 51 | **The guard's flag** (fact 36) is the word at A8F57DA4 (*A01A7018 + 4). The battery process's handler sets it on event 0x24 and clears it on 0x25 (A01A6F60, A01A6F68; table A01A6D88). FUN_a05421f4 posts 0x24 or 0x25 for the charger controller's reports 7 and 8 (FUN_a0541bc4), which come from message 0x1A77 payloads 3 and 4 (FUN_a061d2d4), which the accessory power layer's client callback FUN_a06f026c sends for its states 0 and 4: CHARGE_CONTROL bit 3 set done and cleared done (fact 8). **So the stock's guard runs only while the accessory supply (bit 3) is on**, which (fact 10) happens only without a charger: with a wall charger in, the stock has no overvoltage guard of its own. FW89 runs it in every state (D98). | el71 | Ghidra A01A69D4–A01A69F0, A01A6BE0–A01A6BF8, A01A6D74–A01A6DB8, A01A6F60–A01A6F6C, FUN_a05421f4, FUN_a061d2d4, FUN_a06f026c | from stock code |
| 52 | **"Full" is tested after the step** (2026-12-14, after a hardware report). State 5 calls the regulator step FUN_a01abab4 first (A01A6AD8), then the deadline (A01A6B10–A01A6B18), then "OK" FUN_a01a7110 (A01A6B38), then the full test FUN_a01abc8c (A01A6B68): D ≤ P+0x58. The start (FUN_a01abbec, A01A6A74) sets D = P+0x54 and runs no step; the step comes at the next check. P+0x54 = P+0x58 = 20, so the first step after a start that doesn't raise D (e ≥ −2: −e/3 is 0) ends the charge, and so does any later step that brings D to 20 or below. | el71 | Ghidra A01A6A28–A01A6B88, FUN_a01abc8c, FUN_a01abbec | from stock code |
| 53 | **The pulses don't steer the measurement.** The pulse timer FUN_a01ab61c switches the request through FUN_a01ab5bc, which calls the supply's callback (fact 15) and posts message 0x14C1 to the receiver 0x40D2 (fact 54); nothing else. The level A8E099A0 is read only in FUN_a01ab5bc and written only in FUN_a01abbec; the phase A8E09965 only in FUN_a01ab61c, FUN_a01aba08 and FUN_a01abab4. The measurement (FUN_a01ac568, fact 32) runs from the 5 s check, not from the pulses: L = GetAkku(0, 6) = AMC result entry 6 (map A01D8EF4 is 00..09 for channel 0), H = the peak FUN_a01a7248(0, 2). The AMC cycle samples many times a second ([battery.md](battery.md) fact 31). What entry 6 is: fact 54. | el71 | Ghidra FUN_a01ab61c, FUN_a01ab5bc, xrefs A8E099A0 and A8E09965, FUN_a01ac568, GetAkku A01A75D4, bytes A01D8EF4 | from stock code |
| 54 | **L is the minimum of the AMC cycle's battery samples without the load flag.** Per sample of the cycle (FUN_a01ad380, message 0x1407; sample words: +0 code, +2 channel, +4 flags), FUN_a01ad300(column, code) keeps a minimum in that column and a maximum in the next one (index of the sample, A8E09EC4; value, A8E09EF8). Each sample goes to column 1/2 (map A01D8F6E); with flag 0x8000 clear to column 6/7 (A01D8F78), with it set to column 8/9 (A01D8F7C) and the load flag +0xD0 of the results set. Channel 0's columns are entries 0–9 (map A01D8F6C). So GetAkku(0, 6) is the **lowest no-load battery sample of the last cycle** and (0, 7) the highest; the means (columns 3, 5) are the separate sums of FUN_a01ad224 (A8E09F2C, A8E09F94, counts A8E09FFC; FUN_a01adc80). No step of the cycle reads the pulse's level or phase. **0x40D2 is a process, not a value:** MOPI_PostShortMessage(0x40D2, 0x1410) at the table swap (0x140B, A01AD8E8) and (0x40D2, 0x14C1) on every pulse edge (FUN_a01ab8f0, FUN_a01ab5bc) are two messages to the same receiver; nothing marks samples after a pulse. Since the AMC samples many times a second, the lowest sample is one of the most rested ones, whatever the duty. | el71 | Ghidra FUN_a01ad754 (A01AD8C8–A01AD91C, literals A01AD9A4–A01AD9B8), FUN_a01ad380, FUN_a01ad300, FUN_a01ad224, FUN_a01adcf0, FUN_a01acd60, maps A01D8F6C–A01D8F7C | from stock code; what sets flag 0x8000 (the transmitter's bursts, battery.md fact 37) not traced here |
| 55 | **The pulse timing, and duty 100** (after the hardware report of 2026-12-14 evening). At each step FUN_a01ab8f0 stores, in OS ticks of 4.615 ms: the on time (A8E09998) = P+0x40 (100 ms) × 1000 / 4615 = 21 ticks, and the off time (A8E0999C) = (P+0x40 × P+0x4C / D − P+0x40) ms × 1000 / 4615 = (10000/D − 100) × 1000 / 4615, both truncated; the period word A8E09994 = 10000/D ms. The pulse timer FUN_a01ab61c re-arms with the on time as the first expiry and the off time as the reschedule (A01AB6C8–A01AB6CC: +0x34, +0x38); phase 1 switches the level on and goes to phase 2 (off) only when the off time is non-zero (A01AB69C–A01AB6B0). So **the off period is whole ticks: 1 tick (4.6 ms) at D 91–95, 2 at 90, 32 (147 ms) at 40, 86 (397 ms) at 20, and none from D 96 to 100: the current then stays on** (the level is re-applied every 21 ticks, unchanged, so no callback). The duty's limits are 0 and P+0x4C = 100; 100 is set directly for e < −500 and reached by steps of 20 for e < −60 (A01AB8F0 ff.); with H > P+0x28 (4200) or H ≥ P+0x20 (4100) it is capped at P+0x4C − P+0x50 = 95, which has 1 tick off. At D ≤ 0 the timer is stopped (level 0). Since the AMC's L (fact 54) is not pulse-aware, **at D ≥ 96 the stock's L is taken with the charge current on**. | el71 | Ghidra FUN_a01ab8f0, FUN_a01ab61c (A01AB650–A01AB6CC, the phase byte A8E09965) | from stock code |
| 56 | **H includes the pulses.** H = FUN_a01a7248(0, 2), column 2 of the battery channel, the cycle's maximum of every sample whatever its flags (map A01D8F6E, fact 54). So a reading taken with the charge current on feeds H in the stock: the start's "already full" test (H > 4150), the duty cap at H ≥ 4100, the deadline's full-or-fault and the restart test (H < 4000). L, which steers the duty and the on/off and stepped paths, takes no in-pulse sample except at D ≥ 96, where there is no off period (fact 55). | el71 | Ghidra FUN_a01ac568, FUN_a01ad300, map A01D8F6E | from stock code |
| 57 | **Charger presence while charging** comes only from the PMIC interrupt's status bits (facts 7–9, 45): no ADC channel, no input voltage and no poll take part, and the state machine has no "no voltage" stop. Supply gone (event 0x23, A01A6EC0): class 0 (FUN_a01ab49c(0)), the paused state's deadline count is adjusted (A01A6ECC–A01A6EE0), and the machine goes to state 6 (stop, release) or, with a grant still held, releases and asks again (0x3E, 0x3C, state 2). A charger again (event 0x1E, A01A6E30): status 1, class 1, state 3, a new start (elapsed 0, deadline 2160, fact 34). So a real charger loss restarts the charge in the stock too; a pause (state 10, fact 35) is only for "not OK" (temperature, system OK) and resumes the saved state without restarting it. | el71 | Ghidra A01A6D74–A01A6F5C (table A01A6D88), FUN_a01ab49c | from stock code |
| 58 | **H above the guard while charging.** In state 5 the stock's only use of H is the duty cap (95 when H ≥ 4100 or H > 4200, fact 55), the deadline's full-or-fault and, in the other states, the start's "already full" (> 4150) and the restart (< 4000). The 4250 mV guard (fact 36) compares L, runs only in states 0 and 1 and only with the accessory supply on (fact 51): with a wall charger in, **the stock neither stops nor lowers the duty for an H above 4250 mV**. Its current with code 5 is the PMIC's own, as FW89's (facts 44, 48). So with the same readings the stock would run the same duties as FW89's log of 2026-12-14 (duty 95, H 4500–4593 mV, rested L 4134–4239 mV); whether the stock's AMC sees such peaks on the same hardware is not known (no stock trace with a charger, the emulator has none). The 0.3–0.4 V between H and L that falls within 10 ms of a pulse's end (the log's `low-rest=10`) is mostly a resistive drop (cell, contacts, protection FETs) at the PMIC's code-5 current, not the cell's rest voltage. | el71 | facts 36, 51, 55, 56; Ghidra FUN_a01ab8f0 (the cap), A01A6AD8–A01A6B88; owner's /data/powerd-charge.log | from stock code; the reading of the log: inference |
| 59 | **"Full" at L 4213 mV is the stock's rule.** Replaying the owner's log of 2026-12-14 02:22:21–02:23:11 through facts 37/52/55 gives every logged duty (95, 94, 55, 75, 82, 81, 91, 52, 58, 22, 9) and full at the check with L 4213 (e = 13, duty 22 → 9 ≤ 20). | el71 | `test/host/powerd/test_charge.c` test_duty_95_trace | verified (host replay of the hardware log) |
| 60 | **The silent switch-offs while charging are not explained yet.** In the owner's log (FW89 images of 2026-12-14) every charging session ended without a shutdown line, 2–3 minutes before a fresh start: at up 767 s and 147 s on duty 100 (H 4009, 4030 mV: no high peak) and at up 282 s on duty 95 (H 4584, L 4198). The duty-100 ends rule out a peak-voltage cut as the only cause. Candidates: the pack's protection IC on the in-pulse voltage, a PMIC cut (TURNOFF_REASON bit 0 overvoltage VBATT, [pmic.md](pmic.md) fact 20), the PMIC watchdog (bits 1, 2), a crash. Since this fact FW89 writes the start's TURNOFF_REASON and IRQ status as the first line of each charging session's log (`boot turnoff=0x.. <reason> irq=..`). The SCU's reset status isn't read: no stock use of it is decoded. | el71 | owner's log; [pmic.md](pmic.md) facts 6, 7, 20 | verified (hardware: log); cause open |

**Can FW89 follow the stock exactly?** (2026-12-14, after facts 49–51.) For a wall charger on
the EL71, every input of the state machine is decoded:
- the charger class;
- Q, with an FW89 stand-in;
- the battery row;
- the temperature gate and the corrections;
- layer-1 state 0x10 as a dedicated channel;
- the codes and their register writes;
- the guard's flag.

FW89 follows the stock (D98), except where D98 lists it doesn't:
- "busy" is a call, not every dedicated channel;
- the pulse edges follow powerd's loop;
- the shadow is forgotten at unplug;
- H is the highest 2 s reading;
- while pulsing, L is the lowest of one reading at the end of every off period, just before the
  next pulse (D99), standing in for the AMC's many samples (fact 54); the 2 s readings then give
  H only. From duty 96 there is no off period and the current stays on (fact 55), as in the
  stock, and the 2 s readings give L too. Two hardware runs on 2026-12-14 ended as full at about 4070 and 4030 mV when L came
  from two or three 2 s readings taken in a pulse or soon after one (facts 52–54).

What the PMIC does with code 5 (bit 7 clear) is still not known, and FW89 does exactly what the
stock does there. USB (classes 2 and 3) and the car kit (class 4) need negotiation and
identification that FW89 doesn't have, so they are refused.

## Facts: the E71, S75 and S68 stocks (2026-12-15, T3.5c)

Method. The reference is the EL71v45 program `/es89/EL71` (Ghidra project
/workspace/ghidra-projects/es89/EL71.gpr), read through its running GhidraMCP server with read-only
tools only (`get_function`, `read_bytes`, `decompile_function`, `get_xrefs_to`). No fullflash
was imported into any project, nothing was analysed, renamed, commented or saved. The other
stocks were read as raw bytes of the fullflashes (`EL71v45`, `E71v45`, `S68v52`, `S75v52` from
`fullflashes/clean-fullflashes`, `rSIEMENS_S75_v47_clean.bin` from `fullflashes-untracked`),
placed by 12-byte anchors and compared halfword for halfword; differing halfwords are
relocated literal-pool words and branch offsets. The S75v47 Ghidra project
(/workspace/ghidra-projects/S75v47/S75v47.gpr, program `rSIEMENS_S75_v47_clean.bin`) has no functions defined
at these addresses, so its code was read as an `arm-none-eabi-objdump` disassembly of the raw
bytes, in a copy of the project opened by a separate headless process (`-noanalysis -readOnly`).
Stock traces: the emulator's `siemens-s75` and `siemens-s68` with S75v52 and S68v52.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 61 | **The E71v45's charging is the EL71v45's code**, function for function: PASIC_SetChargeCurrent A04F60DC (219 of 226 halfwords), PASIC_SetChargeEnabled A04F5FF4 (111/116), pasic_i2c_completion A057BE44 (1420/1462), pasic_write_reg A057CB9C (175/186), the set form A057BC74 (177/188), acc_phy_power_on_message A04C7448 (617/642), acc_phy_power_set_usb A04C6D58 (77/82), acc_phy_power_pmic_event A04C7328 (142/144), the charger controller A061B6A4 (944/998), A061B558 (95/98), A053B97C (760/782), the state machine A01A6B08 (394/410), its step A01ADA24 (80/80), A01AD8EC (145/146), A01AD840 (85/86), A01AD728 (138/140), A01ADAC4 (40/40), A01AD13C (83/86), A01AE3A0 (158/166), the check A01A712C (68/76), A01A7204 (79/80), the guard A01A6A6C (38/38), the grant A01AD2D4 (88/88), the row choice A01AD1E8 (64/66), the pulse timer A01AD454 (151/156). Its tables are byte-identical to the EL71's: battery rows A01E7FE0 (30 × 100 bytes), supply records A01E2D54, profile A01E2F48. So facts 15–19, 28–51 hold for the E71 with these addresses. | e71 | raw bytes of E71v45 against `/es89/EL71` | verified (fullflash bytes) |
| 62 | **The S68v52 and S75 (v47, v52) carry the EL71's tables unchanged**: battery rows S68 A03E2A0C, S75v52 A041AB54, S75v47 A041A60C (the same 30 rows, the same words +0x0C..+0x60 in every row); supply records S68 A03BD3AC, S75v52 A03F7864, S75v47 A03F7304 (class 1 6500/450/450/1/0/1, 2 5000/400/100/1/1, 3 5000/75/75/0/1, 4 12000/700/700/1/0); profile S68 A03BD5A0, S75v52 A03F7A58, S75v47 A03F74F8 (1000, 1000, 1000, 3330, 2, 5, 0). | s68, s75 | raw bytes | verified (fullflash bytes) |
| 63 | **The S68's and S75's state machine is the EL71's logic.** S75v47 / S68v52 addresses, equal halfwords of the function's: step A01AB25C / A016D21C (373, 378 of 410), start A01FF670 / A01C47A0 (77, 77 of 80), the step's regulator A01FF538 / A01C4668 (138, 139 of 146), pulsed A01FF37C / A01C44AC (132, 132 of 140), full A01FF710 / A01C4840 (39/40), temperature window A01FEC90 / A01C3DC0 (80/86), measurements A01FFF50 / A01C5080 (150/166), the check A01AB880 / A016D840 (60/76), elapsed count A01AB958 / A016D918 (78, 77 of 80), guard A01AB1C0 / A016D180 (38/38), grant A01FEF50 / A01C4080 (87/88), row choice A01FED3C / A01C3E6C (62/66), the process A01AB590 / A016D550 (405, 410 of 452), its supply handler A01AB684 / A016D644 (297, 300 of 330), "OK" A01ABA20 / A016D9E0 (20/20). The charger controller A02B2590 / A0289BF8 (886, 890 of 998) and A02B2444 / A0289AAC (92/98), and the accessory controller A022C49C / A01F46B0 (726, 755 of 782) likewise. The stepped path A01FF48C / A01C45C4 (33 of 86) differs in layout and was not decoded; its thresholds come from the tables of fact 62. | s75, s68 | raw bytes against `/es89/EL71` | verified (fullflash bytes); the unequal parts: inference from the tables |
| 64 | **The S75's request-to-code mapping is the EL71's** (fact 15): in acc_phy_power_on_message (S75v47 A01C9718), at A01C9A50–A01C9AB0: 500 and more → 5, 400–499 → 4, 300–399 → 3, 150–299 → 2, 75–149 → 1, below 75 → 0; `PASIC_SetChargeCurrent(1, 1, code, owner)` unless the owner field is 0xFFFF; it reports 0, 75, 150, 300, 400 mA for codes 0–4 (A01C9ADC–A01C9B08). The same code in S68v52 A018A23C (91/96), the EL71 A04CDB50 (91/96), the E71 A04C7788 (91/96). | s75, s68 | S75v47 disassembly; raw bytes | from stock code |
| 65 | **The S75's PASIC_SetChargeCurrent (S75v47 A01F2E14; S75v52 A01F2F1C; S68v52 A01B57C8, 216 of 222 halfwords equal to the S75's)** does what fact 16 and 48 describe: the owner must match the block's word +4 (A01F2E20, pickoff 108 otherwise); value = the shadow byte of CHARGE_CONTROL (A01F2E80), bit 5 (0x20) set unless the request is 1 (A01F2E90), bit 2 (0x04) cleared for source 1, set otherwise (A01F2E98); the code selects (table A01F2EB8): 0 → resource 0x59 and the client's event 10 (A01F2ED0–A01F2F00: PM_CHARGE_UC low), 1 → (v & ~3) \| 0x80, 2 → \| 0x81, 3 → \| 0x82, 4 → \| 0x83, 5 → v & ~0x80 (A01F2F04–A01F2F30); then the charger state (A01F2E34): 1 → bit 4 cleared, 2 → bit 4 set and bit 7 required (else false), any other → false (A01F2F34–A01F2F54). The value equal to the shadow → event 8 (A01F2F60–A01F2F8C); otherwise the shadow is stored and the register written with completion tag 0x21 (A01F2F98–A01F2FB4). | s75, s68 | S75v47 disassembly | from stock code |
| 66 | **The S75's and S68's write is one plain write of the whole value**: the call at A01F2F9C–A01F2FB4 is `(mode 0, register 0x10, &shadow[0x10], 1, tag 0x21)` to the transfer routine A0262060 (S68v52 A022CBC0, 207/224), which has no refusal for a plain write of 0x10: its only register check is SUPPLY_MODE (10) in modes 0 and 1 (A0262084–A02620AC). The EL71's routine A057D920 refuses a plain write of CHARGE_CONTROL with pickoff 0xC (fact 2), so the EL71 clears, then sets. On the bus the S75 and S68 write `[0x10, value]` once; the EL71 and E71 a read and two writes per code. The stock's shadow starts at 0 (its start-up image writes 0x10 = 00, [pmic.md](pmic.md) fact 36), so the value has only bits 0, 1, 4 and 7. No stock trace with a charger exists to confirm the bytes. | s75, s68 | S75v47 disassembly A01F2E14, A0262060 | from stock code; bus bytes: inference |
| 67 | *(Superseded by fact 68 for everything but the bus trace.)* Until 2026-12-15 evening not decoded for the S75 and S68: acc_phy_power_pmic_event (S75v47 A01C95F8, 97 of 144 halfwords equal to the EL71's A04CD6F0) and the message layout of acc_phy_power_on_message (A01C9718, 585/636); the stepped path (fact 63) had been read as 33 of 86, which was a misaligned comparison. | s75, s68 | raw bytes | open (then) |
| 68 | **The S75's and S68's PMIC event → accessory state → charger class path and stepped path are the EL71's logic** (read 2026-12-15 evening from the S75v47 disassembly and the analysed Ghidra project `S75v47`, and the S68v52 bytes). **The status read's completion** (fact 7; S75v47 A0261998, S68v52 A022C4F8; EL71 A057D258, 104 of 108 halfwords equal) posts the EL71's event numbers: 3 for (a), 1 for IRQ_STATUS_1 bit 0, 2 for IRQ_STATUS_2 bit 4, 4 for bit 3, 5 for bit 1 and 6 for bit 2, each of the last two followed by `PASIC_SetChargeEnabled(0, owner)` (A01F2D40). **acc_phy_power_pmic_event** (S75v47 A01C95F8, S68v52 A0189DE8; EL71 A04CD6F0): the same block (+0x1C state, +0x1E and +0x20 counters, +0x22 flag, +0x23.. history) and the same branch table (A01C9640, A0189E2C): event 1 → state 7, 2 → 8, 3 → 6, 5 → state 5 and the +0x20 counter, 9 → 3, 10 → 4 unless +0x22 is set, 6 → +0x22 only. **Only the message ids differ:** the S75 and S68 post small ids (`MOPI_PostShortMessage(0x3F00, id)`, A01C96E4), event 1 → 7, 2 → 8, 3 → 6, 5 → 5, 9 → 3, 10 → 4, where the EL71 posts 7000, 7001, 6999, 6998, 6995, 6996 (each the S75's id + 6993). **acc_phy_power_on_message** (A01C9718, A0189F08; table A01C9780, A0189F68, ids 0–13): 0 takes the PMIC's charger resource (`PASIC_ControlResource(1, pmic_event, 0, 0xFFFF)`, A01F4898) and asks code 0; 1 releases it; 3 → state 0 unless 5 or 6 (A01C9908); 4 → 4 unless 5 or 6 (A01C98F8); 5 → the timed retry of fact 8: flag +0x29 set, timer 13 of 0xD8 ticks, state 2 unless 5 or 6 (A01C9918); 6 → 3 unless 0 (A01C98D4); 7 → 5 (A01C98E0); 8 → 6 (A01C98EC); 9 the current request with the mapping of fact 64 (A01C9A50–A01C9AB0) and the report 0, 75, 150, 300, 400 mA; 10 `PASIC_SetChargeEnabled(0, owner)` (A01C993C); 12 charge enable unless +0x2A (A01C99A8; 13 the same code). So fact 8 holds event for event: event 1 (state 5) → charger, event 2 (state 6) → USB charger, event 3 (state 3) → none, event 5 → state 2 with the retry, event 9 → 0, event 10 → 4. **The client callback** (S75v47 A032B340, S68v52 A0313FE0; EL71 A06F026C → `acc_phy_power_client_event`; table A032B384): accessory state 0 → 3, 3 → 0, 4 → 4, 5 → 1, 6 → 2, 1 and 2 ignored, posted as 1 byte of message 0x1A77. **The charger controller** (`acc_charger_on_message`, A02B2590; EL71 A061D2D4): message 0x1A77 payload 0 → local state 3, 1 → 4, 2 → 5, 3 → 7, 4 → 8, through `acc_charger_set_state` (A02B2508; EL71 A061D24C), which swaps 3 and 6 when +0x18 is set; `acc_charger_report` (A02B2444; EL71 A061D188): state 4 → 9, or 12 when +0xF is set; state 5 → 10 with 0x1A74, 11 with 0x1A75 (A02B2484–A02B24A4); anything else 13; the controller registers the accessory masks 0x40 → 0x1A79 and 0x10000 → 0x1A7A as on the EL71 (case 0x1A76, A01C67D8). The accessory controller A022C49C (270 of 286 halfwords the EL71's A0541BC4) and the battery process's supply handler A01AB684 (297 of 330; the class choice A01FEF50, 26 of 26) carry the rest of fact 45. **The stepped path** `charge_regulator_stepped` (S75v47 A01FF494, S68v52 A01C45D4; EL71 A01ABA08) is instruction for instruction the EL71's: L < P+0x20 (4100) → I + the supply's step, at most the ceiling; L > P+0x24 (4200) → I − step, or 0 when I ≤ 2·step; then the tail call to the after-step code (A01FF78C, EL71 A01ABDA4). Fact 63's "33 of 86" for it was a comparison that started 8 bytes early. So FW89's EL71 implementation is the stock's on the S75 and S68 too: no code change. Not seen: the bytes on the bus with a charger (the emulator's desktop charger sets no PMIC status bit, [../emu-gaps/2026-12-14-charging-supervision.md](../emu-gaps/2026-12-14-charging-supervision.md)). | s75, s68 | Ghidra `/workspace/ghidra-projects/S75v47` (analysed 2026-12-15) A01C95F8, A01C9718, A02B2444, A02B2508, A02B2590, A032B340, A01FF494; `tools/re/dis.sh` on S75v47 A0261998–A0261C08 and S68v52 A0189DE8, A0189F08, A0313FE0, A022C4F8; `tools/re/locate.py` against `/es89/EL71` | verified (stock code) |

## Corrections (2026-12-14)

Facts 15, 20 and 22 said that only the USB stack sets a charge current and that nothing in the
stock switches charging by voltage, temperature or time. The review of the EL71 research
([../research/el71-research-review.md](../research/el71-research-review.md) items 1, 2, 7) found
the indirect call chain of fact 15, and facts 28–41 were then read in Ghidra. D34's and D97's
statements that the stock has no charging algorithm and programs no current with a wall charger
rest on the old facts; D98 records what changes.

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
4. **The charge request** (`power_charge_request(mA, &code)`, D98): powerd's state machine
   ([../powerd.md](../powerd.md), "Charging supervision") asks for a current in mA, and
   `power_charge_code()` maps it as fact 15 does.
   - **0:** PM_CHARGE_UC low, nothing written (fact 17).
   - **Any other request,** only for a wall charger (state 1) and only where
     `power_charge_supported()` holds (`charging.enabled`: every phone; not in a RAM boot): the CHARGE_CONTROL bits
     of fact 48 (`power_charge_bits()`). A code different from the last one written is written in
     the phone's stock's form: on the EL71 and E71 through `hal_pmic_charge_current()`, the
     clear, then the set, each a read-modify-write; on the S75 and S68 through
     `hal_pmic_charge_write()`, the new value computed from FW89's shadow of the register,
     written once (fact 66). Which form, and whether the phone charges at all, is the board
     overlay's (`[charging]` in `boards/<b>.toml`: `charge_control_write`, `enabled`). The result is read back and logged as
     `charger: code N CHARGE_CONTROL 0xNN`. Then PM_CHARGE_UC goes high
     (`hal_pmic_charge_uc_high()`).
   - **Refused:** USB and a failed write give PM_CHARGE_UC low and an error.
5. **Never:** setting bit 3 (facts 10–14) or CHARGE_CONTROL bits 2 and 5. `hal/pmic` refuses a
   plain write of 0x10, any bit operation on 0x24 there (fact 2), and any bit other than 0, 1, 4
   and 7 in `hal_pmic_charge_current()`. The charge-only mode, the battery checks of fact 25 and
   the state machine of facts 28–51 belong to powerd.

Host tests: `test/host/powerd/test_charge.c`: the state machine (three paths, pulse timing,
start, full, restart, window, faults) and facts 15 and 48;
`test/host/platform/test_charger.c`: every rule of fact 7 and the start reason, and
`hal/pmic` with the charger code on simulated PMIC registers (start-up writes, plug events,
faults, the refused writes, overtemperature).
Emulator: `test/emu/power_test.py` checks the start-up writes on both phones (fact 5 masks,
bit 3 cleared by a READ and a WRITE of 0x10 that keeps the other bits, PM_CHARGE_UC 0x500, no
other write of 0x10). The charger itself can't be exercised there (D13,
[../emu-gaps/2026-12-14-charging-supervision.md](../emu-gaps/2026-12-14-charging-supervision.md));
`test/emu/charge_test.py` fakes the supply (passed on to platform/power), the temperature and
the PMIC's events. It compares the CHARGE_CONTROL writes and GPIO 44 in the emulator's traces
with the stock's documented ones, since the stock can't be traced with a charger. The cases are
pulsed (code 5: bits 7 and 4 clear, GPIO 44 pulsing) and stepped (code 4: 0x93 and 0x83, GPIO 44
steady), plus a pause, a fault and USB, on the EL71 with two writes a code (the clear and the
set) and on the S75 and S68 with one (the value). `test/host/platform/test_charger.c` holds both
images to the same per-phone forms.

## Open questions

Closed on 2026-12-14: whether the stock runs a charging algorithm, its thresholds, timer,
temperature window and overvoltage handling (facts 28–41), and what PM_CHARGE_UC does in the
stock's software (fact 39).

Follow-up of 2026-12-14, per input of the state machine (decoded / partly / unknown):

| Input | Status | What would settle it |
|---|---|---|
| Counter Q (fact 42) | decoded: 100 with the AMC running | – |
| Layer-1 flag (facts 43, 49) | decoded: 0x10 is a dedicated channel (location update, call set-up, call) | – (a TCH was not seen: the emulated call got no speech channel) |
| Charger class (fact 45) | decoded: wall charger = class 1 from IRQ_STATUS_1 bit 0 | – (a stock trace with a charger needs the emulator, [../emu-gaps/2026-12-14-charging-supervision.md](../emu-gaps/2026-12-14-charging-supervision.md)) |
| Battery row (fact 47) | decoded: by AKKU_TYP, thresholds the same in every row | – |
| Current codes and bits (facts 16, 48) | partly: the stock's use decoded; the PMIC's response to code 5 (bit 7 clear) and bit 4 unknown | datasheet, or a bench measurement |
| "Unexpected charging", IRQ_STATUS_2 bit 2 (facts 7, 40) | partly: the stock clears bit 3 and sets a flag that suppresses the next "bit 3 cleared" event; whether the PMIC raises it during a normal charge is unknown | hardware log of IRQ_STATUS during a charge, or the datasheet |
| Measured-current index (facts 46, 50) | decoded: a "no current" notification only, not the state machine | – |
| The guard's accessory flag (facts 36, 51) | decoded: the accessory supply (bit 3) on | – |
| L during pulses: AMC entry 6 (facts 53, 54) | decoded: the cycle's lowest no-load sample, nothing pulse-aware; FW89's stand-in is D99 | – (the AMC cycle's length with a charger in, and so how old L can be, not traced) |

Open. None of these blocks charging (D98: exact stock parity instead of measurements; no current
meter is available):

- What charges with PM_CHARGE_UC low: the owner's EL71 charged under FW89 (D97) with it low and
  no current programmed. This is the PMIC's own behaviour, and FW89 now drives the pin as the
  stock does.
- The current with code 5 (bit 7 clear), the stock's normal wall-charger path (fact 44).
- What bit 3 of CHARGE_CONTROL really switches (fact 14) and what bit 4 does for USB (fact 48).
- The PMIC's own limits, termination and thermal behaviour (fact 22): a D1094ED datasheet, or
  measurement. The research's §11.1.2.6 trickle numbers are unverified.
- How well the board NTC (beside the VCXO) follows the battery's temperature: the stock takes the
  battery as 3 K below the board (fact 33); a thermocouple on the cell while charging.
- Whether IRQ_STATUS bits are levels or latched events (fact 9).
- Whether the stock behaves differently with a real charger or a USB host (no trace exists: the
  emulator has neither, [../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md)).
- Fact 27's flags, and source 1 of fact 23.
- For the S75 and S68 (2026-12-15): a stock trace with a charger, to see the one write of fact 66
  on the bus (fact 68 closed fact 67's two paths from the code: they are the EL71's);
  a first charge on hardware (D98: attended).
