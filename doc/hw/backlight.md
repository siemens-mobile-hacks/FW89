# Backlight path per phone

## Summary

Every supported phone lights its display and keypad through the D1094's sinks (LIGHT_PWM1 the
display, LIGHT_PWM2 the keypad, same level), with the LED anodes on VBOOST. What differs is how
VBOOST is switched: the PMIC's LED2 output enabling an external step-up (LIGHT_CONTROL bit 2,
EXTBOOST_EN of an LM2733) on the EL71, S75 and S68, or the PMIC's own step-up (SUPPLY_ENABLE_2 bit
2, VBOOST_EN) on the E71 and every SGOLD phone. No stock detects it at run time: the EL71 and E71
stocks share one handler and pick the path by a per-build constant. So the path is board data
(`boards/<board>.toml` `[light]`, boardgen's R65 boards), and FW89 has both paths in one driver per
chip family: a board revision or a modified board with the other wiring needs only its data.
`tools/re/stock_light.py --check` boots each stock and fails when the board data disagrees.

Inputs: the clean dumps of `/workspace/fullflashes/clean-fullflashes` (EL71v45, E71v45, S75v52,
S68v52, S66v34, S65v58, CX65v50, CX70v56, C75v24, ME75v22, CX75v25, SK65v50), the alternate M75
(81f0bdcb4d5c9bf3), the Cingular S66 (c965c3c0dee4e2fe).
Traces: `emu.py start --device siemens-<phone> --flash <copy> --sim none --trace-io PMIC
--trace-time`, 45 s, pmb887x-emu build-fresh, 2026-12-16.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **External step-up on LED2.** Start: 0C = 07, 14 = 3A (S75, S68 also 12 = 13 = 00 between). On: 12 = level, 0C = 07, 14 = 3E (LED2 = EXTBOOST_EN), 0C = 05, 13 = level. Off (end of the fade): 14 = 3A, 12 = 00, 13 = 00. 07 stays 09. | el71, s75, s68 | traces, first light-on EL71 2.10 s, S75 1.83 s, S68 (same order); [display.md](display.md) facts 33-35 | from stock code (trace) |
| 2 | **The EL71 and E71 stocks carry both paths in one handler**, `PASIC_SetVoltage` case 0xE (VBOOST): a selector byte chooses register 0x14 (selector 1) or 0x07 (selector 0), bit 2, mask FB. Nothing writes the selector; it is initialised data. Read in the emulator: EL71 1 ([pmic.md](pmic.md) fact 27), E71 **0** (gdb, stopped at A04F5A04: A8D9E85C = 00 00 07 04). So each build fixes its path; the hardware ID is not consulted. | el71, e71 | EL71 Ghidra /es89/EL71 A04FB198-A04FB250 (selector A8D9E6E9; table entry from `PASIC_SetVoltage` A04FB3E4); E71v45 the same code at A04F59F0 (selector A8D9E85D); `light_vboost_on` A0519314 (LIGHT_CONTROL, then VBOOST on), `light_vboost_off` A051947C | from stock code; selector values verified (emulated) |
| 3 | **PMIC step-up (VBOOST_EN).** Start: 07 = 09, 0C = 06 (E71 07), 12 = 13 = 14 = 00. On: 14 = master once (SGOLD; the E71 writes 14 only at start), 07 = 0D, 12 = level, 13 = level (E71: 0C = 07, 07 = 0D, 0C = 05, 12, 13). Off (end of the fade): 13 = 00, 12 = 00, 07 = 09. | e71, s66, s65, cx65, cx70, c75, me75, cx75, m75, sk65 | traces: first light-on E71 2.0 s, S66 1.066 s, S65 0.991 s, CX75 2.04 s, M75 1.65 s, SK65 1.14 s; [board-e71.md](board-e71.md) fact 2, [pmic-stock-writes.md](pmic-stock-writes.md) "S66 diagnostic light subset" | from stock code (trace) |
| 4 | LIGHT_CONTROL's master value on the SGOLD is 20 with PMIC identification FC (revision 15) and 38 with 94 (revision 2, CX75, M75): the rule of the SGOLD2 stocks' mask, type 0 with revision 9 or 15 → 20, else 38 ([pmic.md](pmic.md) facts 16, 32). | SGOLD | traces of fact 3 with the emulator's PMIC IDs | from stock code (trace); rule: inference |
| 5 | The stock's start-up level is 40 (then the user's 50) on every phone but the M75, which ramps PWM1 and PWM2 together to 24. The keypad sink follows the display's level on every stock; the SK65 starts it later (13 = 50 after 12 = 50). | all | traces | from stock code (trace) |
| 6 | **Interlocks and rest states** (board data): on the S75 VBOOST also feeds the flash LED, switched by the W2182's GPIO3, so the boost starts only while the chip holds it off (D46, [board-s75.md](board-s75.md) facts 45-47); on the EL71 and E71 LED_FL_EN, LED_FL_TRIG and LIGHT_PWM3 are output low before the boost ([board-el71.md](board-el71.md) fact 63), on the S68 LED_FL_TRIG and LIGHT_PWM3 ([board-s68.md](board-s68.md) fact 13). LED_FL_OFF (GPIO 43) is output low on every SGOLD2 board (the LED2 gate, [display.md](display.md) fact 37). | el71, e71, s75, s68 | as cited | from stock code (trace) |
| 7 | The clean M65v58 doesn't reach its light-on in the emulator (12 = 10, 13 = 08 and a black screen, [sgold-stock.md](sgold-stock.md)); the alternate M65 that boots wasn't available. The M65 is taken as fact 3 like its R65 siblings. | m65 | trace | inference |
| 8 | **The S66 stock's code path.** The light service has four units; `illu_unit_config` gives unit 0 (display) and unit 1 (keypad) path 1 with one channel each and units 2, 3 type 4 (unused), from constants in the code, not from EEPROM; `illu_unit_channel` maps unit 0 to PMIC channel 1 and unit 1 to channel 2. `illu_init` opens each unit's channels through `illu_open_channel`, which for path 1 sets LIGHT_CONTROL's master (`PASIC_SetLightMaster`: bits 3-5 cleared, then 20 for a type 0 revision 9 or 15 or a type 1 below 8, else 38; off clears them). `illu_set_channel` path 1 calls `PASIC_SetLightPWM`: channel 1 writes 12, channel 2 writes 13, with level = percent x 0x50 / 100 (percent at most 100). Path 0 of both is a baseband timer channel (a duty of 0-100 on a registered channel, A10A2A34 / A10A3CA0), which the S66 build never selects: no GPIO, baseband PWM or Epson bridge register takes part. VBOOST is `PASIC_SetVoltage` case 0xE, the EL71/E71 handler (fact 2): selector byte A847B09C (literal A1007790) 1 → register 14, else 07, bit 2; the S66 writes 07, so its selector is 0. Every write goes through `pasic_write_reg` (device 31, "Power ASIC buffer full") and `i2c_post` to the "i2c_queue" served by `i2c_task`. | s66 | Ghidra S66 s66.bin (Cingular S66, c965c3c0): `illu_init` A137AE70, `illu_unit_config` A0B309C0, `illu_unit_channel` A0B30A1C, `illu_open_channel` A0C5C5B4, `illu_set_channel` A0C5C760 (callers A096BF54, A096C0B0, A096C2B8), `PASIC_SetLightPWM` A1007B1C, `PASIC_SetLightMaster` A1007BE0, `PASIC_SetVoltage` A1006D40 (case 0xE), `pasic_write_reg` A10BEB70, `i2c_post` A1547588, `i2c_task` A1547100, `i2c_queue_init` A154745C; callers confirmed with gdb on a copy of the kit's S66 dump (ef21751c, the clean S66v34's bytes; the same code as s66.bin at every address cited) (return addresses A1007524 for 07, A1007BC8 for 12/13, A1007C9C for 14, all posting through A10BEC98) | from stock code; path selection verified (emulated) |
| 9 | **The S66 stock's timeout and fade.** In the emulator with no keys: 14 = 20 at 0.767 s, 07 = 0D, 12 = 13 = 40 at 1.066 s, 50 at 1.787 s; 15.0 s later (16.809 s) both sinks fall one count every 27.7 ms (12 then 13 each step) to 00 at 19.689 s, then 07 = 09 at 19.717 s. | s66 | trace `--trace-io PMIC --trace-time`, a copy of the kit's S66 dump (ef21751c), 2026-12-17 | from stock code (trace) |
| 10 | **Brightness setting and full scale.** The S66 stock's Display settings, Illumination slider moves in 10 % steps. Each step writes 12 then 13, nothing else, at percent x 0x50 / 100 (fact 8): from the start-up 100 % = 50 down, 90 % = 48, 80 % = 40, 70 % = 38, 60 % = 30, 50 % = 28, 40 % = 20, 30 % = 18, 20 % = 10, 10 % = 08. At 0 % it writes 12 = 00, 13 = 00, 07 = 09. The light task's message handler `light_task_msg` sets a unit's level at once (message 2) or ramps it (message 1, then the ramp ticks as messages 10 + n). The fade of fact 9 is that ramp, also 12 then 13 per step. Full scale is 0x50 in every SGOLD stock: the clamp to 100 % followed by `mov r2, #0x50` and the multiply (`cmp r1, #100`; `bgt`; `mov r2, #scale`; `mul`) is at C65 A1153A30, CX65 A12361EC, CX70 A1164CB8, CX75 v13 and v25 A0A8F2A8, E71 A04F6340, EL71 A04FBAE8, M65 A1236A9C, M75 v25 A0A8E464 (the alternate M75 A0A8AA70), ME75 A07DFAE4, S65 A1258F34, S66 A1007B48, S68 A01B5A2C, S75 and SL75 A01F3180, SK65 A0974B6C, SL65 A123F094, C75 A07DFE0C, and with the same bytes in the C72, C81, CF75 and M81 stocks. | sgold, sgold2 | S66: UI driven in the emulator with `--sim virtual`, trace `--trace-io PMIC --trace-time` on a copy of the kit's S66 dump (ef21751c), 2026-12-17; Ghidra S66 s66.bin `light_task_msg` A096BE34, `PASIC_SetLightPWM` A1007B1C; byte pattern in the clean dumps | from stock code; steps verified (emulated) |
| 11 | **The S65 stock matches.** `stock_light.py --check` on S65v58, the S65 sw50 dump and a 2005-11 S65 dump: fact 3's path, master 20, keypad following (the third one starts at its user's level 01). Its switch-off leaves the light at its level, as the S66's does ([pmic-stock-writes.md](pmic-stock-writes.md), "SGOLD user-requested switch-off"). The S65 and S66 board files differ only in the band strap of the hardware ID (323, 333) and the audio script. | s65 | emulator 2f6ddc8e, 2026-12-17 | verified (emulated) |
| 12 | **The keypad's light under a closed slider.** The EL71 stock switches the keypad's unit off when the slider closes and keeps it off until it opens ([keypad.md](keypad.md) fact 21); the display's stays as it was. FW89 writes 13 = 00 at once instead of fading it (`hal_light_keypad()`). The SL65 likewise ([sl65-slider.md](sl65-slider.md) fact 15, `hal_sgold_light_keypad()`). | el71 | Ghidra /EL71 `Kbd_UpdateLightOnKeyEvent` A08DD0D6 | from stock code |
| 13 | **The boost settles before it is loaded.** `light_boost_power_up` sleeps 2 ticks (5–9 ms) between switching the boost on and LIGHT_ENABLE = 05. With hardware ID 0x2D (E71) `light_set_level` sleeps 2 more ticks before the first level. The S68v52 contains both timings and takes the single-wait path with hardware ID 0x24. | el71, e71, s68 | Ghidra EL71 A0519314, A051956C; S68v52 wait at A01CD4EC–A01CD4F0, hardware ID branch at A01CD698–A01CD6A0 | from stock code |
| 14 | **The level can follow the battery's voltage** (`Illumination_GetBatteryCompensatedLevel` A04BD538). EELITE block 0x8D (`Illumination_LoadEepromScaling` A04BDBF8, 20 bytes) has five percentages for each light group: bytes 0–4 the display, 5–9 the keypad, 10–14 the third light; for 3500, 3900, 4300, 4700 and 5100 mV (A0808FFC), linear between them, the end values outside, at most 100. A group with a value other than 100 has it applied to every level set (level · percent / 100) and again when the voltage has moved a 10 mV step. In the dumps at hand (171 different) every group of the EL71, E71, S75 and S68 is 100 %; the CX65 and CX70 scale only the third light, an M65 the keypad and the third light. | el71 | the functions; `tools/re/eelite_dump.py` over the dumps | from stock code; verified (fullflash bytes) |
| 15 | **The SGOLD stocks have fact 14's code and voltages.** S66v34: `Illumination_GetBatteryCompensatedLevel` A137A92C, the voltages 3500, 3900, 4300, 4700 and 5100 mV at A09B5DE8, `Illumination_LoadEepromScaling` A137ADB4, `Illumination_UpdateBatteryCompensation` A137B0C8. The other 15 stocks have the three functions with 108 of 116, 90 of 94 and 104 of 106 halfwords equal. Unit 1, the keypad, is PMIC register 13 (fact 8); the third light is a unit these phones don't use. Block 0x8D is in the clean dumps of the CX65, CX70, C75, CF75, ME75 (only the third light scaled) and M65 (keypad 100, 60, 44, 33, 26 %, the third light the same); the other ten have none, which means 100 %. So of these dumps only the M65's keypad changes. | all SGOLD | Ghidra S66; `tools/re/locate.py` and `tools/re/eelite_dump.py` over the clean dumps | from stock code; verified (fullflash bytes) |
| 16 | **The S68v52 light sequence.** `hwdet_get_vboost_topology` returns a fixed 1, which PMIC startup stores as the VBOOST selector. `PASIC_SetVoltage` case 0xE then switches LIGHT_CONTROL bit 2. The first nonzero display level goes to PWM1 before boost startup. Around the boost enable and the wait of fact 13, `PASIC_SetLightControl` sets and clears LIGHT_ENABLE bit 1, preserving bits 0 and 2. The keypad level follows in PWM2. `light_set_level` checks for all levels zero and asks `light_vboost_off` to clear the boost before writing the final zero duty. | s68 | Ghidra S68v52 `hwdet_get_vboost_topology` A0210A54; startup selector write A01B4780, byte A8D1F2BC; `PASIC_SetVoltage` A01B4A90; `PASIC_SetLightControl` A01B5580; `PASIC_SetLight` A01B59C8; `light_boost_power_up` A01CD3F8, `light_vboost_off` A01CD560, `light_set_level` A01CD650 | from stock code and fact 1's trace |
| 17 | **The S68v52 fade cadence.** The stock divides the requested fade time into nominal 28 ms intervals and accumulates a fractional level increment for each light group. The timer is rearmed after each step for six 4.615 ms ticks (27.7 ms). A changed whole-percent level goes through `Illumination_ApplyLevel` to the channel's PWM. | s68 | Ghidra S68v52 `Illumination_CalcFadeStep` A01D3ECC, `Illumination_HandleMessage` A01D3B8C, timer rearm A01D3E70–A01D3E7C, `Illumination_ApplyLevel` A01D3AF0 | from stock code |

The torch is a third user of VBOOST on the EL71, S75, SL75 and M81: the stock keeps the boost running
for it when the backlight goes off ([flashlight.md](flashlight.md) facts 8, 9, 14).

## What FW89 does

| Board | `[light] boost` | Sequence |
|---|---|---|
| el71, s75, s68 | led2 | fact 1 |
| e71 | vboost | fact 3 |
| s66, s65, cx65, cx70, m65, c75, me75, sk65, cx75, m75 | vboost | fact 3 in every build, LIGHT_CONTROL's master by fact 4 |

**A level that doesn't hold (S75).** The owner's S75 has read 12 back without bit 3 on two starts of the
light: 20 for 28, and 00 for 08, then six times in a row, right after the USB cable came out, with 14 = 3E
as it should be. At 08 the screen stays dark. Why is not known; the stock doesn't read 12 back, and writes
it again at every step of its ramp. FW89 reads it back on the S75 after every level from 08 up: when it is
0 the level goes in again (the boost is up by then), then 10. powerd repeats a failed switch-on five times
at 100 ms, and then at every key.

FW89's switch-off order on the SGOLD2 differs from the stock's: 12 = 00, then the boost off (14, on
the E71 07 = 09), then 13 = 00.

On the SGOLD, 07 is written only while it reads back the stock's 09 or 0D, the identification
must be a type 0 D1094 (FC or 94), and every transfer goes through the polling transfer proven on
the S66 handset. The RAM build's idle light-off and wake follow on every SGOLD board whose light
came on. Without 07 = 0D the display is dark on hardware.

The SGOLD flash image's UI asks powerd to light the screen after the first frame
(`POWERD_REQ_ACTIVITY`, which suppresses the UI's own fallback). The SGOLD powerd runs the same
screen policy as the SGOLD2 one (`services/powerd/src/policy.c`): lit at the first activity, off
after the backlight setting's timeout (default 30 s; the stock's is 15 s, fact 9), the next key
lights it and is swallowed. The brightness setting's five levels are 08, 10, 1C, 28 and 40 on both
sinks (`platform/display/backlight_pwm.h`, the SGOLD2 table on the stock's 0x50 scale, fact 10; top
= the stock's start-up 40; on the CX70 50, its stock's 100 %). At the timeout the policy dims to 08
(the stock's 10 % step) for 5 s, stepping down one count per 28 ms over its last 0.2 s, then
switches off with 12 = 00, 13 = 00, 07 = 09 (fact 9's end). While lit, a level change writes only 12
then 13, as the stock's slider and fade do; from dark the whole sequence of fact 3 runs. The RAM
build keeps its own 15 s idle in the input thread.

From dark FW89 waits 9 ms where the stock waits 2 ticks (fact 13). On the SGOLD2 phones powerd scales
the display's and the keypad's level by fact 14's percentages at each battery reading; a block with a
value above 100 is ignored, and a lit light keeps at least one step. RAM-boot images don't scale.

Tests: `test/host/hal/test_light.c` (each SGOLD2 board, plus the other path from a swapped
descriptor); `test/emu/sgold_light.py` (S66 flash image: each brightness level's 12/13 pair, the
fade 08 to 00 and 07 = 09, the POWER write and the emulator switching off);
`test/emu/sgold_shell.py` checks every model's log and its PMIC trace with `stock_light.classify`
(fact 3 path, level, master, keypad); `tools/re/stock_light.py --check` compares the board data with
each stock's own run.

## Open questions

- Whether some SGOLD board revisions carry an external step-up instead (no stock has a second
  path; [pmic.md](pmic.md) fact 32's mask is dead code on the SGOLD2).
- Whether asserting both enables would be harmless on either wiring (the E71's LED2 is
  unconnected; the EL71's BOOST_OUT wiring isn't read from the schematic yet). FW89 asserts only
  the board's one.
