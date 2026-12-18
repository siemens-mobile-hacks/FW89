# SGOLD boards: card, keypad, battery, light and loudspeaker per stock

## Summary

What each SGOLD (PMB8875) phone's stock firmware does for five things that differ between boards,
found once in the S66 stock in Ghidra and then read from every stock by an extractor in
`tools/re/` whose `--check` compares it with FW89's board data ([../stock-analysis.md](../stock-analysis.md)).
The per-board tables the checks use are in `tools/boardgen/r65_stock.py`.

| Topic | Extractor | Checked against | Result over the 94 SGOLD dumps |
|---|---|---|---|
| Memory card | `stock_card.py` | `R65_CARD_SLOT` | S66, S65, SP65, CX75 and M75 stocks run the bridge card driver; no other stock has it |
| Keypad map | `stock_keypad.py` | the bsp key matrix (`r65_board(name).keys`, SK65 both layouts) | every board matches except the side keys of CX75, M75 and CF75 (fact 13) |
| Battery, PMIC | `stock_battery.py` | `R65_BATTERY` | every stock: EELITE block 67, 20 bytes, version 0; PMIC at I2C 0x31; EELITE at A0FE0000 or A0020000 |
| Light | `stock_light.py` (emulator, one dump per phone) | `R65_LIGHT` | every stock that lights switches VBOOST_EN; first level 40 (M75 fades in to 24); M65 and SP65 don't reach their light-on |
| Loudspeaker | none yet | | not extracted: no stock enables it in a boot without a sound (facts 25-26) |

Dumps: the clean S65v58, S66v34, CX65v50, CX70v56, M65v58, C65v56, C72v22, C75v24, CF75v23,
ME75v22, CX75v13, CX75v25, M75v25, SK65v50 and SL65v53 of `/workspace/fullflashes/clean-fullflashes`,
and the owner's other dumps (94 distinct SGOLD dumps of 16 models, SP65 and C6V among them; one
CF75 dump with an erased model string is skipped). Addresses without a phone are the S66 stock
of the Ghidra project `S66` (program `s66.bin`); S66v34 has the same addresses for every fact
below. Numbers are hexadecimal unless they are counts.

## Facts

### Memory card

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | `mmc_start_code` (A1394C20) maps a command index to the card controller's start code: `cmp r0,#11`/`#12` return 68 (CMD17, CMD18), CMD7, CMD12, CMD38 (`cmp r0,#26`) 70, CMD0 40, every other 60 ([sgold-s66-card.md](sgold-s66-card.md) fact 21). The routine is position independent, the same instructions in every stock that has it. | s66 | A1394C20-A1394CB0 | from stock code |
| 2 | `mmc_bridge_init` (A1395AE4) writes the controller's 6000 = 0001, then 6000 = 0009 (`mov r1,#1; mov r0,#6000; bl bridge_reg_write; mov r1,#9; mov r0,#6000`, A1395B00-A1395B14). An older S66 dump schedules a store between the first two instructions. | s66 | A1395B00 | from stock code |
| 3 | `bridge_wake` (A12E522C) reads bridge register 0000 (A12E528C) and compares `(value << 6) & 3F00` with 1A00 (A12E529C-A12E52C0): register 0000 & FC == 68 ([sgold-s66-card.md](sgold-s66-card.md) fact 7). | s66 | A12E529C, A12E52C0 | from stock code |
| 4 | Facts 1-3 are in the S66, S65, SP65, CX75 and M75 stocks and in no other SGOLD stock (all 94 dumps). Start code / init / identity check: S65v58 A12A2F30 / A12A3E10 / A1254ADC; CX75v13 A0ABFD10 / A0AC0BF0 / A0A88E94; CX75v25 A0AC1F70 / A0AC2F90 / A0A8B19C; M75v25 A0AC161C / A0AC263C / A0A8A358. The stocks with the driver also carry "MMC Init CMD1 try counter over". | s66, s65, sp65, cx75, m75 | `stock_card.py` | from stock code |
| 5 | In the emulator the CX75v25 and the M75 alternate stock (see [sgold-stock.md](sgold-stock.md)) write the card controller's 6000, 6002 (power), 6004 (presence), 600A, 600C, 6100, 6102, 6104 and read the response registers 6134-613E through the bridge, as the S66 does before its CMD0. The bsp gives these two phones the S1D13732 bridge (`include/siemens-sgl-sirius.toml`); their stocks run the S1D13716's card driver with the same identity check. | cx75, m75 | `emu.py start --device siemens-cx75/-m75 --trace-io DIF --trace-time`, 25 s, no card | verified (emulator) |
| 6 | The SP65 stock requires mobile type 3 (check A124C5B8, message A124C5F4), so the S65 bsp straps (type 6) stop it with "Invalid HW" and it can't run on `siemens-s65`; its card driver is known from facts 1-4 only. | sp65 | `stock_hwid.py` | from stock code |

### Keypad map

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 7 | The keypad's interrupt handlers (A11D4C24, A11D4D30; KEYPAD base F4D00000 at A11D50B8) store PORT0 (+18, columns 0-3) and PORT2 (+20, the ground column) in a record (A11D50BC +8, +C); PORT1 isn't read. | s66 | A11D4C24-A11D4DB0 | from stock code |
| 8 | `keypad_select_table` (A0BB2774, called from A1499A6C) takes `hwid_get_mobile_type()` (A140BEF8) and switches on it (`cmp r0,#F; addls pc,pc,r0,lsl #2`, A0BB278C). Each case stores into the record A847AD30: +4 the table (RAM), +8 a pointer to its two counts, +0 a kind byte (0, 1; 2 for the expander table). S66: types 0, 4, 5 table A8721200 (counts A110CB42); 6 A8721410 (A110CB45); 7, E A8721830 (A110CB4B); B-D A8721620 (A110CB48, kind 1); F A8721A40 (A110CB4E, kind 2); 1-3, 8-A and any other type log an error (A152AE80) and take A8720FF0 (A110CB3F). | s66 | A0BB2774-A0BB2860, literals A0BB2870-A0BB28A8 | from stock code |
| 9 | The tables are initialised data: the start-up (A0837DE4) copies flash A0095348 to RAM A8720000-A872D4E0 (literals A0837EA0-A0837EA8), so A8720FF0 is flash A0096338. Each table is 210 bytes: up to 60 matrix records at +0, up to 6 ground records at +1E0; a record is a 32-bit port value and a 32-bit code. The counts record holds 3 bytes: matrix count, ground count, 4. | s66 | A0837DF4-A0837E64; A0096338-A0096F98 | from stock code |
| 10 | `keypad_lookup_code` (A15C89FC) returns the code whose record value equals the port word it is given: with argument 1 among the matrix records (count byte 0), with 0 among the ground records at +1E0 (count byte 1). A152EA00 tells whether a code is in the table. | s66 | A15C89FC, A152EA00 | from stock code |
| 11 | A matrix record's value is the port word with one bit low: bit 8c + n is KP_OUTc and KP_INn, the bsp's [n, c] (R65 bsp: `out` = KP_IN, `in` = KP_OUT). A ground record has bit n low: KP_INn to ground, bsp [n, 10]. The S66's type-6 table: '*' [0,0], '7' [1,0], '4' [2,0], '1' [3,0], 0B SEND [4,0]; '0' [0,1], '8' [1,1], '5' [2,1], '2' [3,1], 01 left soft [4,1]; '#' [0,2], '9' [1,2], '6' [2,2], '3' [3,2], 04 right soft [4,2]; 3C down [0,3], 3D left [1,3], 1A centre [2,3], 3E right [3,3], 3B up [4,3]; ground 11 [0,10], 0C End [1,10], 0E [3,10], 0D [4,10]. These are the bsp's 23 positions plus End on KP_IN1, with the codes the EL71 and S75 stocks give these keys ([keypad.md](keypad.md) facts 17-18). | s66 | A0096758 (RAM A8721410) | from stock code |
| 12 | The expander table (kind 2, mobile type F) holds the SK65 keypad expander's event codes: row = bits 6-4 minus 2 (mod 8), line = low nibble minus 1, low nibble 9 a ground contact (bsp [row, 10]). The SK65v50 table (A0096B5C, counts A0B3EB0C: 60, 0) has 60 entries: exactly the bsp's 59 contacts (both layouts share the positions, [sgold-sk65.md](sgold-sk65.md) fact 5) and End at [0,10] (PX_IN0, the bsp's `ON_OFF_OUT`). | sk65 | `stock_keypad.py` | from stock code |
| 13 | **Per stock**, the table of the mobile type its own hardware check requires ([sgold-hwid.md](sgold-hwid.md) fact 6; CX70, which has none: the bsp straps' type 0). Selector / type / table: CX65v50 A1233B54 / 0 / A0096164; CX70v56 A1162660 / 0 / A009685C; M65v58 A1234404 / 4 / A0096400; C65v56 A1151398 / 7 / A0096DF0 (C6V the same type); C72v22 A115AD10 / 14 / A00975B0; C75v24 A07DD660 / 9 / A0096E08; ME75v22 A07DD338 / 13 / A0096E0C: 20 matrix keys, 11 and End on ground. S65v58 A125304C / 6 / A0096870 (SP65 type 3, the same table contents): as fact 11. SL65v53 A123C9FC / 11 / A0096580 (kind 1): SEND, left and right soft on ground lines 2-4, 0D, 0E, 06 at [4,0], [4,1], [4,2]. CX75v25 A0832698 / 1 / A0097448, CX75v13 A083064C, M75v25 A0831578 / 2 / A0097448, CF75v23 A07E4B8C / 10 / A0097A6C (kind 3): as the S65 but **15 at [3,10] and 14 at [4,10]** where the S65 has 0E and 0D. All dumps of a model give the same table. | all SGOLD | `stock_keypad.py` | from stock code |
| 14 | On the S65 stock at idle, [4,10] (code 0D, the bsp's VOLUME_UP) opens the dictaphone ("no records"; held 2 s it records). On the CX75 stock at idle, [4,10] (code 14) shows "An error occurred!", [3,10] (15) shows nothing, and [4,10] held 2 s ended the emulator. In the S75 stock 14 is the camera key and 15 its play key ([keypad.md](keypad.md) fact 18). | s65, cx75 | `emu.py key ... kp_add` on idle, virtual SIM, screenshots (not committed) | verified (emulator) |

### Battery and PMIC

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 15 | `battery_calibration_load` (A1021CA8) gets block 43 (67) through A1531154 (A1021CB8; A1531154 looks the block up through A112D8B8 with the bank at A1531090 +2), copies 14 (20) bytes with A0B82B38 to A84B421C (A1021CCC-A1021CD8), marks the calibration loaded (flag at the literal A1021D6C) unless one of halfwords 0-3 reads FFFF (A1021CDC-A1021D10, literal A1021D74), scales halfwords 4 and 6 by 10 when below 200 (`cmp r0,#C8; mullt`, A1021D24, A1021D34) and releases the block (A153117C). The size and version of the stored block aren't checked there. | s66 | A1021CA8-A1021D4C | from stock code |
| 16 | Every SGOLD stock has this loader with block 67 and 20 bytes: S65v58 A127B718, CX65v50 A117AF7C, CX70v56 A1181EC4, M65v58 A117A388, C65v56 A116DC10, C72v22 A117BD20, SL65v53 A125EB5C, C75v24 A0861698, CF75v23 A086A690, ME75v22 A0861314, CX75v13 A08C3BF0, CX75v25 A08C6014, M75v25 A08C4EF4, SK65v50 A09B38AC. | all SGOLD | `stock_battery.py` | from stock code |
| 17 | Every SGOLD dump's EELITE holds block 67, version 0, 20 bytes. The EELITE partition (20000 bytes) is at A0FE0000 on the S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72 and SL65, at A0020000 on the C75, CF75, ME75, CX75, M75 and SK65 (also [../stock-analysis.md](../stock-analysis.md), bootcore service hook). | all SGOLD | `stock_battery.py` (eelite.c's block lookup) | from stock data |
| 18 | `pasic_write_reg` (A10BEB70), when the bus is polled (`i2c_is_polled` A1131C30), calls `i2c_write_polled` (A1131C48) with I2C address 31 (`ldrb r2,[r5]; mov r1,r6; mov r0,#31; bl`, A10BEBA0). Every SGOLD stock has it with 31: S65v58 A12A8400, CX65v50 A1271224, CX70v56 A11ABC14, M65v58 A1271AE4, C65v56 A1197E70, C72v22 A11A4B94, SL65v53 A127CAC4, C75v24 A088B790, CF75v23 A08947C0, ME75v22 A088AD00, CX75v13 A0AC58E0, CX75v25 A0AC7EC4, M75v25 A0AC7570, SK65v50 A09DF280. | all SGOLD | `stock_battery.py` | from stock code |
| 19 | The S66 stock has no decode of the PMIC's IDENTIFICATION like the SGOLD2 stocks' (`id & 87` against 84, 04, 85, 05, 86, [pmic.md](pmic.md) fact 16): no `and #87` followed by those compares in the dump. The emulator's R65 profiles answer FC, the Sirius profiles (CX75, M75) 94 ([pmic-stock-writes.md](pmic-stock-writes.md)). | s66 | instruction search over the S66 dump | from stock code (absence) |
| 20 | FW89's battery reading (`platform/power/sgold_battery.c`) reads block 67 version 0, 20 bytes from EELITE at A0FE0000 on the S66 only. By facts 16-17 the same reading holds on every SGOLD board with the EELITE address of fact 17. | all SGOLD | facts 16-17 | inference |

### Light

Emulator runs (`stock_light.py`: 30 guest seconds, no SIM, PMIC traced) of S66v34, S65v58,
CX65v50, CX70v56, M65v58, C65v56, C72v22, SL65v53, C75v24, CF75v23, ME75v22, CX75v25, SK65v50, the
SP65 and C6V dumps (on `siemens-s65` and `siemens-c65`) and the M75 alternate image.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 21 | Every stock that reaches its light-on switches VBOOST with SUPPLY_ENABLE_2 (07) 09 → 0D (VBOOST_EN) right before the first PWM1 (12) write, as the S66 ([backlight.md](backlight.md) fact 3); none uses LED2 (LIGHT_CONTROL bit 2). LIGHT_CONTROL (14) is 20 before it, 38 on the CX75 and M75. | s66, s65, cx65, cx70, c65, c6v, c72, sl65, c75, cf75, me75, cx75, m75, sk65 | `stock_light.py` | verified (emulator) |
| 22 | The first level is 40 on PWM1 and at once on PWM2 (the keypad), except: the SK65 writes no PWM2 within 0.5 s; the M75 fades both in from 01 to 24 between 1.20 and 2.22 s (one step about every 28 ms) and out to 00 at 16.24-16.66 s. FW89's start-up level (boardgen `R65_LIGHT_LEVEL`: M75 20, others 40) is at or below each. | as fact 21 | `stock_light.py` | verified (emulator) |
| 23 | M65v58 doesn't leave the bootcore in the emulator (the CPU stops in SRAM at PC 88D4C; [sgold-stock.md](sgold-stock.md) used another M65 image, not among these dumps); its only light writes are 12 = 10, 13 = 08 at 0.12 s. The SP65 stock refuses the S65 device's straps (fact 6): no light, and MONO_CONTROL (42) = 08 as it switches off. | m65, sp65 | `stock_light.py` traces | verified (emulator) |
| 24 | `stock_light.py --check` takes these as the SGOLD boards' data (`R65_LIGHT`: boost, LIGHT_CONTROL before, first level); a light without a switch and without an earlier LIGHT_CONTROL write counts as not reached (fact 23). | all SGOLD | `tools/re/stock_light.py` | tool |

### Loudspeaker

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 25 | The bsp drives every SGOLD board's loudspeaker from the PMIC's mono output (`LOUDSPEAKER` `port = { in = "PMIC:MONO" }` in `include/siemens-sgl-r65.toml` and `include/siemens-sgl-sirius.toml`; the C72 changes only the gain). The S66 stock switches it with MONO_CONTROL (42) = 02 and AMPLIFIER_GAIN_4_5 (50), its I2S pins GPIO 31-34 aside ([pmic-stock-writes.md](pmic-stock-writes.md), "S66 stock mono output"). | all SGOLD (bsp); s66 (stock) | bsp; pmic-stock-writes.md | bsp data; s66 verified (emulator) |
| 26 | In the light runs no stock enables the loudspeaker: each writes MONO_CONTROL = 00 and AMPLIFIER_GAIN_4_5 = 39 once at start-up and nothing else to them (SP65 also 42 = 08). A per-stock answer needs a run that plays a sound. | as fact 21 | `stock_light.py` traces | verified (emulator) |

Ghidra names given in project `S66` (2026-12-17): `keypad_select_table` A0BB2774,
`keypad_lookup_code` A15C89FC, `battery_calibration_load` A1021CA8. The card routines of facts
1-3 already had their names ([sgold-s66-card.md](sgold-s66-card.md)).

## Open questions

- What the codes 14 and 15 at [4,10] and [3,10] do on the CX75, M75 and CF75 (fact 14), and so
  whether the bsp's VOLUME_UP and VOLUME_DOWN names fit those keys.
- The meaning of the kind byte values 1 and 3, the third count byte (4), and code 06 at [4,2] on
  the SL65 (fact 13).
- Whether the S1D13732 of the CX75 and M75 answers the identity check of fact 3 and has the
  S1D13716's card controller (fact 5): the stocks expect it to.
- How the SGOLD stocks identify the PMIC, if at all (fact 19).
- How each stock other than the S66's switches the loudspeaker amplifier (facts 25-26), and
  whether any SGOLD board has an amplifier outside the PMIC.
- Light on the M65 and SP65 (fact 23).
