# S66 and S65 charging

The SGOLD stocks' charging, function by function against the EL71's ([charging.md](charging.md)
facts 1–75), and FW89's hardware side of it. FW89's charging states and thresholds are in
[../powerd.md](../powerd.md#charging-supervision). Addresses are S66v34's (the same as the Cingular
image in Ghidra at every address cited); the S65's are S65v58's where given. Sources: Ghidra
headless (`tools/re/ghidra_facts.sh`) on /workspace/ghidra-projects/S66 and S65, raw disassembly of
the dumps, the extractor `tools/re/stock_charging.py` over every SGOLD dump, and a stock trace in
the emulator with its charger (below). No code is transcribed and no table is committed.

## Summary

The S66's battery process is the EL71's: the same states, the same 5 s check, the same
measurements, temperature window, time limit and overvoltage guard, the same battery row values.
Three things differ: the regulator (its start and its pulsed and on/off paths), the pulse length
(a row value, 100 ms on the S66 and 102 ms on every other SGOLD stock), and how a pause ends (it
ends the charge). The PMIC side is the S75's single-write form, and the PMB8875 has PM_INT on its
own VIC line and edge bits. Every SGOLD stock checked (S66, S65, SL65, C65, CX65, M65, SK65, CX70,
C72, C75, CF75, CX75, M75, ME75) has the same data apart from the pulse length (`R65_CHARGE` in
`tools/boardgen/r65_stock.py`, checked with `tools/re/stock_charging.py --check`).

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **PMIC interrupt set-up** (A1006854–A10068AC): VIC line 53 registered, SCU_EXTI_EDGE \|= 0x400 (PM_INT rising, bits 10–11), SCU_PM_INT_SRC \|= CLRR then SRE. The PMB8876 (EL71) has PM_INT on line 56 with its edge in bits 16–17; FW89's copy of the bsp header gives the PMB8876's values for the PMB8875 too. The handler (A10092B0) writes SRC 0x7000. S65: the same writes from A1257C78. | s66, s65 | disassembly; trace 0.1528 s | verified (emulated) |
| 2 | **Masks and the start read:** IRQ_MASK_1 = 0x0A, IRQ_MASK_2 = 0x40 (0.1537 s), then IRQ_STATUS_1/2 read; as the EL71 (fact 5). The status evaluation FUN_a10be218 applies the EL71's rules (fact 7 a–g). | s66, s65 | Ghidra FUN_a10be218; trace | from stock code; verified (emulated) |
| 3 | **CHARGE_CONTROL (0x10) is one plain write of the shadow** (PASIC_SetChargeCurrent A1007998, S65 A1258E60): the shadow with bit 5 from the first argument and bit 2 from the second, then code 1–3: bits 0–1 cleared, 0x80 + code − 1 set; code 4: 0x83 set; code 5: bit 7 cleared; charger state 1 clears bit 4, state 2 sets it and needs bit 7. Equal to the shadow: no write. Then resource 0x3D (PM_CHARGE_UC, helper A100A2DC) high; code 0: resource 0x3D low, no write. PASIC_SetChargeEnabled (A10078FC) writes the shadow with bit 3. | s66, s65 | disassembly A1007998–A1007B14 | from stock code |
| 4 | **The bytes with a charger:** at start the stock writes 0x20, 0x28, 0x20 (accessory detection, bit 3; no read first). Plugged in, code 5 is written once as **0x00** (62.91 s); no other CHARGE_CONTROL write for the whole charge, the pause, full and the fault, none at unplug. | s66 (s65: 0x00 at 47.38 s) | trace | verified (emulated) |
| 5 | **PM_CHARGE_UC is GPIO 44** (T_OUT1; the S66 bsp file doesn't name it, the SK65's does): read 0xC100, written 0x0500 (output low) at 0.1534 s by A100A058; high from A1007AB8, low from A1007A28. | s66 | trace | verified (emulated) |
| 6 | **The charger subsystem** starts in FUN_a11c1c64 only for modes 3 and 0x12 (called from the mode manager FUN_a11290e0, 1 enter, 2 leave; FUN_a11c1d0c stops it). The battery process's handler A11C1F94: supply events 0x1A (class 1), 0x1B (class 3), 0x1C (class 2), 0x1D (gone, state 6); message 3, the check, restarts its timer with 0x43B = 1083 ticks (5 s) while charging and measures (A0C5B318, fact 7), checks the temperature (A10BCB28; reset A0C5B43C), runs the guard (fact 10), in state 5 the regulator's step (A0AA6AB4), then the state's step (A11C1D78). | s66 | Ghidra | from stock code |
| 7 | **The measurements** (A0C5B318) are the EL71's (fact 32): H = GetAkku(0, 2) + correction, L = GetAkku(0, 6) + correction (GetAkku A12E4810, its map A122E3CB), the correction 2·(2930 − T3)/10 below 2930 and 5·(T3 − 3130)/10 above 3130; system OK when Q ≥ 80 and T3 ≤ 3330. The AMC rate A0C5B29C(1) asks 500 ms, (0) 30000 ms. Tb (A11E788C) = channel 4's converted value − 30. | s66 | Ghidra, disassembly A11E788C | from stock code |
| 8 | **The board temperature:** EELITE block 67 version 0 (20 bytes, the battery's words at +0..+6, [sgold-s66-power.md](sgold-s66-power.md)) holds gain and offset at +8/+10 for the battery temperature (converter A16021B0, table A0B8C41C), +12/+14 for channels 3 and 4 (A1602160, A1602200, NTC table **A0B8C340**; S65 A13130D4) and +16/+18 for channel 2 (A0985A80, no table). The value is (s16)(gain · code / 1000) − offset, searched in the table by A1602044, the EL71's search (battery.md fact 33). The table has equal neighbours (a plateau), so the EL71's strictly-falling shape test doesn't apply; its SHA-256 is d253d6c8…3939 in every SGOLD stock. | s66, s65 | Ghidra | from stock code |
| 9 | **The ADC conversions** (A105B010–A105B038): BUFSIZE 7, ENTRIG, ADCON and one input each; channel table A15A7258: 0x2 (M_1, battery), 0x4018 ×3 (channel 3), 0x4008, and the same with INV (0x42, 0x4058 ×3, 0x4048). In the trace at the emulator's 25 °C: channel 3 0x95D, inverted 0x6A3, and the stock's T3 = 2978, Tb = 2948. | s66 | disassembly; trace 0.63 s, 58 s | verified (emulated) |
| 10 | **The overvoltage guard** (A11C222C–A11C2260): in state 1 only, L > row+0x0C (4250) counts, anything else clears; the 11th → state 7 (fault). | s66 | Ghidra; trace (count 0x0B, then state 7) | verified (emulated) |
| 11 | **The state step** (A11C1D78): state 1 (full): H < 4000 → state 2 (ask again). State 3 (start): H > 4150 → full; OK and Tb + 50 ≥ 3180 → wait; OK → start, elapsed 0, deadline 2160 (3 h); not OK → state 9. State 5 (charging): elapsed ≥ deadline → stop (full if H > 4150, else fault); not OK → stop, state 9; the regulator complete (A0AA6C78) → full. **State 9 → 6 → 1**: a pause ends the charge, which starts again only through state 1's restart (H < 4000) — the EL71 resumes in state 10 instead. | s66 | Ghidra; trace (50 °C: state 9; 25 °C: 9 → 6 → 1 → 2 → 5 within 15 s, H below 4000) | from stock code; verified (emulated) |
| 12 | **The battery rows** (two identical rows of 0x60 bytes; the trace's charge used A0CB8D6C, the second; S65 A1225B6C) carry the EL71's values in a row 4 bytes shorter at the front: +0x08 4000 (restart), +0x0C 4250 (guard), +0x14 4050, +0x18 4150 (full), +0x1C 3950 (on), +0x20 and +0x24 4200 (L limit), +0x28 4280 (H limit), +0x2C 2730 and +0x30 3180 (the window), +0x38 1000 (ceiling), +0x48 100 (duty base), +0x4C 5 (duty step), +0x50 20 (start duty), +0x54 20 (full duty), +0x5C 0. **+0x3C, the pulse, is 100 ms on the S66 and 102 ms on every other SGOLD stock, the S65 included.** The supply record of class 1 (A0A63C14): 1, 6500, 450, 450, pulse allowed, not stepped. | all SGOLD | `tools/re/stock_charging.py` over every dump | from stock data |
| 13 | **The regulator's start** (A0AA6BAC): duty = 20 (row+0x50); the ceiling 0xFFFF (code 5) unless stepped, then min(1000, 450, 1000). If H < 4200 (row+0x24): request = ceiling and duty = 50, else request 0. Then one step at once. (With H ≤ 4150 required to start, H is always below 4200: duty 50.) The EL71 starts the request at L < 3600 and the duty at 20. | s66 | Ghidra A0AA6BAC; trace (first period duty 55) | from stock code; verified (emulated) |
| 14 | **The step** (A0AA6AB4): temperature flag 0 → stop. The pulsed path (A0AA69BC) when the correction is 0, the supply isn't stepped and the row's +0x5C is 0, if the pulse is allowed and no call is busy; else on/off (A0AA6D14); else stepped (A0AA6DC8). **Pulsed:** L > 4200 or H > 4280 → duty − 5 (not below 0); else + 5 if L < 4000, + 1 otherwise, up to 100; L < 3950 lifts the 95 cap, L > 4200 sets it again. **On/off:** request = ceiling when L < 3950 − (2980 − T3 below 2980), 0 when L > 4200. **Stepped:** + 450 up to the ceiling when L < 3950, − 450 (0 at or below 900) when L > 4200. | s66 | Ghidra; trace (duty 55, 60 … 100 at 5 s; at L 4176 +1 a check; at L 4321 −5 a check) | from stock code; verified (emulated) |
| 15 | **The output** (A0AA68D4, tick A0AA6CC8): on for row+0x3C · 1000 / 4615 ticks (21 at 100 ms), the period (row+0x3C · 100 / duty) ms in ticks, off = period − on; no pulses (the line high) when the period isn't longer than on. The pulses start in the off phase. | s66 | Ghidra; trace (on 96.9 ms = 21 ticks; off 18, 14, 12, 9, 7, 6, 4, 3, 1 ticks; high from duty 100) | from stock code; verified (emulated) |
| 16 | **Full** (A0AA6C78): the pulsed path at duty ≤ 20, the others at request 0. In the trace the duty fell 5 a check to 25 and the next check went to state 1 with GPIO 44 low and no register write. | s66 | Ghidra; trace 438 s | verified (emulated) |
| 17 | **Unplugged** in state 7 the stock stayed in state 7 for 40 s with no supply-gone event reaching the battery process; whether that is the stock or the emulator's accessory side is open. | s66 | trace 528.8 s | observed (emulated) |

## The trace

pmb887x-emu 2f6ddc8e, device `siemens-s66`, the S66v34 dump; the charger toggled with
`qom-set /machine/peripheral/PMIC charger true`, the battery voltage with
`/machine/peripheral/BATTERY voltage` (mV), the board temperature with
`/machine/peripheral/VCXO_TEMP temperature` (°C). The emulator's battery doesn't follow the
current: the full and fault cases set the voltage by hand. No USB, PMIC fault bits or real
current. A short S65v58 run showed the same set-up and the 0x00 write; its pulses measured about
101 ms on.

## CX70

CX70v56 (the lg3 dump) against S66v34. `stock_charging.py --check` and
`stock_battery.py --check` pass on it. Compared by instruction, with branch and literal addresses
masked:

| Routine | S66 | CX70 | Result |
|---|---|---|---|
| PASIC_SetChargeCurrent, resource 0x3D included | A1007998 | A1164B08 | identical |
| PASIC_SetChargeEnabled | A10078FC | A1164A6C | identical |
| PM_INT set-up (line 53, edge 0x400, SRC 0x4000 then 0x1000) | A1006854 | A11639C4 | same writes, other stack slots |
| ADC conversion | A105B010 | A1210CD0 | identical |
| Temperature converters | A1602160 | A11B4168, A11B4208 | identical |
| Overvoltage guard | A11C222C | A114F980 | identical |
| Pulsed regulator | A0AA69BC | A118032C | other compilation; the extractor finds the same form |

Stock trace (pmb887x-emu 631b8405c5, `siemens-cx70`, virtual SIM, charger set at 57.97 s): GPIO 44
read 0xC100 and written 0x0500 at 0.1576 s; IRQ_STATUS_1 = 01 at 57.967 s; CHARGE_CONTROL = 0x00
once at 58.4538 s; GPIO 44 then pulses 101.5 ms high (22 ticks, fact 12's 102 ms). The CX70 has the
S65's PMIC (D1094DA) and answers FC in the emulator. `sgold_charge.py --phone cx70` passes: 2981 dK
at 25 C, 22-tick pulses, the pause at 50 C, full, the guard and unplug. A physical CX70 has run FW89
with its battery readings plausible, but never with a wall charger.

## Power on the data connector

A supply on the PMIC's USB bit (IRQ_STATUS_2 = 10) is refused ("unsupported"), as on SGOLD2 (D98).
What is known about it:

- The CX70v56 stock in an emulator changed to raise that bit wrote CHARGE_CONTROL = 93
  (400 mA, bit 4) once and held GPIO 44 high without pulses: supply class 2 of fact 12's table. That
  is the stock's code on a made-up signal, not a phone.
- A real CX70 with a third-party DCA-510 type cable, which its stock doesn't recognise as an
  accessory, raised the bit (`charger: usb`), and a test build of FW89 charged from it at 400 mA to
  4.2 V. Whether the stock charges from that cable isn't known.
- A computer's port owes an unconfigured device 100 mA, so 400 mA is a guess about the other end.

## FW89

- **PMIC** (`hal/src/pmic/sgold_pmic.c`): `hal/pmic.h`'s charger calls over the S66's polled
  transfer (`hal_sgold_pmic_charger()` in `sgold_light.c`, allowed: reads of 0x00–0x04 and 0x10;
  writes of the two masks and of 0x10 with bits 0, 1, 2, 4, 5, 7, never bit 3). Bit 3 cleared at
  start by reading 0x10 and writing it back without bit 3 when set. Single-write form
  (`charge_single_write`): code 5 writes 0x00, code 4 0x83, as fact 3. PM_INT on line 53, edge
  0x400 (`pmic_charger.c`), PM_CHARGE_UC on GPIO 44 (`FW89_GPIO_PM_CHARGE_UC`).
- **ADC** (`sgold_adc.c`): the battery as before; channel 3 as 0x4018 and 0x4058, BUFSIZE 7; the
  charging tick's interrupt converts M_1 (`hal_adc_measure_irq`); a thread's conversion runs with
  interrupts off.
- **Temperature** (`sgold_battery.c`, `temperature.c`): block 67 v0 +12/+14 and the stock's table,
  which `tools/sgold/ntc.py` embeds from `FW89_FULLFLASH_S66` at build time (FW89's image
  overwrites A0B8C340) after checking its SHA-256. FW89 reads 2978 dK from fact 9's codes with
  S66v34's calibration, the stock's T3. Without the table or the calibration there is no
  temperature and FW89 doesn't charge.
- **Supervision** (`services/powerd/src/sgold_charge.c`): charge.c's machine in the S66 form
  (`charge_init_form(CHARGE_FORM_S66, pulse_ms)`, facts 11, 13–16), powerd.c's AMC sampler on the
  charging tick, a check every 5 s. The board's `charge_pulse_ms` (fact 12) comes from
  `R65_CHARGE`. Enabled on the S66, S65 and CX70 only (`R65_CHARGE_ENABLED`, D120).
- **Deviations:** the guard runs in every state (D98); a pause waits in WAIT for H < 4000 instead of
  going through states 6, 1 and 2 (the same restart condition); the pulses start in the on phase;
  the AMC cycle uses the EL71's ring slots (the S66's ADC schedule isn't decoded); USB is refused.
