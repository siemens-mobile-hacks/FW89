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
them ("pmic: id 0x85 (Dialog model 5 revision 0), last turn-off 0x.. <reason>", the reason
decoded from the register's bits as the stock does, fact 20). `fw89 power-info`
shows the same. Charger detection and what the stock does (and doesn't do) about charging are in
[charging.md](charging.md).

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | I2C address 0x31. The register map is the bsp's D1094XX superset (Dialog Mozart and ST Twigo4). | el71, s75 | bsp `lib/data/board/siemens-el71.toml:15-19`; `lib/data/peripheral/pmic/D1094XX.cfg` | from stock code (map reconstructed from EL71) |
| 2 | IDENTIFICATION (0x00): model in bits 2:0, revision in bits 6:3, vendor in bit 7 (1 Dialog, 0 ST). The stock EL71 accepts the signatures 0x84, 0x04, 0x85, 0x05, 0x86 and 0x06, the S75 all but 0x06 (fact 16); FW89 compares model and vendor (mask 0x87) against its board's list. | D1094 | bsp `D1094XX.cfg:10` and its IDENTIFICATION fields; fact 16 | from stock code |
| 3 | Both emulated phones read 0x85 (Dialog, model 5, revision 0). The owner's S75 reads **0x25** (ST Twigo4, model 5, revision 4; the bsp's `unit/pmic/PASIC.md` lists 0x25 as D1094ED, "observed on hardware"). | el71, s75 | `test/hal/suites/pmic.c`, `test/emu/power_test.py`; owner's S75 ([s75-hardware-run-1.md](s75-hardware-run-1.md)) | verified (emulated; hardware for 0x25) |
| 4 | Stock start-up (first 1 s): read 0x00; write IRQ_MASK_1 (0x03) = 0x0A and IRQ_MASK_2 (0x04) = 0x40; read IRQ_STATUS_1/2 (0x01, 0x02); write SUPPLY_ENABLE_1 (0x06) = 0x0D (later 0x1D with audio), 0x0B = 0x12, 0x07 = 0x09; CHARGE_CONTROL read, written 0x00 then 0x08 at 0.94 s. The stock keeps a shadow of POWER (0x0E) initialised to 0x10. | el71 | stock trace (`--trace-io PMIC --trace-time`, see [../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md)); Ghidra /es89/EL71 pasic_irq_init A04FA29C (shadow at A04FA328) | verified (emulated); from stock code |
| 5 | FW89 writes the IRQ masks of fact 4 and clears CHARGE_CONTROL bit 3 at start ([charging.md](charging.md), "FW89"); SUPPLY_MODE and SUPPLY_ENABLE_1 only to add the audio regulator (`hal/pmic_audio`, read-modify-write) and SUPPLY_ENABLE_1 = 0x0D at switch-off. Its other PMIC writes are the backlight (`hal/light`), the switch-off request and, on the S75 and S68, SUPPLY_CONTROL_1 = 0xFF at start (fact 23). The rest stays at the PMIC's reset values (the emulator reads SUPPLY_ENABLE_1 = 0x2F before FW89's write). | el71, s75 | `test/emu/power_test.py` PMIC trace | verified (emulated) |
| 6 | The stock firmware's turn-off **reasons**: 0 undefined, 1 no reason stored, 2 undervoltage VBATT, 3 undervoltage REG3, 4 undervoltage REG2A, 5 undervoltage REG1, 6 shutdown by register, 7 watchdog minimum time, 8 watchdog maximum time, 9 overvoltage VBATT. They are not the register's values: TURNOFF_REASON (0x05) holds one bit per cause, which the stock decodes into these (fact 20). | D1094 | bsp `D1094XX.cfg` (TURNOFF_REASON values), `unit/pmic/PASIC.md`; fact 20 | from stock code |
| 7 | The stock reads TURNOFF_REASON only on demand, for its turn-off log ("TurnOff_PAsic!"), not at start-up. | el71 | Ghidra /es89/EL71 PASIC_ReadTurnoffReason A04FD4E8 (callers FUN_a04e62e4 → FUN_a0561038), PMIC_GetTurnoffReason A04FD558 used in FUN_a04e6084 | from stock code |
| 8 | The emulator returns 0x20 for TURNOFF_REASON and never changes it: bit 5, which the stock decodes as undervoltage REG2A (fact 20). | el71, s75 | HAL suite pmic; power test | verified (emulated); emulator gap |
| 9 | Switch-off request: POWER (0x0E) \|= POWEROFF (bit 2), written from the shadow: 0x10 → 0x14. The S75 has the same code. | el71, s75 | Ghidra /es89/EL71 PASIC_PowerOff A04FD51C; S75 fullflash A01F2F74 | from stock code |
| 10 | The power-state machine sends the request when a flag byte (offset 4 of its state, r6) is 0 (EL71 A0549834–A054983C → FUN_a04d2778; S75 A0232268–A0232270 → A01CC8C4). If the request fails, the wrapper enters an endless loop that toggles PM_WADOG whenever more than 112.5 ms (0x1B774 µs) have passed (EL71 inline in FUN_a04d2778; S75 A01CC22C, reached only from A01CC8DC: no other call and no pointer to it in the fullflash). On success it returns. | el71, s75 | Ghidra /es89/EL71 FUN_a04d2778; S75 fullflash A01CC8C4, A01CC22C, scan of the fullflash for calls and pointers | from stock code |
| 11 | The same endless 112.5 ms loop ends a KSAT fatal exit (ksat_exit_handler A0560A34 → fatal_shutdown A04D22B4 → terminal_watchdog_loop A04D1EC4). Before it, the stock toggles PM_WADOG once if at least 450 ms have passed since the last toggle (FUN_a04aea50 step 2 → FUN_a04d1d98, guard at A04D1E3C). | el71 | Ghidra /es89/EL71 | from stock code |
| 12 | PM_CHARGE_UC (GPIO 44) is an output the stock drives low (0x500), never high; see [charging.md](charging.md) facts 17–18. IRQ_STATUS_1 bit 0 and IRQ_STATUS_2 bit 4 are the charger events (charging.md facts 7–9). | el71, s75 | stock trace; [charging.md](charging.md) | verified (trace); from stock code |
| 13 | **Stock EL71 switch-off, traced** (END held 4 s from 201.1 s): SUPPLY_ENABLE_1 = 0x0D at 204.267 s (audio regulator A off), the switch-off tune's audio writes to 207.18 s, LIGHT_CONTROL = 0x3A at 207.41 s, PM_CHARGE_UC low at 207.659 s (LR A04FB92C, A04FA6F0), **POWER = 0x14 at 207.6599 s**, a PM_WADOG toggle 5 µs later (LR A04D1E48, the guarded toggle of fact 11; 0.591 s after the previous one). The emulator doesn't switch off; 0.74 s later (208.403 s) a KSAT fatal exit puts pins to rest (LED_FL_EN, LED_FL_TRIG, the PMIC key-click registers 0x44 = 0x24, 0x46 = 0x5F, 0x42 = 0x08, AC_TX) and from 208.431 s the terminal loop toggles every 112.5 ms (LR A04D1EE0). | el71 | stock trace (T3.5b, `--trace-io PMIC,GPIO --trace-time`, data cable); fact 11 | verified (emulated) |
| 14 | **Stock S75 switch-off, traced** (END held 8 s from 253.5 s): SUPPLY_ENABLE_1 = 0x0D at 256.758 s, the switch-off tune to 261.19 s; the 2.2 s toggles go on for 30 s (this is where T3.5's trace ended); at 291.581 s PM_CHARGE_UC low and the pins to rest (LR A0243A94, with the same key-click writes as fact 13), then from 291.600 s the wrapper's failure loop toggles every 112.5 ms (LR A01CC248, 0.878 s after the previous toggle). **No write of POWER**: by fact 10 the request was sent and failed before any bus transfer. Why it failed (the PMIC driver also writes directly when its supply lock is held, `pasic_is_supply_locked` in pasic_i2c_transfer A057D920) is not known. | s75 | stock trace (T3.5b, as fact 13); fact 10 | verified (emulated); cause unknown |
| 15 | T3.5's EL71 trace showed the 112.5 ms toggles but no POWER write, after an "Internal Bluetooth error!" dialog; T3.5b's EL71 run shows the same dialog and the write. | el71 | [../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md); fact 13 | verified (emulated); cause unknown |

### Vendor and turn-off reason (task H1)

Static reading of the S75 v40 and v47 fullflashes (v47 is the owner's phone; capstone scans for
every load of the stored values) and Ghidra /es89/EL71; emulator PMIC traces of v40 and v47.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 16 | The stock decodes IDENTIFICATION in one place, the PASIC I2C completion handler: (id & 0x87) 0x84 → type 0, 0x04 → 1, 0x85 → 2, 0x05 → 3, 0x86 → 4, anything else → 0xF; the EL71 also maps 0x06 → 5, the S75 doesn't. It stores the type, the revision and the raw byte. | el71, s75 | handler S75 v47 A0261918, v40 A025FB18, EL71 A057D1DC; type v47 A8D20964, v40 A8D209EC, EL71 A8D9E7BC; revision v47 A8D20968, v40 A8D209F0; raw byte v47 A8D208D8, v40 A8D20960 | from stock code |
| 17 | In the same handler the S75 sets the SUPPLY_MODE (0x0A) shadow to 0x06 for types 2 and 3 and to 0x0E otherwise. | s75 | v47 A026197C–A0261990, v40 A025FB7C | from stock code |
| 18 | The only other readers of the type or revision in the S75 flash: the VLPREG register choice (v47 A01F2A64/68, v40 A01F0F40/44) and the LIGHT_CONTROL mask, 0x20 or 0x38 (v47 A01F31A4–A01F31C8, v40 A01F1680–A01F16A4). Both single out types 0 and 1 at some revisions, never 2 against 3. The EL71's extra readers (SLI mode for types 4 and 5, a mux path for types below 2, the SLI init) don't tell 2 from 3 either. The generic register read is called with fixed registers or from a test interface. | el71, s75 | as listed; capstone literal-load scan of both S75 flashes, Ghidra xrefs on EL71 | from stock code |
| 19 | So for the owner's ST part 0x25 (type 3) every write on FW89's RAM-boot allow-list is the stock's write for the Dialog 0x85 (type 2) the list was traced on. FW89's RAM-boot images write the PMIC only for the signatures 0x85 and 0x05 (`hal_pmic_id_allowed()`, checked in `hal/i2c` before the list); any other part gets no write. In the emulator, v47's boot and idle PMIC writes are a subset of v40's except LIGHT_PWM1 (v47 with the owner's settings fades 06 → 38, dims to 18, never writes 40); the audio start-up values are the same. | el71, s75 | `hal/src/pmic/pmic_allow.c`, `hal/src/i2c/i2c.c`, `test/host/tools/test_ramboot.py`; emulator traces v40, v47 (`--trace-io PMIC`) | from stock code; verified (emulated) |
| 20 | **TURNOFF_REASON is a bit mask.** The stock decodes 0x00 → 1, 0x01 → 9 (overvoltage VBATT), 0x02 → 8 (watchdog max), 0x04 → 7 (watchdog min), 0x08 → 6 (by register), 0x10 → 5 (undervoltage REG1), 0x20 → 4 (REG2A), 0x40 → 3 (REG3); with several bits set, bit 3 → 6, else → 2 (undervoltage VBATT). FW89 decodes the same (`pmic_turnoff_decode()`, `test_pmic_info`). | el71, s75 | EL71 PASIC_ReadTurnoffReason A04FD4E8 (case 4 of the handler); S75 v47 A0261850–A026190C | from stock code |
| 21 | The owner's S75 read TURNOFF_REASON **0x4a**, **0x0a**, **0x12**, **0x08**, **0x0a** and **0x08** at the start of six FW89 runs (bits 6, 3, 1; 3, 1; 4, 1; 3; 3, 1; 3). The stock decodes them as "by register", "by register", "undervoltage VBATT", "by register", "by register" and "by register" (fact 20; the old payload printed 0x08 as code 8, "watchdog max", which is the raw-as-code misreading this fact replaces). Each run before them ended with FW89 at `ui -110`; how is not recorded for all (battery pulls, the phone switching itself off). In RAM boot FW89 can't write POWER on the S75 (it isn't on the allow-list), so a bit 3 after such a session is not an FW89 POWEROFF; what sets it is open, as is whether the register collects bits until it is read. Since H1 `fw89 power-info` reads it again (`now=`). | s75 | owner's logs 2026-12-06 ([s75-hardware-run-1.md](s75-hardware-run-1.md)); `hal/src/pmic/pmic_allow.c` (no 0x0E for the S75) | verified (hardware: values); meaning open |
| 22 | **The owner's S68 (v31, RAM boot, payload e87b5ca) switched itself off** about 20 s into a MIDlet run after Chess Master had been force-stopped: no log line, no `wdt:` line. The next start read **TURNOFF_REASON 0x10** (`undervoltage-reg1`, fact 20), battery 3898 mV (3882–3904 mV during the session; a new battery). The EL71's first hardware run also started with 0x10 after an unrecorded end ([el71-hardware-run-1.md](el71-hardware-run-1.md)). REG1 is the 2.9V rail ([board-s68.md](board-s68.md) fact 84). What pulled it down is open; fact 23 is the one REG1-related setting in which FW89 differed from the stock. | s68 | owner's log via the coordinator, 2026-12-11 | verified (hardware: value); cause open |
| 23 | **SUPPLY_CONTROL_1 (0x09) = 0xFF at boot** on the stock S68 (v31, 0.2676 s, in the one burst that writes its whole PMIC image: 03, 04, 09, 0B, 06, 07, 08, 0C, 0D, 0E, 12–14, 40–5C) and S75; nothing else to 0x09 in the 42 s traced, and the whole-session traces of [pmic-stock-writes.md](pmic-stock-writes.md) have only 0xFF (S75, S68) and no write at all on the EL71. The bsp names the bits VREG1_MODE (0), VREG2_LEVEL (1–3), VREG3_LEVEL (4–6) and STEPDOWN_MODE (7); what the modes select is not known. The emulator's reset image for ID 0x85 already holds 0xFF (and 0x07 = 0x09, 0x0E = 0x10, the stock's other boot values), so it may be a dump taken after the stock ran; the real power-on value is not known. Before this fact FW89 never wrote 0x09: in RAM boot and in FW89's own images REG1 and the step-down ran in their power-on modes. Since then `pmic_init()` reads it, logs `pmic: SUPPLY_CONTROL_1 0xNN, now 0xff as the stock` and writes 0xFF on the S75 and S68 (allow-listed for those two only); `fw89 power audit` reads it back. | s68, s75 (el71: not written) | trace `emu.py start --device siemens-s68 --flash S68.bin --trace-io PMIC --trace-time` (2026-12-11); `test/emu/ramboot_test.py` `check_supply_control()` | verified (emulated); the power-on value on hardware pending |

## Power audit: stock idle and FW89 (EL71)

Every PMIC regulator and power pin at idle (screen on, radio on, no call): the stock from its
traces ([pmic-stock-writes.md](pmic-stock-writes.md) S-EL71 and S-RF, [board-el71.md](board-el71.md)
fact 63, [gsm-l1-rf.md](gsm-l1-rf.md) facts 2–3, [clocks.md](clocks.md) fact 18), FW89 from
`fw89 power audit` on the flashed debug image in the emulator (built-in cell, no SIM, radio on,
backlight timed out; 2026-12-11) and, for RAM boot, from the code (`hal/pmic_audio`). Loads from
the schematic ([board-el71.md](board-el71.md)).

| What | Feeds | Stock idle | FW89 idle | Note |
|---|---|---|---|---|
| SUPPLY_ENABLE_1 (0x06) | VREG1 2.9 V, VSIM A/B, VAUDREGA (headset amp) | 0x1D | RAM boot 0x1D; flashed 0x3F | flashed builds add audio by read-modify-write from the reset value 0x2F, keeping VREG2B and VAUDREGB on; both have no load (board-el71.md fact 65) |
| SUPPLY_ENABLE_2 (0x07) | vibra supply, VREGUSB, VBOOST, VLPREG | 0x09 | 0x09 (reset value, not written) | same |
| VIBRA (0x47) | vibra drive | 0x00 | 0x00 (not written) | same |
| RF_ENABLE (0x08) | VRF1, VRF2 (transceiver) | 0x03 from 1.27 s, with or without a network | 0x03 while layer 1 runs | same; the PA's own switching is in the TPU windows, and FW89 publishes no transmit window in receive-only (G6) |
| RF_VOLTAGE (0x0B) | VRF levels | 0x1A | 0x1A while layer 1 runs | same |
| SUPPLY_MODE (0x0A) | regulator modes | 0x06 | 0x06 | same |
| SUPPLY_CONTROL_1 (0x09) | VREG levels | 0xFF (reset) | 0xFF | same |
| LIGHT_PWM1 (0x12) | display and slider-key light | fades up to 0x40 (64) | level 1 = 8, level 5 = 64 (of 80) | FW89 at the owner's level 1 draws less than the stock |
| LIGHT_PWM2 (0x13) | base keypad light | 0x40 lit | 0x00 | FW89 lower (keypad light not driven) |
| LIGHT_CONTROL (0x14), LIGHT_ENABLE (0x0C) | VBOOST (EXTBOOST_EN) | 0x3E / 0x05 lit | 0x3E / 0x05 lit | same |
| CHARGE_CONTROL (0x10) | charger | 0x08 | 0x00 (bit 3 cleared, D34) | no current without a charger |
| MONO_CONTROL, STEREO_CONTROL, DAC (0x42, 0x43, 0x52) | loudspeaker and headset amplifiers | 0x00 / 0x04 at idle | 0x00 at idle | same |
| LED_FL_OFF, LED_FL_EN, LED_FL_TRIG, LIGHT_PWM3 | flash LED, slider LED | output low | output low | same |
| PM_CHARGE_UC | charger | low | low | same |
| PM_RF2_EN | RF | high | high while layer 1 runs | same |
| MMC_VCC_EN | card supply | on with a card | on (high in the emulator) | card idle current only |
| CPU | | 6.5 MHz 84 % of the time, between frame interrupts | 6.5 MHz 96 % of the time, layer 1 idle (no SIM) | the emulator's share; on hardware `cpu-info` in the audit |

**Result:** nothing FW89 leaves on draws a load the stock doesn't: no supply, light, amplifier or
pin is on that the stock has off, except two regulators without a load in flashed builds. The
owner's fast fall (battery.md fact 24) is the gauge reading sag as charge
([../powerd.md](../powerd.md), "Battery gauge").

## Switching off

Both stock firmwares switch off the same way (facts 9–11): SUPPLY_ENABLE_1 = 0x0D, PM_CHARGE_UC
low, the POWEROFF request, and the 112.5 ms watchdog loop when the request fails or the phone is
still alive. `power_off()` (`platform/power/power.c`), called by the UI's shutdown screen
(`ui_port_switch_off()`, after `sync()`) and by `fw89 poweroff`, does this on both phones:

1. Stop PCM if it plays; DSP standby (`dsp_power_down()`, PW_DOWN).
2. SUPPLY_ENABLE_1 = 0x0D (facts 13, 14).
3. Backlight off; panel to sleep.
4. PM_CHARGE_UC low ([charging.md](charging.md) fact 18).
5. POWER \|= POWEROFF (facts 9, 10, 13).
6. IRQs masked. If step 5 failed, toggle PM_WADOG whenever more than 112.5 ms have passed, as the
   stock's wrapper does (fact 10, the S75 trace). If it succeeded, one toggle if 450 ms have
   passed (fact 11), then the same loop: the stock reaches it 0.74 s later through a fatal exit
   in the emulator (fact 13); FW89 enters it at once.

Step 6 breaks the watchdog's minimum window on purpose ([watchdog.md](watchdog.md) fact 18): if
the PMIC didn't act on POWEROFF it switches off with turn-off reason 7 (watchdog minimum)
instead of 6 (by register). The next `fw89 power-info` (or the start log) tells which one acted.
`test/emu/power_test.py` checks every PMIC and GPIO write of steps 2–6 in the trace on both
phones; the emulator doesn't switch off (D13).

## Charger

See [charging.md](charging.md). `pmic_charger()` returns "present" or "absent" from the stock's
charger detection (charging.md facts 6–9), and "unknown" only if the PMIC didn't answer.

## Open questions

- Whether the D1094 switches off on POWEROFF at once (the first hardware switch-off answers it:
  bit 3, or bit 2, at the next start, T7.4).
- What TURNOFF_REASON's bits record over several power cycles, and what set bit 3 ("by
  register") after sessions in which FW89 couldn't write POWER (fact 21).
- Why the stock S75's request failed in the emulator, and what took it 30 s to reach it (fact
  14); fact 10's flag.
- What SUPPLY_ENABLE_1 = 0x0D at switch-off is for beyond switching audio regulator A off: the
  stock writes the same value at start (fact 4). FW89 doesn't copy the pins-to-rest writes of
  facts 13–14 (key-click registers, LED and UART pins): they come from the fatal-exit path, not
  the switch-off.
- The charger questions are in [charging.md](charging.md).
