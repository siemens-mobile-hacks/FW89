# SGOLD charging

The SGOLD stocks' charging, function by function against the EL71's ([charging.md](charging.md)
facts 1–75), and FW89's hardware side of it. FW89's charging states and thresholds are in
[../powerd.md](../powerd.md#charging-supervision). Addresses are S66v34's (the same as the Cingular
image in Ghidra at every address cited); the S65's are S65v58's where given, the SL65's SL65v53's.
Sources: Ghidra headless (`tools/re/ghidra_facts.sh`) on /workspace/ghidra-projects/S66, S65 and
SL65, raw disassembly of the dumps, the extractor `tools/re/stock_charging.py` over every SGOLD
dump, the stocks' own code executed by `tools/re/charge_compare.py`, and stock traces in the
emulator with its charger (below). No code is transcribed and no table is committed.

## Summary

The S66's battery process is the EL71's: the same states, the same 5 s check, the same
measurements, temperature window, time limit and overvoltage guard, the same battery row values.
Four things differ: the regulator (its start and its pulsed and on/off paths), the pulse length
(a row value), how a pause ends (it ends the charge), and on six phones the time limit (4 hours, fact 11; FW89
keeps to 3). The regulator has two forms, which differ in when the duty may pass 95 and in the low phase between two pulses (facts 14, 15): the S66's with
100 ms pulses, in S66v34 and the C6V, and the S65's with 102 ms, in the newest firmware read of
every other SGOLD phone. The form goes with the firmware's age, not with the phone: SL65 v12,
CX70 v25, C65 v12 and S65 v12 have the S66's, one S66 has the S65's (see
[The phones](#the-phones)). The PMIC side is the S75's single-write form, and the PMB8875 has PM_INT on its
own VIC line and edge bits. All 16 SGOLD stocks have the same data apart from the pulse length and
the regulator's form (`R65_CHARGE` in `tools/boardgen/r65_stock.py`, checked with
`tools/re/stock_charging.py --check`). Which phones FW89 charges, and what that rests on, is in
[The phones](#the-phones).

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **PMIC interrupt set-up** (A1006854–A10068AC): VIC line 53 registered, SCU_EXTI_EDGE \|= 0x400 (PM_INT rising, bits 10–11), SCU_PM_INT_SRC \|= CLRR then SRE. The PMB8876 (EL71) has PM_INT on line 56 with its edge in bits 16–17; the bsp's PMB8875 header, which FW89 builds with, has 53 and 0x400. The handler (A10092B0) writes SRC 0x7000. S65: the same writes from A1257C78. | s66, s65 | disassembly; trace 0.1528 s | verified (emulated) |
| 2 | **Masks and the start read:** IRQ_MASK_1 = 0x0A, IRQ_MASK_2 = 0x40 (0.1537 s), then IRQ_STATUS_1/2 read; as the EL71 (fact 5). **This first read is not checked for faults:** `pasic_init` (SL65v53 A123DFDC) asks for it with completion tag 2, which looks at IRQ_STATUS_1 bits 0 and 1 only and sets three flags (the EL71's fact 27). The evaluation by the EL71's rules (fact 7 a–g), with overtemperature as a fatal exit, comes with tag 1: when the accessory layer takes the charger (`PASIC_ControlResource`, SL65 A1240404) and at each interrupt (`PASIC_ReadIrqStatus`, SL65 A12407B8). FW89: `pmic_init()` does the first read, the charger's start the second. A real SL65 had 0x04, overtemperature, in the first. | s66, s65, sl65 | Ghidra FUN_a10be218, SL65v53 pasic_i2c_completion A127C13C (SL65v49 A127BD18 the same); trace; log of 2026-12-29 | from stock code; verified (emulated) |
| 3 | **CHARGE_CONTROL (0x10) is one plain write of the shadow** (PASIC_SetChargeCurrent A1007998, S65 A1258E60): the shadow with bit 5 from the first argument and bit 2 from the second, then code 1–3: bits 0–1 cleared, 0x80 + code − 1 set; code 4: 0x83 set; code 5: bit 7 cleared; charger state 1 clears bit 4, state 2 sets it and needs bit 7. Equal to the shadow: no write. Then resource 0x3D (PM_CHARGE_UC, helper A100A2DC) high; code 0: resource 0x3D low, no write. PASIC_SetChargeEnabled (A10078FC) writes the shadow with bit 3. | s66, s65 | disassembly A1007998–A1007B14 | from stock code |
| 4 | **The bytes with a charger:** at start the stock writes 0x20, 0x28, 0x20 (accessory detection, bit 3; no read first). Plugged in, code 5 is written once as **0x00** (62.91 s); no other CHARGE_CONTROL write for the whole charge, the pause, full and the fault, none at unplug. | s66 (s65: 0x00 at 47.38 s) | trace | verified (emulated) |
| 5 | **PM_CHARGE_UC is GPIO 44** (T_OUT1; the S66 bsp file doesn't name it, the SK65's does): read 0xC100, written 0x0500 (output low) at 0.1534 s by A100A058; high from A1007AB8, low from A1007A28. The port manager's start-up table (records of 8 bytes: resource, pin, configuration, set up at once) gives resource 0x3D pin 44 and configuration 0x0500 in the S65 (A1312800), SP65, SL65 (A12E8C40), SK65, CX65, CX70, M65, C65 and C6V; in the C72, C75, ME75, CF75, CX75 and M75 it is resource 0x40 that has pin 44 and 0x0500. | s66; all SGOLD | trace; the stocks' tables | verified (emulated); from stock data |
| 6 | **The charger subsystem** starts in FUN_a11c1c64 only for modes 3 and 0x12 (called from the mode manager FUN_a11290e0, 1 enter, 2 leave; FUN_a11c1d0c stops it). The battery process's handler A11C1F94: supply events 0x1A (class 1), 0x1B (class 3), 0x1C (class 2), 0x1D (gone, state 6); message 3, the check, restarts its timer with 0x43B = 1083 ticks (5 s) while charging and measures (A0C5B318, fact 7), checks the temperature (A10BCB28; reset A0C5B43C), runs the guard (fact 10), in state 5 the regulator's step (A0AA6AB4), then the state's step (A11C1D78). On the C72, C75, ME75, CF75, CX75 and M75 every supply message is 2 higher (0x1C class 1, 0x1D class 3, 0x1E class 2, 0x1F gone; C72 A1147164), through the same table. | s66; those six | Ghidra; disassembly | from stock code |
| 7 | **The measurements** (A0C5B318) are the EL71's (fact 32): H = GetAkku(0, 2) + correction, L = GetAkku(0, 6) + correction (GetAkku A12E4810, its map A122E3CB), the correction 2·(2930 − T3)/10 below 2930 and 5·(T3 − 3130)/10 above 3130; system OK when Q ≥ 80 and T3 ≤ 3330. The AMC rate A0C5B29C(1) asks 500 ms, (0) 30000 ms. Tb (A11E788C, SL65 A1293C4C) = channel 4's converted value − 30; channel 4 converts the same input as channel 3 (`amc_setup`, SL65 A1294048, picks entry 3 of fact 9's table, 0x4018, for it). | s66 | Ghidra, disassembly A11E788C | from stock code |
| 8 | **The board temperature:** EELITE block 67 version 0 (20 bytes, the battery's words at +0..+6, [sgold-s66-power.md](sgold-s66-power.md)) holds gain and offset at +8/+10 for the battery temperature (converter A16021B0, table A0B8C41C), +12/+14 for channels 3 and 4 (A1602160, A1602200, NTC table **A0B8C340**; S65 A13130D4) and +16/+18 for channel 2 (A0985A80, no table). The value is (s16)(gain · code / 1000) − offset, searched in the table by A1602044, the EL71's search (battery.md fact 33). The table has equal neighbours (a plateau), so the EL71's strictly-falling shape test doesn't apply; its SHA-256 is d253d6c8…3939 in every SGOLD stock. | s66, s65 | Ghidra | from stock code |
| 9 | **The ADC conversions** (A105B010–A105B038): BUFSIZE 7, ENTRIG, ADCON and one input each; channel table A15A7258: 0x2 (M_1, battery), 0x4018 ×3 (channel 3), 0x4008, and the same with INV (0x42, 0x4058 ×3, 0x4048). In the trace at the emulator's 25 °C: channel 3 0x95D, inverted 0x6A3, and the stock's T3 = 2978, Tb = 2948. | s66 | disassembly; trace 0.63 s, 58 s | verified (emulated) |
| 10 | **The overvoltage guard** (A11C222C–A11C2260): in state 1 only, L > row+0x0C (4250) counts, anything else clears; the 11th → state 7 (fault). | s66 | Ghidra; trace (count 0x0B, then state 7) | verified (emulated) |
| 11 | **The state step** (A11C1D78): state 1 (full): H < 4000 → state 2 (ask again). State 3 (start): H > 4150 → full; OK and Tb + 50 ≥ 3180 → wait; OK → start, elapsed 0, deadline 2160 (3 h); not OK → state 9. State 5 (charging): elapsed ≥ deadline → stop (full if H > 4150, else fault); not OK → stop, state 9; the regulator complete (A0AA6C78) → full. **State 9 → 6 → 1**: a pause ends the charge, which starts again only through state 1's restart (H < 4000) — the EL71 resumes in state 10 instead. **The deadline** is an immediate in this routine: 2160 checks in every firmware read of the S66 to SK65 and in older ones of the CF75, CX75 and M75; **2880 (4 h)** in the newest of the C72 (A1146F30), C75 (A07C9864), ME75 (A07C9558), CF75 (A07D0D90), CX75 (A081A8D0) and M75 (A0819D5C). | s66 | Ghidra; trace (50 °C: state 9; 25 °C: 9 → 6 → 1 → 2 → 5 within 15 s, H below 4000) | from stock code; verified (emulated) |
| 12 | **The battery rows** (two identical rows of 0x60 bytes; the trace's charge used A0CB8D6C, the second; S65 A1225B6C) carry the EL71's values in a row 4 bytes shorter at the front: +0x08 4000 (restart), +0x0C 4250 (guard), +0x14 4050, +0x18 4150 (full), +0x1C 3950 (on), +0x20 and +0x24 4200 (L limit), +0x28 4280 (H limit), +0x2C 2730 and +0x30 3180 (the window), +0x38 1000 (ceiling), +0x48 100 (duty base), +0x4C 5 (duty step), +0x50 20 (start duty), +0x54 20 (full duty), +0x5C 0. **+0x3C, the pulse, is 100 ms in the S66 form's stocks and 102 ms in the S65 form's.** The supply record of class 1 (A0A63C14): 1, 6500, 450, 450, pulse allowed, not stepped. | all SGOLD | `tools/re/stock_charging.py` over every dump | from stock data |
| 13 | **The regulator's start** (A0AA6BAC): duty = 20 (row+0x50); the ceiling 0xFFFF (code 5) unless stepped, then min(1000, 450, 1000). If H < 4200 (row+0x24): request = ceiling and duty = 50, else request 0. Then one step at once. (With H ≤ 4150 required to start, H is always below 4200: duty 50.) The EL71 starts the request at L < 3600 and the duty at 20. | s66 | Ghidra A0AA6BAC; trace (first period duty 55) | from stock code; verified (emulated) |
| 14 | **The step** (A0AA6AB4, SL65 A125D060): temperature flag 0 → stop. Stepped (A0AA6DC8, SL65 A125D3D0) only when the profile's 7th word, the supply record's 6th or the row's +0x5C isn't 0; all three are 0 for a wall charger, so **the stock never takes the stepped path with one, however cold or warm the board is** (the correction of fact 7 only moves L and H). Else the pulsed path (A0AA69BC, SL65 A125CF6C) when the pulse is allowed and layer 1 isn't in state 0x10 (a call), and on/off (A0AA6D14, SL65 A125D31C) in one. **Pulsed:** L > 4200 or H > 4280 → duty − 5 (not below 0); else + 5 if L < 4000, + 1 otherwise, up to 100. **The 95 cap:** S66 form: L < 3950 lifts it, L > 4200 sets it again, in between it stays (A0AA6A6C–A0AA6A84). S65 form: H < 4200 lifts it, H ≥ 4200 sets it (SL65 A125D020–A125D030); L > 4200 caps the check's duty on both. **On/off:** request = ceiling when L < 3950 − (2980 − T3 below 2980), 0 when L > 4200; in between nothing is called and the line stays as the pulses left it. | s66, sl65; the forms: all SGOLD | Ghidra; trace (duty 55, 60 … 100 at 5 s; at L 4176 +1 a check; at L 4321 −5 a check); the code executed (`charge_compare.py`, 2850 and 3170 dK) | from stock code; verified (emulated, executed) |
| 15 | **The output** (A0AA68D4, tick A0AA6CC8; SL65 A125CE78, tick A125D274): on for row+0x3C · 1000 / 4615 ticks (21 at 100 ms, 22 at 102 ms), the period (row+0x3C · 100 / duty) ms in ticks; no pulses (the line high) when the period isn't longer than on. Every check starts the pulses again with their low phase at the next tick, whatever the line was, so the first pulse of a charge comes after one low phase. S66 form: low = period − on. S65 form: the tick wraps one later, low = period − on + 1; and while period − on is below 12, once in (3075 − row+0x3C) · 1000 / 4615 = 644 ticks a low phase lasts 12 ticks, a rest of 55 ms about every 3 s. | s66, sl65 | Ghidra; traces (S66: on 96.9 ms = 21 ticks; off 18, 14, 12, 9, 7, 6, 4, 3, 1 ticks; SL65: on 101.5 ms, off 87.7 ms = 19 ticks at duty 55, rests of 55.4 ms); the code executed | from stock code; verified (emulated, executed) |
| 16 | **Full** (A0AA6C78): the pulsed path at duty ≤ 20, the others at request 0. In the trace the duty fell 5 a check to 25 and the next check went to state 1 with GPIO 44 low and no register write. | s66 | Ghidra; trace 438 s | verified (emulated) |
| 17 | **Unplugged** in state 7 the stock stayed in state 7 for 40 s with no supply-gone event reaching the battery process; whether that is the stock or the emulator's accessory side is open. | s66 | trace 528.8 s | observed (emulated) |
| 18 | **The battery is measured with an offset pair, on another channel.** The start-up (SL65 A122CEAC → A125EC28) converts channels 1, 2, 0, 3 and 4 once each and channel 4 once more inverted (list A12E7EA8, bit 0x1000 = inverted); an AMC cycle runs the ring A12E7E38: channels 0, 1, 3, 4, 4 inverted, 0 ×4, 1, 3, 2, 2, 0 ×40, 1 ×10, 3 ×10, 4 ×10. Channel 4 converts the board temperature's input (0x4018, inverted 0x4058). (4 normal + 4 inverted) / 2 − 0x800 is the ADC's zero offset; it is subtracted from every channel's code, **the battery's included**, before the conversion to millivolts (battery converter A1293EE8: mV = +2 + (code − +4) · +6 / (+4 − +0) of block 67). At the start the offset is limited to ±10. | sl65 | Ghidra, disassembly; executed | from stock code; verified (executed) |
| 19 | **In the cycle only two thirds of the offset are taken off.** A125DC04 (AMC message 9) computes the offset from this cycle's inverted code and the result table's normal mean (entry (4, 3)) before it writes that mean. The table is double-buffered, so the mean is the one of two cycles ago, **with the offset of that time already subtracted**; and a new offset counts only when both numbers are the same as in the cycle before, else the last stays. It is 0 for the first cycle. Executed on codes with a constant offset x it gives x − x₀/2, swings and stays at 2x/3 from about the 25th cycle: 10 → 6 or 7, 30 → 20, −30 → −20, 45 → 30. A jump of the temperature's code gives a wrong offset for a few cycles. Without an offset nothing of this shows. | sl65 | disassembly; executed for −48…48 (`charge_compare.py`) | verified (executed) |
| 20 | **Limits.** An offset outside ±30 is limited to that, with an EXIT entry (0xF, the two codes as text) every cycle; an implausible pair isn't told apart. A code below the offset lowers the offset for the rest of the cycle. A cycle without the inverted sample keeps the last one. | sl65 | disassembly A125DC74–A125DD3C | from stock code |
| 21 | **An older unit of the temperature gains.** Loading block 67 (A125EB4C) multiplies +8 and +12, read as signed, by 10 when below 200. | sl65 | disassembly A125EBC0–A125EBE0 | from stock code |

## S66 overvoltage handling

The PMIC records the **previous shutdown** in register 05. S66v34 reads it through
`PASIC_ReadTurnoffReason` at A1009084 for the exit log. The decoder at A10BE558 maps
01 to reason 9, battery overvoltage ([PMIC fact 46](pmic.md)). The startup record
does not supply a new voltage reading to the battery process.

For a **live interrupt**, `pasic_i2c_completion` at A10BE81C–A10BE83C tests IRQ_STATUS_2
bit 5 and delivers event 7. The accessory message handler `acc_phy_power_on_message`
at A1009A58 registers `acc_phy_power_pmic_event` at A1009940 (A1009AFC–A1009B04,
pointer at A1009EDC). Its event 7 entry at A100999C goes to A1009A2C, which records
the event in the history without posting a message or changing charger state.
Bits 1 and 2 separately call `PASIC_SetChargeEnabled(0, owner)` at A10BE7A4 and
A10BE7F4 to clear CHARGE_CONTROL bit 3. Event 7 makes neither call.

The **measured voltage guard** is independent (fact 10). The `overvoltage guard reset`
scenario in `tools/re/charge_compare.py` starts full and holds H at 4260 mV.
Ten checks at L = 4251 mV leave the guard counting. One at 4250 resets it.
Both S66v34 and FW89 enter fault on the eleventh subsequent check at 4251
and stay there after the voltage drops. FW89 also applies the guard during charging
and keeps its additional peak limit (D98, D121).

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

## The phones

What FW89's charging rests on for each phone. "Decisions": `tools/re/charge_compare.py` executes the
phone's own battery handler, state machine, regulator and pulse timer from its fullflash next to
FW89's `charge.c` and `charge_pulse.h`, with the same readings: start, ramp, taper, full, restart, a
cold and a warm board, too cold, too hot, plugged in hot, warm or full, a call, lost sampling, the
board above 60 °C, the time limit (a long call before it too), unplugging, random walks, and every
threshold met exactly, one below and one above; the state, the duty and the level of PM_CHARGE_UC in
every tick must be the same. (The profile's 60 °C never decides: the battery's own 45 °C ends the
charge first.) The rule for H runs on an FW89 without its in-pulse limit, which would hide it. The
stock's own measurement runs too, from the ADC's codes, on ADCs 0, ±10, ±30 and ±60 codes off: with
none both read the same millivolts and tenths of a kelvin, with one FW89 never reads the battery
lower than the stock or than it is, and never gives more current. FW89 runs with the phone's
`R65_CHARGE`; a fullflash with other values fails. "Hardware": PASIC_SetChargeCurrent,
PASIC_SetChargeEnabled, the accessory driver's charger messages and the PM_INT set-up compared by
instruction, with branch and literal addresses masked, with the phone named (the accessory driver
only up to the SK65; the last six by their traces below); the pin from the port manager's table
(fact 5).

| Phone | Stock | Battery handler | Form, pulse, the stock's limit if not 3 h | Decisions | Hardware | FW89 in the emulator |
|---|---|---|---|---|---|---|
| S66 | v34 | A11C1F94 | S66, 100 ms | same | the reference (facts 1–5) | passes |
| C6V | the Ghidra export's | A1294708 | S66, 100 ms | same | as the S66 | passes |
| S65 | v58 | A123F34C | S65, 102 ms | same | the S66's current routine | passes |
| SP65 | the Ghidra export's | A123A00C | S65, 102 ms | same | as the S65 | passes |
| SK65 | v50 | A095F01C | S65, 102 ms | same | as the S65 | passes |
| SL65 | v53 | A122C168 | S65, 102 ms | same | as the S65; PM_INT as the CX70 | passes |
| CX70 | v56 | A114F6E8 | S65, 102 ms | same | as the S65; PM_INT the same writes from other stack slots | passes |
| CX65 | v50 | A12251E4 | S65, 102 ms | same | as the S65; PM_INT as the CX70 | passes |
| M65 | v58 | A1225A54 | S65, 102 ms | same | as the S65; PM_INT as the CX70 | passes |
| C65 | v56 | A113E43C | S65, 102 ms | same | as the S65; PM_INT as the CX70 | passes |
| C72 | v22 | A1147058 | S65, 102 ms, 4 h | same | as the SL65, the pin through resource 0x40; PM_INT: line 53, edge 0x400, the same SRC writes | passes |
| C75 | v24 | A07C998C | S65, 102 ms, 4 h | same | as the C72 | passes |
| ME75 | v22 | A07C9680 | S65, 102 ms, 4 h | same | as the C72 | passes |
| CF75 | v23 | A07D0EB8 | S65, 102 ms, 4 h | same | as the C72 | passes |
| CX75 | v25 | A081A9F8 | S65, 102 ms, 4 h | same | as the C72; PMIC ID 94, not FC | passes |
| M75 | v25 | A0819E84 | S65, 102 ms, 4 h | same | as the CX75 | passes, on the alternate dump |

"Passes": `sgold_charge.py` and `sgold_battery.py`; the SP65 and C6V run on the emulator driver's own
boards for them (the S65's and C65's hardware with their hardware ID, `tools/emu/emu.py` DERIVED).
The M65, SK65, SP65, C6V and ME75 end an empty battery's switch-off by the PMIC's watchdog, as before.

**Other firmware of the same phones** (62 dumps of the first ten, 9 more versions of the last six,
none committed): with the form each fullflash has (`--own-form`), all give the same decisions and never less
current than FW89 above its limits. FW89 always uses the form of the table above.

| Phone | Handler at | Form |
|---|---|---|
| S65 | A123F34C, A123F4E4 | S65 |
| S65 (v12 and three more) | A109B09C, A1345318, A1011304 | S66 |
| SL65 (v49 and others) | A122BD4C, A1229318 | S65 |
| SL65 v12 | A12B2978 | S66 |
| CX70 | A114F750 | S65 |
| CX70 v25 and others | A1329EB0 | S66 |
| C65 v54 | A113E43C | S65 |
| C65 v12 | A0B5CE14 | S66 |
| SK65 v34 | A0921C10 | S65 |
| S66, one more | A0A857DC | S66 |
| S66 (a Movistar one) | A100AAB0 | S65 |
| C72 v16, C75 (the Ghidra export), CF75, CX75 v13 | A1144948, A07C9808, A07D0DF8, A0818FEC | S65, 4 h |
| CF75, CX75, M75 (the alternate dump) | A07CC694, A07CDA8C; A08164AC, A0818234; A0817160 | S65, 3 h |

**The measurement** (facts 18–21) is the same code on all 16, instruction by instruction apart from
addresses (M75v25 too), and `charge_compare.py` executes each dump's own on raw codes:

| Stock | The cycle's conversion | Start-up | Calibration | Battery converter | Channel 3's |
|---|---|---|---|---|---|
| S66v34 | A0C5B66C | A0BC8520 | A1021CA8 | A11E7900 | A1602160 |
| S65v58 | A127A7C0 | A127B7E4 | A127B708 | A12BDDE8 | A12BDCDC |
| CX70v56 | A1180F6C | A1181F90 | A1181EB4 | A11B4274 | A11B4168 |
| SL65v53 | A125DC04 | A125EC28 | A125EB4C | A1293EE8 | A1293DDC |
| SK65v50 | A09B2954 | A09B3978 | A09B389C | A0A0F780 | A0A0F674 |
| CX65v50 | A117A024 | A117B048 | A117AF6C | A1196EB0 | A1196DA4 |
| M65v58 | A1179430 | A117A454 | A117A378 | A11962C4 | A11961B8 |
| C65v56 | A116CCB8 | A116DCDC | A116DC00 | A11A6600 | A11A64F4 |
| C72v22 | A117ADC8 | A117BDEC | A117BD10 | A11AEBD4 | A11AEAC8 |
| C75v24 | A0860740 | A0861764 | A0861688 | A08EC904 | A08EC7F8 |
| ME75v22 | A08603BC | A08613E0 | A0861304 | A08EBDE8 | A08EBCDC |
| CF75v23 | A0869738 | A086A75C | A086A680 | A08F2F48 | A08F2E3C |
| CX75v25 | A08C50BC | A08C60E0 | A08C6004 | A096682C | A0966720 |
| SP65 (the Ghidra export) | A1273D50 | A1274D74 | A1274C98 | A12BCAA8 | A12BC99C |
| C6V (the Ghidra export) | A12ACB1C | A12ADB40 | A12ADA64 | A12C73A4 | A12C7298 |
| M75 (the alternate dump) | A08C0DEC | A08C1E10 | A08C1D34 | A09628B0 | A09627A4 |

**The gate of the six** (fact 5's resource 0x40). PASIC_SetChargeCurrent (C72 A115D30C, C75 A07DFAD8,
ME75 A07DF934, CF75 A07E7188, CX75 A0A8F0F8, M75 A0A8A8C0) is the SL65's but for the resource number,
twice; so are the level call behind it, which sets bit 9 (DATA) of the resource's pin for 1 and
clears it for 0, and PASIC_SetChargeEnabled 0x9C bytes before. Active high, then, and so in the
stocks' own traces: the emulator's wall charger in at 40 s, 50 °C on the board at 65 s, 25 °C at
77 s, out at 102 s:

| Stock | GPIO 44 at start | CHARGE_CONTROL at start | Charger in: status, GPIO 44 | Pulses at duty 55 | Too hot | Out |
|---|---|---|---|---|---|---|
| C72v22 | C100, then low | 00, 00, 08, 00 | 01 = 01; high at 0.49 s | 22 ticks high, 19 low | low 15 s | low |
| C75v24 | the same | 00, 00, 08, 00 | 01 = 01; 0.49 s | 22, 19 | low 15 s | low |
| ME75v22 | the same | 00, 00, 08, 00 | 01 = 01; 0.49 s | 22, 19 | low 15 s | low |
| CF75v23 | the same | 00, 00, 08, 00 | 01 = 01; 0.49 s | 22, 19 | low 21 s | low |
| CX75v25 | the same | 20, 20, 28, 20 | 01 = 01; 10 = 00, 0.49 s | 22, 19 | low 21 s | low |
| M75, the alternate dump | the same | 20, 20, 28, 20 | 01 = 01; 10 = 00, 0.49 s | 22, 19 | low 15 s | low |

The first four keep bit 5 of CHARGE_CONTROL clear from the start, so they write nothing at the plug;
FW89 writes 00 there once. M75v25 itself doesn't start in the emulator; its code is compared, its
trace is the alternate dump's.

Unknown: whether a phone delivered with the older form has other hardware behind it. Nothing in the
stocks says so: `stock_charging.py` finds the same rows apart from the pulse length, the same supply
record, profile, NTC table and single CHARGE_CONTROL write in both. PASIC_SetChargeEnabled and the
PM_INT set-up were compared only in the versions of the first table. The pin's record wasn't found
in the S65 v12, in another S65 and in one S66 dump.

Not compared on the six: USB and car-kit supplies, which FW89 refuses, and the pin table in their
older firmware.

None of these phones has been seen charging from a wall charger; a CX70 took 400 mA from a data
cable in a test build ([sgold-port.md](../sgold-port.md)). To test on a phone: the first charge's log shows it:
`charger: code 5 CHARGE_CONTROL 0x00`, then a `powerd: charge state=active ... path=pulsed` line
every 5 s with the duty rising by 5.

**Where FW89 differs on purpose:**
- the ADC's offset: FW89 measures it itself, four pairs on channel 4's input before the first battery
  reading and then every 5 s, and takes it off at once. From a positive offset it takes two thirds,
  what the stock's cycle settles at (fact 19); a negative one it takes off whole, where the stock's
  two thirds leave the battery up to 30 mV lower than it is and so charge it that much higher. FW89
  never reads the battery lower than the settled stock does, nor, within the stock's limit of ±30, lower
  than it is. Beyond -30 both read it low; the log then has a warning, and that phone mustn't charge
  until it is understood.
  A failed conversion keeps the last offset; before a first one there is no reading and no charging.
  The board temperature gets its own pair's whole offset (at most 0.4 K from the stock's up to 60 °C);
- with no new sampling cycle for two checks (10 s) charging pauses; the stock's cycle and its battery
  process can't stop apart;
- without the PMIC's interrupt or the thread behind it FW89 doesn't charge: it wouldn't see the
  charger go;
- the time limit is 3 hours on all 16 phones. The six whose newest stock allows 4 (fact 11) stop
  earlier: a time-out ends a charge that plugging in again restarts, too long a charge can harm the
  battery;
- the guard in every state (D98) and the in-pulse limit above 4250 mV (D121) only take current away;
  `charge_compare.py` checks that FW89 never gives more than the stock there;
- at full the stock's last pulses (duty 20 or less) run until its next check, FW89's stop at once;
- the first current comes about 5 s after the plug, the stock's after 0.5 s: FW89 waits for a battery
  reading of its own;
- a restart after full or a pause comes up to three checks earlier or later.

**The register accesses of the SL65** (SL65v53 and FW89 in the emulator, pmb887x-emu-latest;
charger in at 30 s, out at 42 s, in again at 47 s; 3.7 V):

| | Stock | FW89 |
|---|---|---|
| Start | 03 = 0A, 04 = 40, 10 = 20, read 00, 01, 02; then 10 = 20, 28, 20 (accessory detection) | read 00 and 10, 03 = 0A, 04 = 40, read 01, 02; 10 stays at its reset value 00 |
| Charger in | read 01 = 01, 02 = 00; 10 = 00; pulses of 22 ticks, 19 low at duty 55 | the same |
| 10 = 00 and the first pulse | together, after the first low phase | 10 = 00 first, the line low until the low phase is over |
| Charger out | read 01, 02; the line low | the same, the line low at once |
| In again | read 01, 02; no write (its shadow is 00) | 10 = 00 once more |

The stock leaves 10 at 00 after its first charge, too; with the line low it makes no difference.

## Power on the data connector

A supply on the PMIC's USB bit (IRQ_STATUS_2 = 10) charges the CX70 and the SK65, whose charging profiles are
the same, by supply class 2: 400 mA without pulses (CHARGE_CONTROL 93), 100 mA less at each check above
4200 mV. The limits of every charge hold: the battery's temperature, 4250 mV, three hours. On the other
phones it is refused ("unsupported"), as on SGOLD2 (D98). What is known about it:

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
  0x400 (`pmic_charger.c`), PM_CHARGE_UC on GPIO 44 (`FW89_GPIO_PM_CHARGE_UC`). The pulses
  (`charge_pulse.h`, `hal_charge_pulse_form()`): the low phase first at every check, and the S65
  form's rest (fact 15).
- **The ADC's offset** (`sgold_battery.c`, `adc_offset.h`): off the battery's codes for the gauge, the
  low-battery alert, the switch-off and the charging tick alike; the log has it once and when it moves
  by 3 codes: `power: adc offset 4 codes (2401, inverted 1703), 2 taken off`.
- **ADC** (`sgold_adc.c`): the battery as before; channel 3 as 0x4018 and 0x4058, BUFSIZE 7; the
  charging tick's interrupt converts M_1 (`hal_adc_measure_irq`); a thread's conversion runs with
  interrupts off.
- **Temperature** (`sgold_battery.c`, `temperature.c`): block 67 v0 +12/+14 and the stock's table,
  which `tools/sgold/ntc.py` embeds from `FW89_FULLFLASH_S66` at build time (FW89's image
  overwrites A0B8C340) after checking its SHA-256. FW89 reads 2978 dK from fact 9's codes with
  S66v34's calibration, the stock's T3. Without the table or the calibration there is no
  temperature and FW89 doesn't charge.
- **Supervision** (`services/powerd/src/sgold_charge.c`): charge.c's machine in the board's form
  (`charge_init_form(CHARGE_FORM_S66 or CHARGE_FORM_S65, pulse_ms)`, facts 11, 13–16), powerd.c's AMC
  sampler on the charging tick, a check every 5 s. The board's `charge_pulse_ms` and
  `charge_s65_regulator` come from `R65_CHARGE`; enabled for `R65_CHARGE_ENABLED` (D120).
- **Deviations:** the guard runs in every state (D98); a pause waits in WAIT for H < 4000 instead of
  going through states 6, 1 and 2 (the same restart condition); the AMC cycle
  uses the EL71's ring slots, 44 battery samples a lap as the SGOLD ring's 45 (fact 18); USB is refused but on the CX70 and SK65; the differences
  under [The phones](#the-phones).
