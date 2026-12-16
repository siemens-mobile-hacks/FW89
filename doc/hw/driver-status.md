# Driver status per phone against the stock (2026-12-15)

Per supported phone (EL71, E71, S75, S68) and area: what the stock does, what FW89 does, the
gap, and how each statement is known. Written at the end of the charging/Bluetooth driver pass;
the facts are in the pages named in each row, with their addresses. Nothing here was run on
hardware: every "verified" below means verified from stock code, stock bytes or a stock trace in
the emulator, and "tested" means an emulator or host test of FW89.

Labels: **stock-verified** (read from the stock's code, bytes or trace, with addresses),
**inferred** (a conclusion from matching code or a schematic, not read in that phone's stock),
**open** (not investigated).

## Status

| Area | EL71 | E71 | S75 | S68 |
|---|---|---|---|---|
| Charging: state machine, tables | enabled; stock-verified, emulator-tested; the per-phone form is `boards/el71.toml` `[charging]` | enabled; the stock is the EL71's code and tables (charging.md fact 61); `boards/e71.toml` | enabled; tables byte-identical, machine and paths the EL71's (facts 62, 63, 68); emulator-tested; `boards/s75.toml` | as the S75; `boards/s68.toml` |
| Charging: request → code → CHARGE_CONTROL | clear, then set (facts 16, 48) | as the EL71 (fact 61) | one write of the value (facts 64–66); emulator-tested | as the S75 (S68v52 A01B57C8) |
| Charging: PMIC event → charger class, stepped path | stock-verified (facts 7, 8, 45) | as the EL71 | **stock-verified (fact 68)**: the same events, states and class chain; only the message ids differ (S75 +6993 = EL71); the stepped path is instruction for instruction the EL71's. FW89's EL71 implementation stands. Not seen on a bus | as the S75 (A0189DE8, A0189F08, A0313FE0, A022C4F8: the same tables) |
| Bluetooth: chip, pins, transport | BRF6150 on USART1, H4 115200; hardware-verified (bluetooth.md) | the EL71's sequence; start traced in the stock (board-e71.md fact 8); no emulator model | the EL71's sequence: **the stock's code for it is the EL71's** (driver, pin set-up, USART1 init, vendor-init sender: bluetooth.md), but **the stock's trigger is not known** (board-s75.md fact 116); so: sequence stock-verified, timing/trigger inferred; untested | as the S75 (board-s68.md fact 133) |
| Bluetooth: service, name | `FW89 EL71` | `FW89 E71` | `FW89 S75`; host-tested only | `FW89 S68`; host-tested only |
| PMIC start-up image by type | stock-verified (pmic.md facts 25–35) | unknown identification: traced (board-e71.md fact 11, fixed); **types 0–5: the E71v45's own, stock-verified** (board-e71.md fact 12): the EL71's image except RF_ENABLE 0x20 for types 0 and 1, which FW89 doesn't reproduce | stock-verified (pmic.md fact 36) | stock-verified (fact 36) |
| Display controller, panel | stock-verified (display.md; strap's type 3, D102) | the EL71's panel and driver; first hardware run lit the screen (board-e71.md fact 3) | W2182, stock-verified (w2182.md) | L2F50333T; stock-verified (board-s68.md) — **not re-investigated in this pass** |
| Display backlight | stock sequence (display.md fact 34) | SUPPLY_ENABLE_2 VBOOST sequence, traced (board-e71.md fact 2) | stock sequence with the flash-LED guard (D46) | the EL71's boost gate (board-s68.md facts 52–54) |
| Keypad backlight (LIGHT_PWM2) | follows the display's value on every phone (2026-12-15, `hal/src/light/light.c`): written with LIGHT_PWM1 in the stock's on sequence (display.md fact 34), at every level change and at off; no fade. Host-tested (`hal.test_light_*`, `test/hal/suites/light.c`); the emulator keeps the registers but not the light, so untested as light. | same | same | same (board-s68.md fact 51, fact 14's stock values) |
| Other peripherals | not re-investigated | FM radio not implemented (board-e71.md); serial port needs `SERIAL_EN` (EL71 fact 58, not re-checked) | not re-investigated | second flash die on the owner's phone: emulator gap (2026-12-10-s68-flash-second-die.md) |

## Charging and Bluetooth per phone, in one table

| Phone | Stock charging (addresses) | Stock Bluetooth start | FW89 now |
|---|---|---|---|
| EL71 | facts 15–51: `PASIC_SetChargeCurrent` A04FB884, the machine A01A694C, rows A01DD108, records A01D938C, profile A01D9580 | traced (bluetooth.md): GPIO 61 ALT1, `CLK32K_EN`, PMIC 0x58 = 02/06, USART1 115200 | charges; Bluetooth works on hardware |
| E71 | the EL71's code: `PASIC_SetChargeCurrent` A04F60DC, the machine A01A6B08, rows A01E7FE0, records A01E2D54, profile A01E2F48 | traced at 2.41 s (board-e71.md fact 8) | charges (emulator-tested); Bluetooth starts, no controller in the emulator, untried on hardware |
| S75 | S75v47: `PASIC_SetChargeCurrent` A01F2E14, transfer A0262060, code mapping A01C9A50, rows A041A60C, records A03F7304, profile A03F74F8; the machine's functions by fact 63 | **not seen** (40 s, `--gsm off`): only `pasic_init`'s 0x58 = 02 | charges with the one-write form (emulator-tested); Bluetooth with the EL71's sequence, untested |
| S68 | S68v52: `PASIC_SetChargeCurrent` A01B57C8, rows A03E2A0C, records A03BD3AC, profile A03BD5A0; the machine's functions by fact 63 | **not seen** (12 s off, 25 s on the cell) | as the S75 |

## What was run (2026-12-15, worktree `drivers`, branch `drivers-charging-bt`)

- `python3 tools/fw89.py build --board <el71|e71|s75|s68> --debug`: all four built (`el71 done in
  282 s`, `e71 168 s`, `s75 170 s`, `s68 118 s`), with `PATH=/workspace/FW89/.venv/bin:$PATH` and
  the four `FW89_FULLFLASH_*` set to the clean fullflashes.
- `python3 scripts/lint.py`: `3058 files, no violations`.
- Host (`cmake -S test/host -B build/host && ctest`): `hal.test_bluetooth_uart_sgold2-240x320`,
  `hal.test_bluetooth_uart_sgold2-132x176`, `platform.test_charger_{el71,e71,s75,s68}`,
  `hal.test_pmic_types_{el71,e71,s75,s68}`, `bluetooth.controller`, `tools.test_ramboot` pass.
  182 of 189 pass; the seven that fail are not from this pass: `fw89img.board` (the EXIT region's
  kind), `hal.test_board_match_sgold2-240x320` (expects `none` for the E71's 0089:887E that
  `boards/e71.toml` accepts since 8d273612), `ui.hello.el71`, `ui.pictures.el71`,
  `ui.hello.s75`, `ui.pictures.s75` (screenshot goldens). All seven fail on unchanged files.
- Emulator (`PMB887X_EMU=/workspace/pmb887x-emu-bt/build/pmb887x-emu`):
  `test/emu/charge_test.py --no-build` PASS on el71, e71, s75, s68 (EL71 and E71:
  CHARGE_CONTROL writes `0x0, 0x0` for code 5 and `0x0, 0x83` for code 4; S75 and S68: `0x0`
  and `0x83`); `test/emu/power_test.py --no-build` PASS on el71, s75, s68 (the E71 is not one of
  its boards). Stock traces: S75v52 40 s, S68v52 12 s and 25 s, E71v45 4 s
  (`--trace-io USART1,PMIC,GPIO,CGU --trace-time`).
- Not run: `test/emu/bluetooth_test.py` (needs BlueZ `btvirt`), the full `scripts/check.sh`, any
  hardware.

## Remaining work

1. ~~S75 and S68, the two undecoded paths~~: done 2026-12-15 evening (`drivers-2`), charging.md fact 68. What stays: the S75v52 and S68v52 on_message and class-choice code were taken from the S75v47's by `locate.py` counts (A018A23C 91 of 96, A01F46B0 270 of 286, A016D644 297 of 330); the functions are named in the analysed `S68v52` project too (`acc_*`, `charge_regulator_stepped` at A01C45D4), so a decompile there would make that direct.
   `acc_phy_power_pmic_event` (S75v47 A01C95F8) and the message layout of
   `acc_phy_power_on_message` (A01C9718) for the PMIC event → accessory state → charger class
   path (facts 7, 8, 45 on the EL71), and the stepped path (S75v47 A01FF48C, S68v52 A01C45C4).
   A Ghidra program with these functions analysed is needed (the S75v47 project has none there;
   this pass read them as objdump disassembly of the raw bytes). If a difference turns up,
   `services/powerd/src/charge.c` or `platform/power/charger.c` changes for those phones.
2. **A stock trace with a charger** for the S75 and S68, to see the one write of fact 66 on the
   bus (needs the emulator's charger model, emu-gaps/2026-12-14-charging-supervision.md).
3. **The S75's and S68's Bluetooth start in the stock:** what calls `bt_uart_start` (S75v47 A021ED84) there. The driver and the init are the EL71's (bluetooth.md); on the EL71 the init is reached only through pointers loaded inside its own module (EL71 A05349E0, A0534AB0; S75v47 A021EF54, A021F024), never by a `bl` or a literal to its entry, so the caller chain runs through the BT stack's dispatch. An 80 s S75v52 run on a cell with the desktop charger and keys did not start it (emu gap). Next: the analysed projects' xrefs from A021EF54/A021F024 upwards, or the emulator with a BRF6150 on these boards and the stock's Bluetooth menu reached by keys (emu-gaps/2026-12-15-s75-s68-no-brf6150.md).
   controller (a setting in its FFS, a menu, an accessory), trace it (`--trace-io
   USART1,PMIC,GPIO,CGU`), and compare with the EL71's sequence FW89 uses; in particular the
   IrDA transceiver's `IR_SEL` (GPIO 55) on the S75. Needs the emulator's BRF6150 for these
   boards too ([emu gap](../emu-gaps/2026-12-15-s75-s68-no-brf6150.md)).
4. ~~The E71's PMIC image for types 0–5~~: done, board-e71.md fact 12 (the EL71's image; RF_ENABLE 0x20 for types 0 and 1 not reproduced by FW89, no per-type RF_ENABLE in the overlay). Open: which identification a physical E71 answers; `sli_init` (A051A868) not read.
   against the E71v45 stock (its `pasic_init` A04F4D5C, `pasic_init_registers` A057B9F0, the
   identification decode in the completion A057C26C). The emulator's E71 answers an unknown
   identification only.
5. ~~Keypad backlight~~ done 2026-12-15 (`drivers-2`): LIGHT_PWM2 follows LIGHT_PWM1 on all four phones; the fade (fact 35) is still not done, and the light itself is seen only on hardware.
   `hal_light_display()` would write 0x13 with 0x12, and the on/off sequences and the light tests
   (host `hal.test_light_*`, the emulator's brightness checks) with it.
6. ~~Per-phone charging parameters in the board overlays~~: done (`[charging]` in the four overlays, `charge_enabled` / `charge_single_write` in the board descriptor); the state machine's thresholds are still shared in `services/powerd/src/charge.c`, as the stocks' tables are byte-identical.
   `charge_stock[]` in `platform/power/charger.c` belongs in `boards/<b>.toml`.
7. **On hardware, with the owner (D98, "First charge on hardware"):** a first attended charge on
   the E71, S75 and S68; Bluetooth on the E71, S75 and S68.
8. **Not investigated in this pass:** display controller and panel init, memory card, USB,
   serial, FM, vibra and the S68's second flash die beyond what their pages already say.

## Tools and other material

The tools of this pass are in `tools/re/`: `ghidra_facts.sh` with `ghidra/Facts.java` (read-only
queries, `funcs`, `decomp`, `disasm`, `bytes`, `xrefs`, `find`, against an existing project under
`/workspace/ghidra-projects/`, `-noanalysis -readOnly`), and the raw-byte searches over the
stocks' fullflashes `ff_find.py`, `locate.py`, `arm_scan.py`, `arm_xref.py` and the objdump
wrapper `dis.sh`. Each prints its usage.

The Ghidra projects are under `/workspace/ghidra-projects/`, not in the repository: `es89/EL71` (the GhidraMCP
server), `S75v47` (program `/rSIEMENS_S75_v47_clean.bin`, auto-analysed 2026-12-15 evening, 803 s:
the charger and Bluetooth functions are named there), `S68v52` (program `/S68v52.bin`, imported and
analysed 2026-12-15 evening), `S75-w2182diag`. `tools/re/ghidra_rename.sh` names functions in a
project and saves it. The stock traces were not kept: they
are reproduced with the emulator's `--trace-io ... --trace-time` ([charging.md](charging.md),
[bluetooth.md](bluetooth.md), [../emu-gaps/2026-12-15-s75-s68-no-brf6150.md](../emu-gaps/2026-12-15-s75-s68-no-brf6150.md)),
and the facts they gave are in the tables above.
