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
(`fullflashes-untracked/M75.bin`, 81f0bdcb4d5c9bf3), the owner's Cingular S66 (c965c3c0dee4e2fe).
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
| 6 | **Interlocks and rest states** (unchanged facts, now board data): on the S75 VBOOST also feeds the flash LED, switched by the W2182's GPIO3, so the boost starts only while the chip holds it off (D46, [board-s75.md](board-s75.md) facts 45-47); on the EL71 and E71 LED_FL_EN, LED_FL_TRIG and LIGHT_PWM3 are output low before the boost ([board-el71.md](board-el71.md) fact 63), on the S68 LED_FL_TRIG and LIGHT_PWM3 ([board-s68.md](board-s68.md) fact 13). LED_FL_OFF (GPIO 43) is output low on every SGOLD2 board (the LED2 gate, [display.md](display.md) fact 37). | el71, e71, s75, s68 | as cited | from stock code (trace) |
| 7 | The clean M65v58 doesn't reach its light-on in the emulator (12 = 10, 13 = 08 and a black screen, [sgold-stock.md](sgold-stock.md)); the alternate M65 that boots isn't in the local folders. The M65 is taken as fact 3 like its R65 siblings. | m65 | trace | inference |

## What FW89 does

| Board | Path (data) | Before 2026-12-16 | Now |
|---|---|---|---|
| el71, s75, s68 | led2 | fact 1 by `fw89_board_is()` | fact 1 from `[light] boost = "led2"` |
| e71 | vboost | fact 3 by `fw89_board_is(E71)` | fact 3 from `[light] boost = "vboost"` |
| s66 | vboost | fact 3 in the RAM build only; flash builds without 07 = 0D (dark) | fact 3 in every build |
| s65, cx65, cx70, m65, c75, me75, sk65 | vboost | 12 = 40, 14 = 20 only: no 07 = 0D, no keypad (dark on hardware, as the S66 without 07 = 0D) | fact 3 |
| cx75, m75 | vboost | 14 = 38, 12 only: no 07 = 0D | fact 3, master by fact 4 |

On the SGOLD, 07 is written only while it reads back the stock's 09 or 0D, the identification
must be a type 0 D1094 (FC or 94), and every transfer goes through the polling transfer proven on
the S66 handset. The RAM build's idle light-off and wake follow on every SGOLD board whose light
came on, not only the S66.

Tests: `test/host/hal/test_light.c` (each SGOLD2 board, plus the other path from a swapped
descriptor); `test/emu/sgold_shell.py` checks every model's log and its PMIC trace with
`stock_light.classify` (fact 3 path, level, master, keypad); `tools/re/stock_light.py --check`
compares the board data with each stock's own run.

## Open questions

- Whether some SGOLD board revisions carry an external step-up instead (no stock has a second
  path; [pmic.md](pmic.md) fact 32's mask is dead code on the SGOLD2).
- Whether asserting both enables would be harmless on either wiring (the E71's LED2 is
  unconnected; the EL71's BOOST_OUT wiring isn't read from the schematic yet). FW89 asserts only
  the board's one.
