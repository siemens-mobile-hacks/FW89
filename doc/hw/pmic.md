# PMIC (D1094, "Power ASIC")

The PMIC's registers as the stock firmwares use them, its per-type values, the switch-off sequence,
and the sounds of its key-click generator. Every value the stocks write is in
[pmic-stock-writes.md](pmic-stock-writes.md), charging in [charging.md](charging.md).

**Register names.** This page and [pmic-stock-writes.md](pmic-stock-writes.md) use the names the bsp
had before its commit `dcbb44a`; the code uses the new ones:

| Register | Name here | bsp and code |
|---|---|---|
| 0x08 | RF_ENABLE | SUPPLY_ENABLE_3 |
| 0x09 | SUPPLY_CONTROL_1 | SUPPLY_VOLTAGE_1 |
| 0x0A | SUPPLY_MODE | SUPPLY_VOLTAGE_2 (bits 1 and 2, the old VAUDREGA/B modes, are the SIM regulators' voltages VSIMREGA/B) |
| 0x0B | RF_VOLTAGE | SUPPLY_VOLTAGE_3 |
| 0x06 bit 4 | VAUDREGA_EN | VSIMREGA_EN: the SIM's supply ([sim.md](sim.md) fact 1) |
| 0x06 bit 6 | – | VAUDREGA_EN |

## Summary

All phones have a Dialog D1094 power-management chip ("PASIC" in the stock firmware) on the I2C
bus at 0x31. It switches the supplies, drives the backlight, the audio amplifiers and the window
watchdog ([watchdog.md](watchdog.md)), records why it last switched the phone off, and charges.

FW89 has **one owner of the PMIC's registers** (`hal/pmic.h`): `hal/src/pmic/pmic.c` on SGOLD2,
`sgold_pmic.c` over `hal/src/i2c/sgold_light.c` on SGOLD, with `pmic_common.c` on top of either. Every user
(`hal/light`, `hal/pmic_audio`, `platform/pmic`) reads and writes through it, under one lock that
also covers read-modify-write and register sequences; `hal/i2c` underneath serialises single
transfers only. It also derives the stock's PMIC type from the identification and holds the
values the stock writes per type (`hal/src/pmic/pmic_type.c` on the board's `[[pmic.stock]]`
table in `boards/<board>.toml`, D84; facts 24–36); every identification
is accepted, as the stock accepts it. `platform/pmic` (`pmic_init()` at board start) reads
the turn-off reason and the interrupt status once, before anything else can change them, and logs
them ("pmic: id 0x85 (Dialog model 5 revision 0, type 2), last turn-off 0x.. <reason>", the reason
decoded from the register's bits as the stock does, fact 20; an unknown part logs "type 15
unknown, as the stock"). `fw89 power-info` shows the same. `pmic_info.c` is the same file on both
chips. What differs is in the drivers: on SGOLD the first access to the PMIC reads 0x00 and 0x05 and
writes the start values at once, and the IRQ masks are written before the status is read, as its stocks
do; an unknown part's status isn't read there (`irq=0xff,0xff`). Charge-current writes and the light's
and audio's supplies stay apart too, because the stocks write them differently.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | I2C address 0x31. The register map is the bsp's D1094XX superset (Dialog Mozart and ST Twigo4). | el71, s75 | bsp `lib/data/board/siemens-el71.toml:15-19`; `lib/data/peripheral/pmic/D1094XX.cfg` | from stock code (map reconstructed from EL71) |
| 2 | IDENTIFICATION (0x00): model in bits 2:0, revision in bits 6:3, vendor in bit 7 (1 Dialog, 0 ST). The stock EL71 knows the signatures 0x84, 0x04, 0x85, 0x05, 0x86 and 0x06, the S75 and S68 all but 0x06 (fact 16); any other byte is type 0xF, with which the stock runs on (fact 35). FW89 derives the type the same way (`hal_pmic_type_of()`). | D1094 | bsp `D1094XX.cfg:10` and its IDENTIFICATION fields; facts 16, 35 | from stock code |
| 3 | Both emulated phones read 0x85 (Dialog, model 5, revision 0). The owner's S75 reads **0x25** (ST Twigo4, model 5, revision 4; the bsp's `unit/pmic/PASIC.md` lists 0x25 as D1094ED, "observed on hardware"). | el71, s75 | `test/hal/suites/pmic.c`, `test/emu/power_test.py`; seen on the owner's S75 | verified (emulated; hardware for 0x25) |
| 4 | Stock start-up (first 1 s): read 0x00; write IRQ_MASK_1 (0x03) = 0x0A and IRQ_MASK_2 (0x04) = 0x40; read IRQ_STATUS_1/2 (0x01, 0x02); write SUPPLY_ENABLE_1 (0x06) = 0x0D (later 0x1D with audio), 0x0B = 0x12, 0x07 = 0x09; CHARGE_CONTROL read, written 0x00 then 0x08 at 0.94 s. The stock keeps a shadow of POWER (0x0E) initialised to 0x10. | el71 | stock trace (`--trace-io PMIC --trace-time`, see [../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md)); Ghidra /es89/EL71 pasic_irq_init A04FA29C (shadow at A04FA328) | verified (emulated); from stock code |
| 5 | FW89 writes the IRQ masks of fact 4, then **the start values the stock writes for the type** (facts 25, 36; `hal_pmic_start_values()` from the board's `[[pmic.stock]]` `start` list), and clears CHARGE_CONTROL bit 3 ([charging.md](charging.md), "FW89"). It logs each start value's register as it read before: `pmic: start values 06:2f>0d …`. So SUPPLY_ENABLE_1 is 0x0D from the start, bit 4 is on only while a SIM is in use ([sim.md](sim.md)), and it is 0x0D again at switch-off. The audio start writes SUPPLY_MODE, not SUPPLY_ENABLE_1. The other PMIC writes are the backlight (`hal/light`), the audio path and key click (`hal/pmic_audio`, `hal_pmic_key_click()`), the radio's rails (0x08, 0x0B), the vibration (0x47), the USB supply (SUPPLY_ENABLE_2), the Bluetooth chip's reset (0x58) and the switch-off request. The rest stays at the PMIC's reset values (the emulator reads SUPPLY_ENABLE_1 = 0x2F before FW89's write). | el71, s75 | `test/emu/power_test.py` PMIC trace | verified (emulated) |
| 6 | The stock firmware's turn-off **reasons**: 0 undefined, 1 no reason stored, 2 undervoltage VBATT, 3 undervoltage REG3, 4 undervoltage REG2A, 5 undervoltage REG1, 6 shutdown by register, 7 watchdog minimum time, 8 watchdog maximum time, 9 overvoltage VBATT. They are not the register's values: TURNOFF_REASON (0x05) holds one bit per cause, which the stock decodes into these (fact 20). | D1094 | bsp `D1094XX.cfg` (TURNOFF_REASON values), `unit/pmic/PASIC.md`; fact 20 | from stock code |
| 7 | The stock reads TURNOFF_REASON only on demand, for its turn-off log ("TurnOff_PAsic!"), not at start-up. | el71 | Ghidra /es89/EL71 PASIC_ReadTurnoffReason A04FD4E8 (callers FUN_a04e62e4 → FUN_a0561038), PMIC_GetTurnoffReason A04FD558 used in FUN_a04e6084 | from stock code |
| 8 | The emulator starts with TURNOFF_REASON = 0x20 (bit 5, which the stock decodes as undervoltage REG2A, fact 20), ORs in the reason of each switch-off (POWEROFF, watchdog too early or too late), keeps it over a machine reset and clears it on a read. A flash boot can't show it at the next start, because the switch-off ends the emulator. | el71, s75 | HAL suite pmic; power test; pmb887x-emu `qemu/hw/pmic/d1094xx/d1094xx.c` (`d1094xx_power_off`) | verified (emulated) |
| 9 | Switch-off request: POWER (0x0E) \|= POWEROFF (bit 2), written from the shadow: 0x10 → 0x14. The S75 has the same code. | el71, s75 | Ghidra /es89/EL71 PASIC_PowerOff A04FD51C; S75 fullflash A01F2F74 | from stock code |
| 10 | The power-state machine sends the request when a flag byte (offset 4 of its state, r6) is 0 (EL71 A0549834–A054983C → FUN_a04d2778; S75 A0232268–A0232270 → A01CC8C4). If the request fails, the wrapper enters an endless loop that toggles PM_WADOG whenever more than 112.5 ms (0x1B774 µs) have passed (EL71 inline in FUN_a04d2778; S75 A01CC22C, reached only from A01CC8DC: no other call and no pointer to it in the fullflash). On success it returns. | el71, s75 | Ghidra /es89/EL71 FUN_a04d2778; S75 fullflash A01CC8C4, A01CC22C, scan of the fullflash for calls and pointers | from stock code |
| 11 | The same endless 112.5 ms loop ends a KSAT fatal exit (ksat_exit_handler A0560A34 → fatal_shutdown A04D22B4 → terminal_watchdog_loop A04D1EC4). Before it, the stock toggles PM_WADOG once if at least 450 ms have passed since the last toggle (FUN_a04aea50 step 2 → FUN_a04d1d98, guard at A04D1E3C). | el71 | Ghidra /es89/EL71 | from stock code |
| 12 | PM_CHARGE_UC (GPIO 44) is an output the stock drives low (0x500) in every trace (no charger there); its charging state machine drives it high while it asks for a current ([charging.md](charging.md) facts 17–18, 39). IRQ_STATUS_1 bit 0 and IRQ_STATUS_2 bit 4 are the charger events (charging.md facts 7–9). | el71, s75 | stock trace; [charging.md](charging.md) | verified (trace); from stock code |
| 13 | **Stock EL71 switch-off, traced** (END held 4 s from 201.1 s): SUPPLY_ENABLE_1 = 0x0D at 204.267 s (audio regulator A off), the switch-off tune's audio writes to 207.18 s, LIGHT_CONTROL = 0x3A at 207.41 s, PM_CHARGE_UC low at 207.659 s (LR A04FB92C, A04FA6F0), **POWER = 0x14 at 207.6599 s**, a PM_WADOG toggle 5 µs later (LR A04D1E48, the guarded toggle of fact 11; 0.591 s after the previous one). The emulator doesn't switch off; 0.74 s later (208.403 s) a KSAT fatal exit puts pins to rest (LED_FL_EN, LED_FL_TRIG, the PMIC key-click registers 0x44 = 0x24, 0x46 = 0x5F, 0x42 = 0x08, AC_TX) and from 208.431 s the terminal loop toggles every 112.5 ms (LR A04D1EE0). | el71 | stock trace (`--trace-io PMIC,GPIO --trace-time`, data cable); fact 11 | verified (emulated) |
| 14 | **Stock S75 switch-off, traced** (END held 8 s from 253.5 s): SUPPLY_ENABLE_1 = 0x0D at 256.758 s, the switch-off tune to 261.19 s; the 2.2 s toggles go on for 30 s; at 291.581 s PM_CHARGE_UC low and the pins to rest (LR A0243A94, with the same key-click writes as fact 13), then from 291.600 s the wrapper's failure loop toggles every 112.5 ms (LR A01CC248, 0.878 s after the previous toggle). **No write of POWER**: by fact 10 the request was sent and failed before any bus transfer. Why it failed (the PMIC driver also writes directly when its supply lock is held, `pasic_is_supply_locked` in pasic_i2c_transfer A057D920) is not known. | s75 | stock trace (as fact 13); fact 10 | verified (emulated); cause unknown |
| 15 | One EL71 trace showed the 112.5 ms toggles but no POWER write, after an "Internal Bluetooth error!" dialog; another shows the same dialog and the write. | el71 | [../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md); fact 13 | verified (emulated); cause unknown |

### Vendor and turn-off reason

Static reading of the S75 v40 and v47 fullflashes (v47 is the owner's phone; capstone scans for
every load of the stored values) and Ghidra /es89/EL71; emulator PMIC traces of v40 and v47.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 16 | The stock decodes IDENTIFICATION in one place, the PASIC I2C completion handler (message 3, the read of register 0): (id & 0x87) 0x84 → type 0, 0x04 → 1, 0x85 → 2, 0x05 → 3, 0x86 → 4, anything else → 0xF; the EL71 also maps 0x06 → 5, the S75 and the S68 don't. It stores the type (byte, state + 0x18), the revision (bits 6:3 as a word, state + 0x1C) and keeps the raw byte in its register shadow (shadow + 0). | el71, s75, s68 | handler EL71 A057D1DC, S75 v40 A025FB18, v47 A0261918, S68 v52 A022C478, v31 A022BD08; shadow / state EL71 A8D9E728 / A8D9E7A4, S75 v40 A8D20960 / A8D209D4, v47 A8D208D8 / A8D2094C, S68 v52 A8D1F2EC / A8D1F360, v31 A8D1F35C / A8D1F3D0 (so the type is at EL71 A8D9E7BC, v40 A8D209EC, v47 A8D20964, v52 A8D1F378, v31 A8D1F3E8) | from stock code |
| 17 | In the same handler the S75 and the S68 set the SUPPLY_MODE (0x0A) shadow to 0x06 for types 2 and 3 and to 0x0E otherwise; the EL71 does the same in its per-type start-up (fact 25). The value never reaches the chip (fact 30). | s75, s68 | v47 A026197C–A0261990, v40 A025FB7C, S68 v52 A022C4DC, v31 A022BD6C | from stock code |
| 18 | The readers of the type or revision are listed in fact 24; the generic register read is called with fixed registers or from a test interface. | el71, s75, s68 | fact 24 | from stock code |
| 19 | For the owner's ST part 0x25 (type 3) every write on FW89's RAM-boot allow-list is the stock's write for the Dialog 0x85 (type 2) the list was traced on: the S75 and S68 never tell 2 from 3, the EL71 only in the dead LIGHT_CONTROL mask (fact 32). The allow-list holds for every identification, with the type's own stock values where they differ (facts 25–35; `hal_pmic_allowed(id, reg, value)`). In the emulator, v47's boot and idle PMIC writes are a subset of v40's except LIGHT_PWM1 (v47 with the owner's settings fades 06 → 38, dims to 18, never writes 40); the audio start-up values are the same. | el71, s75, s68 | `hal/src/pmic/pmic_allow.c`, `hal/src/pmic/pmic_type.c`, `hal/src/i2c/i2c.c`, `test/host/tools/test_ramboot.py`; emulator traces v40, v47 (`--trace-io PMIC`) | from stock code; verified (emulated) |
| 20 | **TURNOFF_REASON is a bit mask.** The stock decodes 0x00 → 1, 0x01 → 9 (overvoltage VBATT), 0x02 → 8 (watchdog max), 0x04 → 7 (watchdog min), 0x08 → 6 (by register), 0x10 → 5 (undervoltage REG1), 0x20 → 4 (REG2A), 0x40 → 3 (REG3); with several bits set, bit 3 → 6, else → 2 (undervoltage VBATT). FW89 decodes the same (`pmic_turnoff_decode()`, `test_pmic_info`). | el71, s75 | EL71 PASIC_ReadTurnoffReason A04FD4E8 (case 4 of the handler); S75 v47 A0261850–A026190C | from stock code |
| 21 | The owner's S75 read TURNOFF_REASON **0x4a**, **0x0a**, **0x12**, **0x08**, **0x0a** and **0x08** at the start of six FW89 runs (bits 6, 3, 1; 3, 1; 4, 1; 3; 3, 1; 3). The stock decodes them as "by register", "by register", "undervoltage VBATT", "by register", "by register" and "by register" (fact 20). Each run before them ended with FW89 at `ui -110`; how is not recorded for all (battery pulls, the phone switching itself off). In RAM boot FW89 can't write POWER on the S75 (it isn't on the allow-list), so a bit 3 after such a session is not an FW89 POWEROFF; what sets it is open, as is whether the register collects bits until it is read. `fw89 power-info` reads it again (`now=`). | s75 | owner's logs 2026-12-06; `hal/src/pmic/pmic_allow.c` (0x0E only as 0x10 for the S75, never 0x14) | verified (hardware: values); meaning open |
| 22 | **The owner's S68 (v31, RAM boot, payload e87b5ca) switched itself off** about 20 s into a MIDlet run after Chess Master had been force-stopped: no log line, no `wdt:` line. The next start read **TURNOFF_REASON 0x10** (`undervoltage-reg1`, fact 20), battery 3898 mV (3882–3904 mV during the session; a new battery). The EL71's first hardware run also started with 0x10 after an unrecorded end. REG1 is the 2.9V rail ([board-s68.md](board-s68.md) fact 84). What pulled it down is open; that image left SUPPLY_CONTROL_1 (fact 23) at its power-on value. | s68 | owner's log, 2026-12-11 | verified (hardware: value); cause open |
| 23 | **SUPPLY_CONTROL_1 (0x09) = 0xFF at boot** on the stock S68 (v31, 0.2676 s, in the one burst that writes its whole PMIC image: 03, 04, 09, 0B, 06, 07, 08, 0C, 0D, 0E, 12–14, 40–5C) and S75; nothing else to 0x09 in the 42 s traced, and the whole-session traces of [pmic-stock-writes.md](pmic-stock-writes.md) have only 0xFF (S75, S68) and no write at all on the EL71. The bsp names the bits VREG1_MODE (0), VREG2_LEVEL (1–3), VREG3_LEVEL (4–6) and STEPDOWN_MODE (7); what the modes select is not known. The emulator's reset image for ID 0x85 already holds 0xFF (and 0x07 = 0x09, 0x0E = 0x10, the stock's other boot values), so it may be a dump taken after the stock ran; the real power-on value is not known. `pmic_init()` reads it, logs it in `pmic: start values` and writes 0xFF on the S75 and S68 (allow-listed for those two only); `fw89 power audit` reads it back. | s68, s75 (el71: not written) | trace `emu.py start --device siemens-s68 --flash S68.bin --trace-io PMIC --trace-time` (2026-12-11); `test/emu/ramboot_test.py` `check_supply_control()` | verified (emulated); the power-on value on hardware pending |

### Every PMIC type

Static reading of the five stock builds FW89 has, EL71v45, S75 v40 and v47, S68 v52 and v31
(an owner's dump), with Ghidra /es89/EL71 and /fw89-w2182b/S75v40, and a
literal-pool scan with register tracking over each whole fullflash for every load of the handler's
shadow and state addresses (fact 16) that reaches the type, the revision or the raw byte, ARM and
Thumb. On the EL71 the scan found exactly Ghidra's cross-references. One emulator run of the stock
EL71 with gdb read the shadow before the per-type start-up. "Types" are fact 16's: 0 = 0x84,
1 = 0x04, 2 = 0x85, 3 = 0x05, 4 = 0x86, 5 = 0x06 (EL71 only), 0xF = anything else (mask 0x87).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 24 | **Every reader of the type or the revision.** EL71: the handler passes type and revision to the per-type start-up `pasic_init_registers` (call A057D250, fact 25), `PASIC_SetVoltage` case 0x12 (A04FB33C, fact 31), `PASIC_SetSliMode` (A04FB468, fact 34), the LIGHT_CONTROL mask FUN_a04fbb80 (A04FBC14–A04FBC38, fact 32), `PASIC_SwitchMux` path 5 (A04FC784, fact 33), `sli_init` (A0521E40, fact 34). S75 v40: VLPREG (A01F0F40/44), the LIGHT_CONTROL mask (A01F1680–A01F16A4), the handler's SUPPLY_MODE shadow (A025FB7C); v47 the same at A01F2A64/68, A01F31A4–A01F31C8, A026197C. S68 v52: VLPREG A01B5418/1C, mask A01B5B58–A01B5B7C, `sli_init` A01D4990 (fact 34), handler A022C4DC; v31 the same as v52 without the `sli_init` read: A01B2CCC/D0, A01B340C–A01B3430, A022BD6C. Nothing reads the raw byte except the handler and the generic register read. No Thumb code reads any of them. | el71, s75, s68 | Ghidra xrefs to A8D9E7BC, A8D9E7C0, A8D9E728 (EL71); scan of all five fullflashes | from stock code |
| 25 | **EL71 per-type start-up** (`pasic_init_registers` A057C960, right after the decode). Types 0 and 1: shadow 06 = 0D, 07 = 01, 08 = 00, 09 = B7, 0A = 0E, 0B = 01, 0C = 06, 10 = 00, 14 = 01; it **writes 07, 06, 08, 09, 14** in that order (A057CA6C–A057CAF4). Types 2–5: shadow 06 = 0D, 08 = 00, 09 = FF, 0A = 06, 0B = 12, 0C = 07, 10 = 00, 14 = 3A, for types 4 and 5 14 = **BA** and 15–19 = 00; it **writes 06, 0B, 0C, 14** (A057CB0C–A057CB78), type 4 also **15–19 = 00** in one 5-byte transfer (A057CB84–A057CB9C), type 5 not. Type 0xF: **no write**. Every type then reads IRQ_STATUS_1 and 2 and marks the PMIC ready (state + 0x0C = 1, A057CBD8). So 0x09 (SUPPLY_CONTROL_1) is written only for types 0 and 1, with 0xB7. | el71 | Ghidra /es89/EL71 A057C960–A057CBE0 | from stock code |
| 26 | In the same start-up, when the hardware ID (`GetHWID` A05613A4, 0x20 + straps) is 0x2D, SUPPLY_ENABLE_1's shadow loses bit 3 (0x0D → 0x05) before the write (A057C9C0, A057CA40). The three FW89 boards have other IDs (EL71 0x28, S75 0x20, S68 0x24; [keypad.md](keypad.md) fact 16, [board-s68.md](board-s68.md) fact 4). For type 0 with revision ≤ 3 it clears the shadow of register 0x5D (shadow + 0x38, A057C974); the only other user, `PASIC_SetAuxAudioControl`, overwrites that byte before each write (A04FCAE4), so it changes no write. | el71 | Ghidra /es89/EL71 A057C9C0, A057CA40, A057C974, A04FCAE4 | from stock code |
| 27 | **EL71 shadow before the start-up** (gdb, stock EL71v45 in the emulator, stopped at `pasic_init` A04FA504 and at `pasic_init_registers` A057C960): 03 = 0A, 04 = 40, 07 = 09, 0E = 10; 06, 08, 09, 0A, 0B, 0C, 0D, 10, 12, 13, 14 = 00; audio as its start-up writes them (40, 41 = 39; 44 = 79; 45, 50, 51, 53, 54 = 39; 58 = 02; 5A = 03). It comes from initialised data. The VBOOST selector byte A8D9E6E9 reads 1 (it is never written by code), so VBOOST is LIGHT_CONTROL bit 2. | el71 | `emu.py start … --flash <copy of EL71v45> -- -gdb … -S`, `x/64xb 0xA8D9E728` (r0 = 2, r1 = 0 at A057C960) | verified (emulated) |
| 28 | **EL71 writes that follow from the shadow.** `PASIC_SetVoltage` changes bits of a shadow and writes the whole byte: VBOOST (case 0xE) LIGHT_CONTROL bit 2 (A04FB1AC–A04FB234); the SIM's supply (case 9) SUPPLY_ENABLE_1 bit 4; VRF1 (case 0xB) RF_ENABLE bit 0 and RF_VOLTAGE bits 1:0 (voltage 6 → 00, 8 → 01, 9 → 10), VRF2 (case 0xC) RF_ENABLE bit 1 and RF_VOLTAGE bits 3:2 (3 → 00, 8 → 01, 9 → 10), RF_VOLTAGE written before RF_ENABLE. The radio's start calls VRF1 then VRF2 through the veneer A0C1BF14 (Thumb A0A744A2, A0A744B2); the traced 0B = 12, 08 = 01, 0B = 1A, 08 = 03 ([pmic-stock-writes.md](pmic-stock-writes.md) S-RF) is VRF1 at 6 and VRF2 at 9. With facts 25 and 27 the values per type are: **LIGHT_CONTROL off / on** types 0, 1: 01 / 05; 2, 3: 3A / 3E; 4, 5: BA / BE; 0xF: 00 / 04. **RF_VOLTAGE at the radio's start** types 2–5: 12, 1A; types 0, 1 and 0xF: 00, 08. **SUPPLY_ENABLE_1 card off / on** types 0–5: 0D / 1D; 0xF: 00 / 10 (the switch-off's 0x0D, facts 13–14, is the card's supply going off). RF_ENABLE (01, 03) and POWER (shadow 0x10 → 0x14, fact 9) are the same for every type. | el71 | Ghidra /es89/EL71 `PASIC_SetVoltage` A04FB3E4 (cases 9, 0xB, 0xC, 0xE), A0A74494; facts 25, 27 | from stock code |
| 29 | **The same for every type on the EL71:** LIGHT_ENABLE (bits 0–2 from the call, bits 3–7 from a shadow that is 0 for every type; A04FB68C–A04FB6EC), LIGHT_PWM1 and 2 (whole values, A04FBB48, A04FBB14), the IRQ masks and the audio start-up (`pasic_init` A04FA5BC–A04FA6D0, before the identification is decoded), every other audio register (whole values through `PASIC_SetRegister` A04FA434) except SWITCH_MUX_5 (fact 33), CHARGE_CONTROL (bit operations on the chip, [charging.md](charging.md) facts 1–2). | el71 | Ghidra /es89/EL71 as listed | from stock code |
| 30 | **SUPPLY_MODE (0x0A) never gets the per-type shadow.** The per-type values (0x06 or 0x0E, facts 17, 25) differ only in bit 3. A plain write of 0x0A is refused with a fatal error by the transfer routine (EL71 A057D944, S75 v40 A0260284); changes go as bit operations on the chip (a read, then a write, as for CHARGE_CONTROL: `pasic_write_reg` A057DB0C, FUN_a057cbe4), which refuse bit 3, and `PASIC_SetRegister` masks bit 3 out (A04FA434). So the stock's SUPPLY_MODE writes don't depend on the type. | el71, s75 | Ghidra /es89/EL71; S75 v40 A0260260 | from stock code |
| 31 | **VLPREG** (`PASIC_SetVoltage` case 0x12): SUPPLY_ENABLE_2 (0x07) bit 4 for type 0 with revision 9 or 15 and for type 1 with revision below 3; register 0x4D bit 6 for every other type and revision (the defaults, EL71 A04FB3E4, S75 v40 A01F05C8–A01F05E0). The same code on all five builds (EL71 A04FB334, S75 v40 A01F0F38, v47 A01F2A5C, S68 v52 A01B5410, v31 A01B2CC4). No EL71 caller passes 0x12 as a constant: it comes only through the audio-routing interpreter (A04B3796) and the exported veneer; no traced session switched either bit ([pmic-stock-writes.md](pmic-stock-writes.md): 0x07 only 09, 0x4D only 00). FW89 never switches VLPREG. | el71, s75, s68 | as listed | from stock code |
| 32 | **LIGHT_CONTROL mask** (EL71 FUN_a04fbb80, S75 v40 A01F15EC, v47 A01F3110, S68 v52 A01B5AC4, v31 A01B3378): "on" sets bits 5:3 to 0x20 for type 0 with revision 9 or 15 and for type 1 with revision below 8, else to 0x38; "off" clears them. **Nothing calls it**: no `b`, `bl`, `blx` (ARM or Thumb), literal pointer or PC-relative address in any of the five fullflashes refers to it. It is dead code. | el71, s75, s68 | as listed; a scan of each fullflash for branches, calls, literals and PC-relative addresses that reach the entry | from stock code |
| 33 | **SWITCH_MUX_5 (0x55)** through `PASIC_SwitchMux` path 5: the EL71 keeps only bits 5:0 (value & 0x3F) for types 0 and 1 (A04FC780–A04FC790). The S75 and the S68 don't look at the type. FW89's values (0x00, 0x0C) have bits 7:6 clear, so they are the same for every type. | el71 | Ghidra /es89/EL71 `PASIC_SwitchMux` A04FC6B8 | from stock code |
| 34 | **SLI (the PMIC's status-light block):** EL71 `PASIC_SetSliMode` (A04FB458) acts only for types 4 and 5 (LIGHT_CONTROL bits 1:0, registers 0x15–0x19) and fails without a write otherwise. `sli_init` (EL71 A0521E20) takes hardware ID 0x28 (the EL71) to mode 1, the external LED driver (A0522134), whatever the type; on other IDs types 0–3 → 1, 4 and 5 → 2 (the PMIC's SLI), 0xF → 0 (none). S68 v52 `sli_init` (A01D4968): ID 0x28 → 1, ID 0x2D → by type (0–3 → 1, 4 → 2, else 0), any other ID (the S68's 0x24) → 0; v31 and the S75s don't read the type there. FW89 has no SLI. | el71, s68 | as listed | from stock code |
| 35 | **Unknown identification (type 0xF):** no log and no error; the stock runs on. EL71: fact 25 writes nothing, so the registers of fact 25 stay at reset until the later shadow writes of fact 28 (LIGHT_CONTROL 00 / 04, RF_VOLTAGE 00, 08, SUPPLY_ENABLE_1 00 / 10), VLPREG takes the defaults (fact 31), SLI none. S75 and S68: every write is the same as for types 2 and 3 (fact 36). | el71, s75, s68 | facts 24–34, 36 | from stock code |
| 36 | **S75 and S68 start-up image, the same for every type and on all four builds:** shadow 03 = 0A, 04 = 40, 06 = 0D, 07 = 09, 08 = 00, 09 = FF, 0B = 12, 0C = 07, 0D = 00, 0E = 10, 10 = 00, 12 = 00, 13 = 00, 14 = 3A, then the audio defaults (S75 v40 A01F0150, v47 A01F1C74, S68 v52 A01B4628, v31 A01B1EDC; the whole image is written in one burst at boot, fact 23). With facts 30–32 and 34 nothing the S75 or the S68 writes depends on the type: LIGHT_CONTROL 3A / 3E, RF_VOLTAGE 12, 1A, SUPPLY_ENABLE_1 0D / 1D, SUPPLY_CONTROL_1 FF for every identification. | s75, s68 | as listed | from stock code |

**What FW89 does for each identification** (`hal_pmic_type_of()`, the per-type values in
`boards/<board>.toml` `[[pmic.stock]]`, the descriptor's table that `hal/src/pmic/pmic_type.c`
reads, used by every PMIC user and by the RAM-boot allow-list):

| Board | Type | SUPPLY_CONTROL_1 at start | LIGHT_CONTROL off / on | RF_VOLTAGE (radio start) | SUPPLY_ENABLE_1 card off / on | SWITCH_MUX_5 |
|---|---|---|---|---|---|---|
| EL71 | 0, 1 (0x84, 0x04) | 0xB7 | 01 / 05 | 00, 08 | 0D / 1D | value & 0x3F |
| EL71 | 2, 3 (0x85, 0x05) | not written | 3A / 3E | 12, 1A | 0D / 1D | value |
| EL71 | 4, 5 (0x86, 0x06) | not written | BA / BE | 12, 1A | 0D / 1D | value |
| EL71 | 0xF (any other) | not written | 00 / 04 | 00, 08 | 00 / 10 | value |
| E71 | 0–5 | as the EL71 | as the EL71 | as the EL71 | as the EL71 | as the EL71 |
| E71 | 0xF (any other) | not written | BA / BE | 12, 1A | 05 / 15 | value |
| S75, S68 | every type (0x06 is 0xF there) | 0xFF | 3A / 3E | 12, 1A | 0D / 1D | value |

Everything else FW89 writes is the same for every type (facts 29, 30, 36). The start values are
facts 25 and 36's and, on the E71, those of [board-e71.md](board-e71.md) facts 11 and 12. Two
registers of the S75's and S68's image are not among them: POWER (0x0E) is only written to switch
off, and CHARGE_CONTROL (0x10) belongs to the charger ([charging.md](charging.md)).

## Power audit: stock idle and FW89 (EL71)

Every PMIC regulator and power pin at idle (screen on, radio on, no call): the stock from its
traces ([pmic-stock-writes.md](pmic-stock-writes.md) S-EL71 and S-RF, [board-el71.md](board-el71.md)
fact 63, [gsm-l1-rf.md](gsm-l1-rf.md) facts 2–3, [clocks.md](clocks.md) fact 18), FW89 from
`fw89 power audit` on the flashed image in the emulator (built-in cell, no SIM, radio on,
backlight timed out) and, for RAM boot, from the code (`hal/pmic_audio`). Loads from
the schematic ([board-el71.md](board-el71.md)).

| What | Feeds | Stock idle | FW89 idle | Note |
|---|---|---|---|---|
| SUPPLY_ENABLE_1 (0x06) | VREG1 2.9 V, VSIM A/B, VAUDREGA (headset amp) | 0x1D | 0x0D; 0x1D with a SIM in use | same (the stock's trace had a SIM) |
| SUPPLY_ENABLE_2 (0x07) | vibra supply, VREGUSB, VBOOST, VLPREG | 0x09 | 0x09 (reset value; only USB writes it) | same |
| VIBRA (0x47) | vibra drive | 0x00 | 0x00 | same |
| RF_ENABLE (0x08) | VRF1, VRF2 (transceiver) | 0x03 from 1.27 s, with or without a network | 0x03 while layer 1 runs | same; the PA's own switching is in the TPU windows, and FW89 publishes no transmit window in receive-only (G6) |
| RF_VOLTAGE (0x0B) | VRF levels | 0x1A | 0x1A while layer 1 runs | same |
| SUPPLY_MODE (0x0A) | regulator modes | 0x06 | 0x06 | same |
| SUPPLY_CONTROL_1 (0x09) | VREG levels | 0xFF (reset) | 0xFF | same |
| LIGHT_PWM1 (0x12) | display and slider-key light | fades up to 0x40 (64) | level 1 = 8, level 5 = 64 (of 80) | FW89 at the owner's level 1 draws less than the stock |
| LIGHT_PWM2 (0x13) | base keypad light | 0x40 lit | the display's level, 0 when dark | as LIGHT_PWM1 |
| LIGHT_CONTROL (0x14), LIGHT_ENABLE (0x0C) | VBOOST (EXTBOOST_EN) | 0x3E / 0x05 lit | 0x3E / 0x05 lit | same |
| CHARGE_CONTROL (0x10) | charger | 0x08 | 0x00 (bit 3 cleared, D34) | no current without a charger |
| MONO_CONTROL, STEREO_CONTROL, DAC (0x42, 0x43, 0x52) | loudspeaker and headset amplifiers | 0x00 / 0x04 at idle | 0x00 at idle | same |
| LED_FL_OFF, LED_FL_EN, LED_FL_TRIG, LIGHT_PWM3 | flash LED, slider LED | output low | output low | same |
| PM_CHARGE_UC | charger | low | low | same |
| PM_RF2_EN | RF | high around each paging block (EL71, S75), always (S68, E71) ([gsm-l1-rf.md](gsm-l1-rf.md) fact 56) | the same | same |
| MMC_VCC_EN | card supply | on with a card | on (high in the emulator) | card idle current only |
| CPU | | 6.5 MHz 84 % of the time, between frame interrupts | 6.5 MHz 96 % of the time, layer 1 idle (no SIM) | the emulator's share; on hardware `cpu-info` in the audit |

**Result:** nothing FW89 leaves on draws a load the stock doesn't: no supply, light, amplifier or
pin is on that the stock has off. The
fast fall of the readings on an old battery (battery.md fact 24) is the cell's sag, not a load.

## Switching off

Both stock firmwares switch off the same way (facts 9–11): SUPPLY_ENABLE_1 = 0x0D, PM_CHARGE_UC low,
the POWEROFF request, and the 112.5 ms watchdog loop when the request fails or the phone is still
alive. `power_off()` (`platform/power/sgold2_off.c`) does this on the SGOLD2 phones (the SGOLD:
[pmic-stock-writes.md](pmic-stock-writes.md), "SGOLD user-requested switch-off"). powerd calls it at
the end of its switch-off ([../powerd.md](../powerd.md)); the UI asks powerd and calls it itself
only when powerd doesn't answer:

1. Stop flash writes (at most 5 s for a running operation). Wait for the lines the console's queue
   holds at that moment: 2048 characters at most, 178 ms at 115200 baud, usually a few ms, on a low
   battery and a fault too; PM_WADOG is still served meanwhile. `platform_console_drain()` gives up when
   no character left for 200 ms, and after 2 s, which only an emulator on a loaded host comes near.
   The error lines of the steps below leave during step 3's waits. Serve PM_WADOG once and then no more
   (`power_last_steps()`, `platform/power/going_off.c`, on every phone). The steps after it wait for
   locks without a limit, and a lock's holder may never run again; the PMIC then switches the phone
   off 3 s after that toggle. The steps together have to stay below 2.2 s, the stock's longest gap
   ([watchdog.md](watchdog.md) fact 16); measured on the EL71: 0.35 s from the last toggle to step 5.
   End the charge current (`power_charge_end()`, FW89's own step) and PCM; DSP standby
   (`dsp_power_down()`, IDLE).
2. SUPPLY_ENABLE_1 = the type's "card off" value: 0x0D (facts 13, 14), for an unknown identification
   0x00 on the EL71 and 0x05 on the E71.
3. Backlight off; panel to sleep.
4. PM_CHARGE_UC low ([charging.md](charging.md) fact 18). The RTC's mark says "switching off as asked"
   only now: a hang before it is a watchdog turn-off with the mark of a running phone, which the next
   start records as a fault ([../logs.md](../logs.md)).
5. POWER \|= POWEROFF (facts 9, 10, 13).
6. IRQs masked. If step 5 failed, toggle PM_WADOG whenever more than 112.5 ms have passed, as the
   stock's wrapper does (fact 10, the S75 trace). If it succeeded, one toggle if 450 ms have
   passed (fact 11), then the same loop: the stock reaches it 0.74 s later through a fatal exit
   in the emulator (fact 13); FW89 enters it at once.

Step 6 breaks the watchdog's minimum window on purpose ([watchdog.md](watchdog.md) fact 18): if
the PMIC didn't act on POWEROFF it switches off with turn-off reason 7 (watchdog minimum)
instead of 6 (by register). The next `fw89 power-info` (or the start log) tells which one acted.
The emulator switches off at step 5's write, so step 6 doesn't run there.
`test/emu/power_test.py` checks every PMIC and GPIO write of steps 2–6 in the trace.

## Charger

See [charging.md](charging.md). `pmic_charger()` returns "present" or "absent" from the stock's
charger detection (charging.md facts 6–9), and "unknown" only if the PMIC didn't answer.

## Crash sound

The short sound a stock phone makes when it crashes is the PMIC's **key-click generator**
(MONO_CONTROL bit 3, KEY_CLICK_EN), set by an exit hook the PASIC driver registers. No DSP, codec,
W2182 or GPIO buzzer is involved, and the SRAM-side stop (A0548770) leaves the PMIC alone
(watchdog.md fact 27).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 37 | **Exit hooks.** The fatal-exit handler (A0560A34) calls the registered exit hooks before it writes the EXIT record (A0560CD0) and before `fatal_shutdown` (A04D22B4). The hook table is at A8E2E5D8, with 8 slots of 12 bytes: a check word, a priority byte at +4 and the function at +8. The check word is the function XOR 0xAAAAAAAA. The handler runs priorities 1 to 5 in order, then slots 0 to 7 within each (A0560B88–A0560BD8). Hooks are registered by A0560984(function, priority). | el71 | Ghidra /es89/EL71 A0560A34, A0560984, table pointer at A0560D5C | from stock code |
| 38 | **The PASIC's hooks.** `pasic_init` registers A04FD75C with priority 4 (A04FA58C, literal A04FAB08) and A04FD730 with priority 5 (A04FA598, literal A04FAB0C). A04FD730 writes three registers through PASIC_SetRegister (A04FA434, whose index + 0x25 is the register number): AMPLIFIER_GAIN_2 (0x44) = **0x24**, TONE_CONTROL (0x46) = **0x5F**, then MONO_CONTROL (0x42) = **0x08**. A04FD75C sets resource 0x5C, PM_CHARGE_UC, low (A04D1B6C(0x5C, 0)), if the PASIC driver's initialised byte is set. It writes no PMIC register. | el71 | A04FD730–A04FD758, A04FD75C, A04FA434 | from stock code |
| 39 | **What the values mean** (bsp D1094XX.cfg; the stock's PASIC_ClickControl A04FC42C writes the same fields). 0x44 = 0x24: TONE_LEVEL (bits 7:6) is 0 and the gain is 0x24. 0x46 = 0x5F: duration code 31, the longest (bits 4:0), and modulation 2 (bits 6:5). 0x42 = 0x08: only KEY_CLICK_EN, with the RINGIN routing (bit 2) cleared. This makes one click of the longest duration at tone level 0. The stock's key click on a key press uses 0x44 = 0x62 (level 1), 0x46 = 0x67 (modulation 3, duration 7) and 0x42 = 0x0A (pmic-stock-writes.md). The duration and frequency each code stands for are not documented. No register for a frequency or divider is known. Modulation is the only tone selector. | el71 | bsp `D1094XX.cfg` 0x42–0x46; A04FC42C | from stock code; encodings not verified |
| 40 | **How and when the writes go out.** PASIC_SetRegister passes the write to `pasic_i2c_transfer` (A057D920). This queues an I2C message unless the supply lock is held (audio-scripts.md fact 26). The stock never turns the generator off: 0x42 stays 0x08, and the terminal loop (fact 11) runs until the PMIC switches the phone off. It is not known whether IRQs are masked. In the emulator, the three writes are on the bus before the 112.5 ms terminal toggles. | el71 | A057D920; fact 13 trace (208.403 s, then 208.431 s) | from stock code; verified (emulated, bus writes only) |
| 41 | **Same on the S75 and S68.** Their fatal exits write the same three values (0x44 = 0x24, 0x46 = 0x5F, 0x42 = 0x08) in the same order (S75: LR A0243A94). The S68 writes them 0.6 s after POWER = 0x14. Their hook registration was not looked up. | s75, s68 | facts 13–14; pmic-stock-writes.md S-S68 | verified (emulated) |
| 42 | **The stock's click on a key press, in the code** (Ghidra project fid-EL71, program /EL71). `PASIC_ClickControl(level, modulation, duration, owner)` (A04FC42C) keeps AMPLIFIER_GAIN_2's low 6 bits and puts level in bits 7:6 (shadow byte at PTR_a04fc420 + 0x1F), writes 0x44, then writes 0x46 = duration or modulation << 5, and only then returns true; both writes go through `pasic_i2c_transfer` (A057D920, the queue of audio-scripts.md fact 26). `PASIC_MonoControl(value, owner)` (A04FCBA8) writes the whole of 0x42, after the bit 2 handling of audio-scripts.md fact 51. So a key press is `PASIC_ClickControl(1, 3, 7)` and `PASIC_MonoControl(0x02 with 0x08)`, which is the traced `44 = 62, 46 = 67, 42 = 0A` (fact 39); at rest, with 0x42 = 00, it is 0x08 (pmic-stock-writes.md). Nothing clears KEY_CLICK_EN in the firmware: the emulator's PMIC clears it when the click has run (pmb887x-emu `hw/pmic/d1094xx/d1094xx.c`, `d1094xx_click_write`), and the stock's repeated presses retrigger it. | el71 | A04FC42C, A04FCBA8, A057D920; fact 39; pmic-stock-writes.md | from stock code; verified in trace |
| 43 | **The stock's "Overvoltage_VBATT" exit record is the PMIC's own power-off, reported at the next start.** `turnoff_reason_request` A0561038 (from FUN_a04e62e4) reads TURNOFF_REASON through PASIC_ReadTurnoffReason; completion tag 4 of pasic_i2c_completion (A057D104–A057D1D8) decodes it with fact 20's map and `turnoff_reason_store` A05610B8 keeps the code in A8E2EEE4. `exit_log_turnoff` A04E6084 then writes an exit record (FUN_a04e5fe0: +0x1C the reason text from PMIC_GetTurnoffReason, +0x3C the label, +0x0A a 16-bit value passed in) labelled "TurnOff_PAsic!" when both low bits of A8D973E8 are set (and skips the record, counting it in A8D973F8, when the code is 6, "Shutdown_By_Register", i.e. a software switch-off), "TurnOff!" when bits 3:2 are 3, else "TurnOff_Exit!". The stock's software sets no TURNOFF_REASON bit and reacts to nothing before this: the record says the PMIC cut the supply because VBATT was above its own threshold. The record holds no voltage, charger or charging state. **Counts in the dumps** (records with a readable reason, `/workspace/es89`): EL71v45 (= SE89_initial, a real phone's dump) 24 "TurnOff!" Overvoltage_VBATT of 69 readable; the same phone's EL71_2022-01-29_22-45-49 dump 43 of 197 (also 79 Undervoltage_REG_1, 9 WatchDog_max_Time); the owner's MyEL71 none; S68v52 none. So the stock on a real EL71 was switched off by the PMIC's VBATT overvoltage dozens of times; when (charging or not) the records don't say. | el71 | Ghidra exit_log_turnoff, turnoff_reason_request, turnoff_reason_store, pasic_i2c_completion A057D104–A057D1D8, FUN_a04e5fe0; dumps in /workspace/es89 | from stock code; counts verified (fullflash bytes) |
| 44 | **Every SGOLD2 stock has the EL71's key-click player.** The EL71v45's `key_click_play` (A06E2886, fid-EL71) sets the generator up once through `key_click_configure` (A06E27AC: `PASIC_ClickControl` with the player's level, modulation and duration) and then writes 0x42 = its read-back value with bit 3 and the amplifier gain; `key_click_load_calibration` (A06E27EE) takes gain, level, modulation and duration from EELITE block 140 (0x8C) when it is version 1, 5 bytes and in range (gain < 0x3A, level and modulation < 4, duration < 0x20), else keeps the defaults (gain 0x22, level 1, modulation 3, duration 7). The same Thumb code, byte for byte, is in E71v45 (`key_click_configure` A01B9F68), S68v52 (A0303F80), S75v40 (A030DD54, `key_click_play` A030DE2E, called once at A030DE52, its pointer at A030DFEC as the EL71's at A06E2A44) and S75v52 (A030E90C); not in CX75v25 (another build). Block 140 of the S75v40 fullflash holds gain 0x22, level 1, modulation 3, duration 7, so the S75's click is 44 = 62, 46 = 67 as on the EL71; the EL71v45, E71v45 and S68v52 blocks are out of range (defaults, the same values). In the emulator the stock S75v40 (virtual SIM) wrote no click on menu keys with that fullflash's settings (board-s75.md fact 50); the code path is the same. | e71, el71, s68, s75 | Ghidra fid-EL71 A06E2886, A06E27AC, A06E27EE; pattern search of the four fullflashes; `tools/re/eelite_dump.py … lite 140` | from stock code |
| 45 | **The SGOLD stocks sound the same at a fatal exit.** `pasic_init` registers the handler with priority 5 (S66v34 A1006A90, literal A10077B0); it is `PASIC_SetRegister` (A1006A3C) with index 0x1A = 0x24, 0x1C = 0x5F and 0x18 = 0x08: 44 = 24, 46 = 5F, 42 = 08, as fact 38. Found once, with one pointer to it, in every stock: S66v34 A10092C8, S65v58 A125A6B4, CX65v50 A123796C, CX70v56 A1166438, C65v56 A11551B0, C72v22 A115EC3C, SL65v53 A1240814, C75v24 A07E158C, CF75v23 A07E8AB8, CX75v25 A0A90A28, M75v25 A0A8FBE4, M65v58 A123821C, SK65v50 A09762EC, ME75v22 A07E1264, SP65 A1253664, C6V A131AB84. | all SGOLD | byte search of the ten instructions in the 16 fullflashes; Ghidra S66 | from stock code |
| 46 | **The SGOLD stocks read and decode TURNOFF_REASON as fact 20.** `PASIC_ReadTurnoffReason` (S66v34 A1009084) reads register 05, one byte, on demand for the exit log (`turnoff_reason_request` A11CF1F8). The reply handler `pasic_i2c_completion` (A10BE218) decodes it. All 256 values give fact 20's reasons in every stock, at S66v34 A10BE558, S65v58 A12A7DB8, CX65v50 A1270BDC, CX70v56 A11AB5CC, C65v56 A1197828, C72v22 A11A4524, SL65v53 A127C47C, C75v24 A088B120, CF75v23 A0894150, CX75v25 A0AC7854, CX75v13 A0AC5270, M75v25 A0AC6F00, M65v58 A127149C, SK65v50 A09DEC38, ME75v22 A088A690, SP65 A12A2304 and C6V A134A6D4. | all SGOLD | `tools/re/stock_turnoff.py --check` over the 17 dumps; Ghidra S66 | from stock code |
| 47 | The SGOLD stocks' turn-off record (`ExitLog_WriteTurnoffRecord`, S66v34 A12549E0) is SGOLD2's: type 1, the reason's number at +0x0A, its text at +0x1C, the label at +0x3C. Its version byte is 3, where SGOLD2's stocks write 4. | s66 | Ghidra S66 | from stock code |

**The click on a key press** (`hal_pmic_key_click()`, D103). FW89 plays the stock's click on every
SGOLD2 phone (E71, EL71, S68, S75: fact 44): 0x44 = 0x62, 0x46 = 0x67, then 0x42 with KEY_CLICK_EN
added to the routing read back (fact 42). audiod makes it from its output thread for
`AUDIOD_REQ_BEEP` with id `AUDIOD_BEEP_KEY` (`out_dsp.c` through `audio_route_key_click()`, over
anything that plays, without starting the DSP; the other beeps stay the software's). Host-tested on
a fake bus (`test/host/hal/test_pmic_crash_beep.c`) and with a fake output
(`test/host/audio/test_audiod.c`). In the emulator (pmb887x-emu 9c9b5764b5, EL71 image,
`test/emu/key_click_test.py`, check.sh tier 4) three key presses with key clicks on put
`44 = 62, 46 = 67, 42 = 08` on the bus three times. Not yet heard on hardware.

**S66 and S65 key click** (S66v34 and S65v58 in pmb887x-emu 2f6ddc8e2e,
`--trace-io PMIC,I2C,DIF,GPIO --trace-time --sim virtual`). Both stocks click on every key
press, with key tones on by default, through the same D1094 click generator and no DSP access
within 40 ms of the press: 44 = gain shadow with TONE_LEVEL 1 (0x79 on the first click after
boot, the boot value's gain, then 0x62), 46 = 67, 42 = 08 (the RAM shadow of 0x42 with
KEY_CLICK_EN), then 44 = 62 again (the amplifier gain 0x22 set back), about 0.4 ms in all, 1.06 ms
after the keypad interrupt. Nothing on release; autorepeat clicks again at +0.597 s, then every
0.397 s. The stocks never clear 0x42's KEY_CLICK_EN and write 0x42 from RAM, without reading it.
S66v34 code (Ghidra project S66, names saved by `tools/re/ghidra_rename.sh`): `keyclick_start`
A1167D88 (a hardware breakpoint hit on a key press, called through the message dispatcher at
LR A0823A98), `PASIC_ClickControl` A1008330 (as the EL71's A04FC42C), `PASIC_MonoControl`
A10088D8 (writes its argument whole as 0x42), `PASIC_SetAmplifierGain` A1007DF8; the PMIC
shadow at A847B0C8 (0x42 at +0x18, 0x44 at +0x1A, 0x46 at +0x1C), the click's defaults set by
A1167F20 in RAM at A86C3060 (gain 0x22, level 1, modulation 3, duration 7). FW89
(`hal_sgold_key_click()` in hal/src/i2c/sgold_light.c, from audiod's SGOLD output
`out_sgold.c` through `sgold_key_click()`) writes 44 = 62, 46 = 67, 42 = its last value with
KEY_CLICK_EN, under the light's bus lock, when Settings > Sound > Key clicks is on.
`test/emu/sgold_click_off.py` (pmb887x-emu 2f6ddc8e2e) sees the three writes on each of three
key presses. Not yet heard on hardware.

**What FW89 plays** (`hal/src/pmic/pmic_crash_beep.c`, D101). After sealing a fatal crash
report, S66 and SGOLD2 flash builds play the same opening nine notes of *Farewell to the
Homeland* once. Both use `hal/src/pmic/pmic_crash_melody.c`.
The pitches and lengths follow the [Moscow Metro turnstile](https://www.youtube.com/watch?v=or9xXPfx6dc&t=33s)
at 33.71 s, an octave higher. A 50 ms rest separates the two 4028 Hz notes. Playback lasts 1.6 s. The PMIC routes
PM_RINGIN to the speaker at gain code 42, 14 codes (21 dB) below the one a rising ring tone starts at
([srt.md](srt.md) facts 14–15). CAPCOM1 CC5 supplies a square wave with the period rounded to
the nearest timer tick. The SRT player's 1024-tick steps would merge adjacent notes.

The panic path uses polled I2C without locks and serves the watchdog in 10 ms slices under the
existing lease. It silences the timer and disconnects the ringer before stopping. RAM boots
skip the sound. `fw89 crash-beep` previews it with ordinary I2C and sleeps, restores the previous
route and gain and prints `crash-beep: <0|-errno>`. An occupied ringer returns `-EBUSY` on preview.
The emulator exposes the timer and routing writes. Speaker output still needs a hardware check.

**On S66**, PM_RINGIN is GPIO 30 (CC_VZ, CAPCOM1 CC5 on ALT2 in hwdb
`soc/pmb887x/pmb8875.cfg` and the BSP's `board_siemens_s66.h`).
`hal/src/i2c/sgold_light.c` routes the PWM on the SGOLD bus. Preview refuses an active
mono route and releases the bus while playing. The emulator trace shows register 40
at mute, register 42 at 04, 40 at 2A and the old route and level restored after 1.6 s.
Other SGOLD models with speakers keep the long click of fact 45. Each write gets up
to three tries.

## Open questions

- Whether the D1094 switches off on POWEROFF at once (the next start's reason after a hardware
  switch-off answers it: bit 3, or bit 2).
- What TURNOFF_REASON's bits record over several power cycles, and what set bit 3 ("by
  register") after sessions in which FW89 couldn't write POWER (fact 21).
- Why the stock S75's request failed in the emulator, and what took it 30 s to reach it (fact
  14); fact 10's flag.
- What SUPPLY_ENABLE_1 = 0x0D at switch-off is for beyond switching audio regulator A off: the
  stock writes the same value at start (fact 4). FW89 doesn't copy the pins-to-rest writes of
  facts 13–14 (key-click registers, LED and UART pins): they come from the fatal-exit path, not
  the switch-off.
- What the registers of the start values hold at power-on (fact 23: the emulator's reset image may
  come from a phone the stock had run on).
- The charger questions are in [charging.md](charging.md).

## To test on a phone

- The line `pmic: start values` of a flash boot, on a phone of each type: the values before the
  arrows are the power-on values.
