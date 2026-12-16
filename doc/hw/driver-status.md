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
| Keypad backlight (LIGHT_PWM2) | follows the display's value on every phone (2026-12-15, `hal/src/light/light.c`): written with LIGHT_PWM1 in the stock's on sequence (display.md fact 34), at every level change and at off. Both fade together at timeout (display.md fact 35, doc/powerd.md). Host-tested (`hal.test_light_*`, `test/hal/suites/light.c`); the emulator keeps the registers but not the light, so untested as light. | same | same | same (board-s68.md fact 51, fact 14's stock values) |
| Other peripherals | not re-investigated | FM radio not implemented (board-e71.md); serial port needs `SERIAL_EN` (EL71 fact 58, not re-checked) | not re-investigated | second flash die on the owner's phone: emulator gap (2026-12-10-s68-flash-second-die.md) |

## Charging and Bluetooth per phone, in one table

| Phone | Stock charging (addresses) | Stock Bluetooth start | FW89 now |
|---|---|---|---|
| EL71 | facts 15–51: `PASIC_SetChargeCurrent` A04FB884, the machine A01A694C, rows A01DD108, records A01D938C, profile A01D9580 | traced (bluetooth.md): GPIO 61 ALT1, `CLK32K_EN`, PMIC 0x58 = 02/06, USART1 115200 | charges; Bluetooth works on hardware |
| E71 | the EL71's code: `PASIC_SetChargeCurrent` A04F60DC, the machine A01A6B08, rows A01E7FE0, records A01E2D54, profile A01E2F48 | traced at 2.41 s (board-e71.md fact 8) | charges (emulator-tested); Bluetooth starts, no controller in the emulator, untried on hardware |
| S75 | S75v47: `PASIC_SetChargeCurrent` A01F2E14, transfer A0262060, code mapping A01C9A50, rows A041A60C, records A03F7304, profile A03F74F8; the machine's functions by fact 63 | **not seen** (40 s, `--gsm off`): only `pasic_init`'s 0x58 = 02 | charges with the one-write form (emulator-tested); Bluetooth with the EL71's sequence, untested |
| S68 | S68v52: `PASIC_SetChargeCurrent` A01B57C8, rows A03E2A0C, records A03BD3AC, profile A03BD5A0; the machine's functions by fact 63 | **not seen** (12 s off, 25 s on the cell) | as the S75 |

## What was run (2026-12-15 evening, worktree `drivers2`, branch `drivers-2`)

Earlier pass (worktree `drivers`, branch `drivers-charging-bt`): the four builds, the charge test
on el71, e71, s75, s68 and `power_test.py` on el71, s75, s68 passed; the seven host tests named
below failed on unchanged files.

- `python3 tools/fw89.py build --board <el71|e71|s75|s68> --debug` (the worktree's `.venv` on
  `PATH`, after `tools/telephony/fetch_osmocom.py`): `s75 done in 552 s`, `el71 503 s`,
  `e71 347 s`, `s68 580 s`.
- `python3 scripts/lint.py`: `3077 files, no violations`.
- Host: the whole `ctest` (186) on the tree before the overlay change: 179 pass; the same seven
  as the earlier pass fail on files this pass didn't touch (`fw89img.board`,
  `hal.test_board_match_sgold2-240x320`, `ui.hello.el71`, `ui.pictures.el71`, `ui.hello.s75`,
  `ui.pictures.s75`), plus `tools.test_ramboot` once, which passed on the rerun. After the
  overlay change: `boardgen.*`, `platform.test_charger_{el71,s75}`, `hal.test_light_*` (PWM2
  with the level, dimmed and off with PWM1), `hal.test_pmic_types_*`, `hal.test_bluetooth_uart_*`,
  `bluetooth.*`, `ui.bluetooth.el71`, `tools.test_ramboot` pass (18 of 18).
- Emulator (`PMB887X_EMU=/workspace/pmb887x-emu-bt/build/pmb887x-emu`, the default):
  `test/emu/charge_test.py --no-build` PASS on s75, el71, e71, s68. `power_test.py` on s75: the
  start-up and charger checks pass, then FAIL in the switch-off part, where the FLAC sample
  doesn't play (`/data/music/samples/03-spring-sea.flac is not playing`: the audio path, not
  touched here; not re-run on a clean main). `display_test.py` on s75, el71, s68: the panel,
  golden, update-time and backlight checks pass (`backlight: on off on off ...`; S75 boost
  refused as before), then FAIL waiting for `telephony: registered` (the default cell didn't
  register in these runs); `power_test.py` on el71 fails as on s75 (the sample
  not playing, then PM_WADOG). `restart_test.py` flash mode on s75, el71, s68: FAIL `virtual
  SIM not active`; its s68 RAM mode needs a RAM-boot image that isn't built. `sdboot_test.py` takes no `--no-build` (not run). Not run: `bluetooth_test.py`
  (no btvirt), `scripts/check.sh`, any hardware. Stock trace: S75v52, `--gsm cell
  --accessory desktop-charger`, 80 s with keys (the emu gap).
- Ghidra: `/workspace/ghidra-projects/S75v47` (its program auto-analysed, 803 s) and the new
  `S68v52` (imported from `/workspace/es89/S68v52.bin`, 574 s), functions named and saved;
  `es89/EL71` named through the server: `charge_regulator_stepped` A01ABA08,
  `acc_phy_power_client_event` A06F026C, `acc_charger_report` A061D188,
  `acc_charger_set_state` A061D24C, `acc_charger_on_message` A061D2D4, `bt_uart_start`
  A0534810.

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
5. ~~Keypad backlight~~ done 2026-12-15 (`drivers-2`): LIGHT_PWM2 follows LIGHT_PWM1 on all four phones; powerd fades both from PWM 8 to zero at timeout (fact 35). Actual brightness needs hardware.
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
