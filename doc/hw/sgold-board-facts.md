# SGOLD boards: card, keypad, battery, light and loudspeaker per stock

## Summary

What each SGOLD (PMB8875) phone's stock firmware does for the things that could differ between boards,
found once in the S66 stock in Ghidra and then read from every stock by an extractor in `tools/re/`
whose `--check` compares it with FW89's board data ([../stock-analysis.md](../stock-analysis.md)).
The per-board tables the checks use are in `tools/boardgen/r65_stock.py`.

| Topic | Extractor | Checked against | Result over the 94 SGOLD dumps |
|---|---|---|---|
| Memory card | `stock_card.py` | `R65_CARD_SLOT` | S66, S65, SP65, CX75 and M75 stocks run the bridge card driver; no other stock has it |
| Keypad map | `stock_keypad.py` | the bsp key matrix (`r65_board(name).keys`, SK65 both layouts) | every board matches (side keys of the CX75, M75 and CF75: facts 13-14) |
| Battery, PMIC | `stock_battery.py` | `R65_BATTERY` | every stock: EELITE block 67, 20 bytes, version 0; PMIC at I2C 0x31; EELITE at A0FE0000 or A0020000 |
| Measuring, vibrator | `stock_measure.py` | the S66 stock's routines, by hash | every stock measures its battery and temperature and drives the vibrator as the S66 (facts 27-29) |
| Light | `stock_light.py` (emulator, one dump per phone) | `R65_LIGHT` | every stock that lights switches VBOOST_EN; first level 40 (M75 fades in to 24); M65 and SP65 don't reach their light-on |
| Loudspeaker | `stock_speaker.py` (emulator, one dump per phone) | `R65_SPEAKER` | three routes through the PMIC: mono, mixed (C75, ME75), Sirius (CX75, M75); one key click (facts 30-33) |
| Loudness | `stock_volume.py` | `R65_SPEAKER`, `R65_SPEAKER_DSP`, `R65_SPEAKER_FILTER` | four volume steps, 14 on the CX75 and M75; six tables and five DSP filters (facts 34-37) |

Dumps: the clean S65v58, S66v34, CX65v50, CX70v56, M65v58, C65v56, C72v22, C75v24, CF75v23, ME75v22,
CX75v13, CX75v25, M75v25, SK65v50 and SL65v53 of `/workspace/fullflashes/clean-fullflashes`, and the
owner's other dumps (94 distinct SGOLD dumps of 16 models, SP65 and C6V among them; one CF75 dump
with an erased model string is skipped). Addresses without a phone are the S66 stock of the Ghidra
project `S66` (program `s66.bin`); S66v34 has the same addresses for every fact below. Numbers are
hexadecimal unless they are counts.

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
| 14 | On the S65 stock at idle, [4,10] (code 0D, the bsp's VOLUME_UP) opens the dictaphone ("no records"; held 2 s it records). On the CX75 stock at idle, [4,10] (code 14) shows "An error occurred!", [3,10] (15) shows nothing, and [4,10] held 2 s ended the emulator. In the S75 stock 14 is the camera key and 15 its play key ([keypad.md](keypad.md) fact 18); FW89 gives [4,10] and [3,10] of the CX75, M75 and CF75 these roles (`R65_SIDE_KEYS`). | s65, cx75 | `emu.py key ... kp_add` on idle, virtual SIM, screenshots (not committed) | verified (emulator) |

### Battery and PMIC

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 15 | `battery_calibration_load` (A1021CA8) gets block 43 (67) through A1531154 (A1021CB8; A1531154 looks the block up through A112D8B8 with the bank at A1531090 +2), copies 14 (20) bytes with A0B82B38 to A84B421C (A1021CCC-A1021CD8), marks the calibration loaded (flag at the literal A1021D6C) unless one of halfwords 0-3 reads FFFF (A1021CDC-A1021D10, literal A1021D74), scales halfwords 4 and 6 by 10 when below 200 (`cmp r0,#C8; mullt`, A1021D24, A1021D34) and releases the block (A153117C). The size and version of the stored block aren't checked there. | s66 | A1021CA8-A1021D4C | from stock code |
| 16 | Every SGOLD stock has this loader with block 67 and 20 bytes: S65v58 A127B718, CX65v50 A117AF7C, CX70v56 A1181EC4, M65v58 A117A388, C65v56 A116DC10, C72v22 A117BD20, SL65v53 A125EB5C, C75v24 A0861698, CF75v23 A086A690, ME75v22 A0861314, CX75v13 A08C3BF0, CX75v25 A08C6014, M75v25 A08C4EF4, SK65v50 A09B38AC. | all SGOLD | `stock_battery.py` | from stock code |
| 17 | Every SGOLD dump's EELITE holds block 67, version 0, 20 bytes. The EELITE partition (20000 bytes) is at A0FE0000 on the S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72 and SL65, at A0020000 on the C75, CF75, ME75, CX75, M75 and SK65 (also [../stock-analysis.md](../stock-analysis.md), bootcore service hook). | all SGOLD | `stock_battery.py` (eelite.c's block lookup) | from stock data |
| 18 | `pasic_write_reg` (A10BEB70), when the bus is polled (`i2c_is_polled` A1131C30), calls `i2c_write_polled` (A1131C48) with I2C address 31 (`ldrb r2,[r5]; mov r1,r6; mov r0,#31; bl`, A10BEBA0). Every SGOLD stock has it with 31: S65v58 A12A8400, CX65v50 A1271224, CX70v56 A11ABC14, M65v58 A1271AE4, C65v56 A1197E70, C72v22 A11A4B94, SL65v53 A127CAC4, C75v24 A088B790, CF75v23 A08947C0, ME75v22 A088AD00, CX75v13 A0AC58E0, CX75v25 A0AC7EC4, M75v25 A0AC7570, SK65v50 A09DF280. | all SGOLD | `stock_battery.py` | from stock code |
| 19 | The S66 stock has no decode of the PMIC's IDENTIFICATION like the SGOLD2 stocks' (`id & 87` against 84, 04, 85, 05, 86, [pmic.md](pmic.md) fact 16): no `and #87` followed by those compares in the dump. The emulator's R65 profiles answer FC, the Sirius profiles (CX75, M75) 94 ([pmic-stock-writes.md](pmic-stock-writes.md)). | s66 | instruction search over the S66 dump | from stock code (absence) |
| 20 | FW89's battery reading (`platform/power/sgold_battery.c`) reads block 67 version 0, 20 bytes from the board's EELITE (fact 17) on every SGOLD board; a phone no board knows has no EELITE address and no reading. | all SGOLD | facts 16-17, 27-28; `test/emu/phone_smoke.py` on all 16 phones (3.67-3.80 V against the emulator's 3.80 V) | verified (emulator) |
| 27 | **Measuring:** every SGOLD stock has the S66's routines instruction for instruction (branch targets and literal offsets aside): the ADC's start (S66 A105AED4), read (A105AF78), channel select (A105B010) and averaged measurement (A0AB983C), code to mV (A11E7900), temperature (A1602160) and its table search (A1602044). The ADC_CTRL words of the measuring channels are the same ten in all: 2, 4018 (three times), 4008, 42, 4058 (three times), 4048 (S66 A15A7258). Every stock's addresses are in the tool's output. | all SGOLD | `stock_measure.py --check` | from stock code |
| 28 | **Level curve:** the voltage-to-level table (29 entries, 4150 down to 3650 mV; S66 A0C1CE98) is the same in every stock except the ME75's (A09F2082: 4189 down to 3423 mV). The stock stretches it at the start and whenever the idle cut-off has moved by more than 10 mV (`LadeProcess_BuildCapacityTable` A109FF18): each voltage becomes top − (top − cut-off) · n / 100 with n = (top − voltage) · 100 / (top − bottom), both divisions truncated. The level is the entry of the last voltage above the reading (`LadeProcess_VoltageToPercent` A10A0A78), which matters on the ME75, whose voltages rise once on the way down. The cut-off adapts to each battery (EEFULL block 0x13E5, default 3600 mV on every phone); FW89 stretches both tables to the 3550 mV of the S66's trace ([sgold-s66-power.md](sgold-s66-power.md)). | all SGOLD | raw comparison | from stock data |
| 29 | **Charging:** the charge switch (SetChargeEnabled, S66 A10078FC) and the overvoltage guard (A11C222C) are the S66's in every stock. The charge current routine (SetChargeCurrent, A1007998) is the S66's on the S65, SP65, CX65, CX70, M65, C65, C6V, SL65 and SK65; on the C72, C75, ME75, CF75, CX75 and M75 its PM_CHARGE_UC resource is number 40 instead of 3D; both stand for GPIO 44 there and here ([sgold-s66-charging.md](sgold-s66-charging.md) fact 5). The regulator behind it has two forms, the S66's (S66, C6V) and the S65's (its facts 14 and 15). | all SGOLD | masked comparison as fact 27 | from stock code |

### Vibrator

The level, EELITE block 147, setting and register writers (S66 A14A19F4, A14A1CB4, A14A1AC4,
A1007CAC) are the S66's in every stock, and every dump's block 147 has version 0 and 150 bytes
(`stock_measure.py --check`). [vibra.md](vibra.md) describes them.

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
| 25 | The bsp drives every SGOLD board's loudspeaker from the PMIC's mono output (`LOUDSPEAKER` `port = { in = "PMIC:MONO" }` in `include/siemens-sgl-r65.toml` and `include/siemens-sgl-sirius.toml`; the C72 changes only the gain: -550 instead of -850, where the SL65 and SK65 have -1150 and the CX75 and M75 -700. Those differences are the ones between the loudest codes of fact 34). The S66 stock switches it with MONO_CONTROL (42) = 02 and AMPLIFIER_GAIN_4_5 (50), its I2S pins GPIO 31-34 aside ([pmic-stock-writes.md](pmic-stock-writes.md), "S66 stock mono output"). | all SGOLD (bsp); s66 (stock) | bsp; pmic-stock-writes.md | bsp data; s66 verified (emulator) |
| 26 | A start without a melody writes MONO_CONTROL = 00 and AMPLIFIER_GAIN_4_5 = 39 once and nothing else to them (SP65 also 42 = 08). | as fact 21 | `stock_light.py` traces | verified (emulator) |
| 30 | **Mono route,** for the start melody: every audio register is cleared, then 5B = 72, 5C = 72, 5A = 03, 59 = 30, 52 = 72, 4F = 03, 42 = 02 and the gain in 50 at once or 0.2 s later: 8B on the S65, CX65, CX70, C65 and C72, 8C on the SL65 and SK65, 92 on the CF75. The C6V plays no melody; its tones take the same route with 59 = 00 and 50 = 97. The S66 dump plays none either ([pmic-stock-writes.md](pmic-stock-writes.md) has its route). | s66, s65, cx65, cx70, c65, c6v, c72, sl65, sk65, cf75 | `stock_speaker.py` | verified (emulator) |
| 31 | **Mixed route,** C75 and ME75: 52 = 10, 4F = 05, 55 = 40, 56 = 01 instead of 52 = 72, 4F = 03; the rest as fact 30, gain 8B. | c75, me75 | `stock_speaker.py` | verified (emulator) |
| 32 | **Sirius route,** CX75 and M75: 4D = 00 first and 5B = 7A; the rest as fact 30. Gain 90 on the CX75; the M75 dump's melody is muted (50 = B9), so its steps come from its script (fact 34). The PMIC identifies itself with 94 (fact 19). | cx75, m75 | `stock_speaker.py` | verified (emulator) |
| 33 | **Pins and key click:** GPIO 31-34 (I2S) change from 8500, 8100, 8500, 8500 to 2410, 2001, 2410, 2410 with the route on every stock seen in facts 30-32, as FW89 does. A key press on the idle screen writes 44 = 62, 46 = 67, 42 = 08 on every stock except the M75's, whose dump clicks no key. | as facts 30-32 | GPIO and PMIC traces | verified (emulator) |
| 34 | **Volume steps.** Each stock's routing script ([audio-scripts.md](audio-scripts.md#sgold)) writes register 50 by the selector VolPlayer, the same for ringing and for the media player (AudioMode Ringing), at every sample rate; step 0 is B9 (mute). Steps 1 to the loudest: **8F 8B 87 83** on the S66, S65, SP65, CX65, CX70, M65, C75 and ME75; **8F 8B 88 85** on the C65 and C72; **8A 86 82 80** on the C6V; **8C 88 84 81** on the SL65 and SK65; **92 8E 8A 86** on the CF75; **9E to 84 in steps of 2** (14 steps) on the CX75 and M75. The melody gains of facts 30-32 are among them; the C6V's tone gain 97 is not. | all SGOLD | `stock_volume.py` on 96 dumps | from stock data; s65, c75, cx75: every step seen written, verified (emulator) |
| 35 | **Which step.** The user's 0-4 are the script's steps; 5, the rising ring, starts at step 1 (S66 `audio_routing_set_volume_selectors` A0BC8ECC). On the CX75 the player has 0-14 one to one (A08DB774), and the ringer's levels 1-4 are steps 5, 8, 11 and 14. The players of the S65 and C75 start at step 2, the CX75's at step 8, in these dumps. | s66, s65, c75, cx75 | Ghidra; the volume sweeps below | from stock code; verified (emulator) |
| 36 | **The DSP's part.** With the step the script sends command 28, `4000 0 n s+1` (n = 5, or F on the CX75 and M75; the C6V 7FFF, 6 dB more), whose last word only moves the gate for very quiet sound. Command 29 carries the phone's calibration (fact 41) and doesn't change media playback. The chain (command 2B) is each model's own: record 612F, two second-order sections of b1/2, a1/2, b2, a2, b0 in Q15, is the same on the eight phones with the S66's steps; the C65, C72 and C6V, the SL65 and SK65, the CF75, and the CX75 and M75 have four others with much less bass. The C6V, SL65 and SK65 have one limiter (types 42, 43) instead of two. Command 25's word 10 is 0710, and **0714** on the C75, ME75, CX75 and M75, in the set-up and in the start. | all SGOLD | `stock_volume.py`; captures of each chain on the S66 device | from stock data; effect measured (emulator) |
| 37 | **Two old versions differ:** a C65 dump of version 25 has the C6V's table, level and single limiter, so it plays louder than fact 34's C65; a CX75 dump of version 18 has four steps, 90 8C 88 84. Nine dumps of early versions carry no script with a header that `audio_scripts.py` knows. | c65, cx75 | `stock_volume.py` | from stock data |

**Register 50 attenuates** by 1.5 dB a code: in the emulator the same song is 4 times (12 dB) quieter
at 8B than at 83.

**The sweeps behind facts 34 and 35** (stocks in the emulator, PMIC and DSP traced): Setup → Ringtones →
Volume and a MIDI file from My stuff, each stepped through its range. S65v58: ringer 8F 8B 87 83, then
8F for the rising ring; player B9 8F 8B 87 83. C75v24 (mixed route): the same. CX75v25 (Sirius route):
ringer 96 90 8A 84; player B9 and all 14 steps. `audio_scripts.py check` finds the player's start on the
CX75 in the simulated script: all 27 PMIC writes and the DSP's chain.

**FW89** takes the route, steps and level from the board data and uses the steps for its volume
([../audiod.md](../audiod.md#volume)), so its loudest is the stock's. The S66's chain is in the image and
serves the phones that have the same. The other eight get a filter of FW89's own (`R65_SPEAKER_FILTER`),
designed to stay at or below the stock's response. Measured on each phone's device against its stock's
chain at the same amplifier gain, from the tones 100 Hz to 7.5 kHz at -20, -10 and -1 dBFS and 34
synth notes:

| Phones | PCM near full level, 630 Hz up | MIDI | Note |
|---|---|---|---|
| S65 (and the seven with its chain) | 0.0 dB | 0.0 dB | the same records |
| C65, C72 | -0.2 to -1.8 dB | +0.1 to +0.6 dB | below 500 Hz 4 to 14 dB less |
| C6V | 0 to -1.0 dB | +0.2 to +1.2 dB | below 500 Hz 6 to 23 dB less |
| SL65, SK65 | -0.3 to -2.0 dB | -13 to +2.0 dB | up to 4 dB more at -20 dBFS: its own limiter differs |
| CF75 | -0.1 to -1.3 dB | -0.6 to -2.5 dB | measured on the S66's device |
| CX75, M75 | 0 to -0.7 dB | 0 to -4 dB, computed from the filters | measured on the S66's device |

The levels above the stock are on single soft notes, 10 dB and more below what the stock plays at full
level.

Ghidra names in project `S66`: `keypad_select_table` A0BB2774,
`keypad_lookup_code` A15C89FC, `battery_calibration_load` A1021CA8. The card routines of facts
1-3 already had their names ([sgold-s66-card.md](sgold-s66-card.md)).

### Microphone

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 38 | **The recorder's route.** Every stock sends the same reset, PMIC writes (5B, 5C = 72, 5A = 03, 59 = 00, 4B = 50, 49 = 22, 48 = 0C then CC, 4A, supply) and DSP commands but for these. 4A: **03** on the S66, S65, SP65, C65, C72, C6V, C75, ME75, CF75, CX75, M75 and SK65, **04** on the CX65, CX70 and M65, **05** on the SL65. 5B is 7A on the CX75 and M75. Command 2C's words 2 and 4: 003E 8008, but 0000 0008 on the CX65, CX70 and M65. Command 25's word 10: 0710, but 0714 on the C75, ME75, CX75 and M75. The chain (command 2B) is a filter (type 08) and a gate (type 11, `0080 7F80 0900 3000`), then the end records; the CX75, M75, SL65 and SK65 have the gate `… 0200 7FFF` and a gain (type 16, 6000) behind it; the C65, C72, C6V, SL65 and SK65 a gain in front (type 13, 2000), the SL65 and SK65 a second (type 15, 1000 and 11FE). The C65, C72 and C6V send the gate as 2011 after the end records (the C6V's `… 0800 7FFF`). The filter is the same on all but the C65, C72 and C6V, the SL65, and the SK65. | all SGOLD | `stock_microphone.py` on 120 scripts of 97 dumps | from stock data; s66: every write traced, verified (emulator) |
| 39 | **The microphone's supply** is MICBIAS_EN in 07 (bit 4) on a PMIC whose identification has type 84 and revision 9 or F, or type 04 and a revision below 3, else bit 6 of 4D: the S66's FC is of the first kind, the CX75's and M75's 94 of the second. | s66 v34 A1006D40, A10BE218; cx75 v25 A0A8E4A0 | Ghidra, the same code in both | from stock code; s66 verified (emulator) |
| 40 | **Two dumps differ from their model:** a C65 of an early version has the C6V's gate, and a CX70 carries the S66's whole script. | c65, cx70 | `stock_microphone.py --check` | from stock data |
| 41 | **Command 29's calibration.** The routing start keeps the address of EELITE block 42; every volume request (`audio_routing_get_volume`) checks each of the block's first two words by itself against the smallest and largest in the script's header, and sends the header's default, 2000, for one outside them. Without the block both are the default. Only the first word differs between units, the second is 2000 in every dump seen. Limits, first and second word: 1000–3000 and 1000–3000; **CX65, CX70, M65** 0F24–35D8 and 1000–3000; **SL65** 1000–4000 and 2000–2000; **SK65** 11FE–38E7 and 1000–3000. FW89 (`platform/dsp/sgold_scale.c`) does the same, reads the block once and logs `audio: calibration …`. | all 16: s66 v34 A1021E8C, A1021F68; c65 v56 A1181694; c72 v22 A118E69C; c75 v24 A0874014; cf75 v23 A087D00C; cx65 v50 A1182EE0; cx70 v56 A1195948; cx75 v13 A08D6E6C, v25 A08D9378; m65 v58 A11822F4; m75 v25 A08D8170; me75 v22 A0873C90; s65 v58 A1288820; sk65 v50 A09C7328; sl65 v53 A11825A0; sp65 A1281DB0; c6v A12B61D4 | Ghidra (S66, CX75), the same instructions in the others; the limits by `tools/re/stock_volume.py --check` | from stock code and data |
| 42 | **The PMIC at every start.** The PMIC keeps its registers over a restart, and every stock writes them all again in its driver's start (`pasic_init`): among them 07 = 09, which switches the light's step-up and the microphone's supply off, and 40–5C = 39 39 00 00 79 39, ten times 00, 39 39 00 39 39 00 00 00 02 00 03 00 00, the audio part at rest. These are the same on every phone; other registers of the image aren't. A transfer that fails restarts the phone there (`pasic_i2c_completion`). | s66 v34 A1006A90; the same routine in s65 1257E7C, cx65 1235134, cx70 1163C00, c65 1152978, sl65 123DFDC, sk65 0973AB4, m65 12359E4 (offsets in the dump); its other version in c72 115C404, c75 07DED54, me75 07DEA2C, cf75 07E6280, cx75 0A8E1F0, m75 0A8D3AC | Ghidra; traces of each stock's start (`--trace-io PMIC`) on all but the M65, whose dump doesn't start in the emulator | verified (emulator); **not proven on the M65**: its values are the CX65's, which has the same routine |
| 43 | **Which script a phone takes:** the one whose header's word 1 or 2 is its mobile type (`audio_routing_init`; the S66 and C6V have word 1 alone). Only the CX65, CX70 and M65 dumps hold two scripts; the pairs are the same in what facts 34-41 use. | s66 v34 A1021E8C; cx75 v25 A08D9258 | Ghidra; `stock_volume.py`, `stock_microphone.py` | from stock code |

Per phone, FW89's accesses against its own stock (`test/emu/sgold_mic.py`: every DSP command, PMIC write and their
order, and a 1 kHz tone recorded without a lost frame):

| Phones | Stock compared | Proof |
|---|---|---|
| S66 | v34 | the stock's trace and its script |
| S65, CX65, CX70, M65, C65, C72, SL65, C75, ME75, CF75, CX75, M75, SK65 | v58, v50, v56, v58, v56, v22, v53, v24, v22, v23, v25, v25, v50 | its script, simulated |
| SP65, C6V | the dumps at hand | its script; on the emulated S65 and C65, as there is no board of theirs |

Not proven: the identification of the PMIC in the real SK65, SL65, C-series and CF75 is the emulator's; FW89
reads it from the chip and logs it.

### The headset

From each phone's own routing script by `tools/re/stock_headset.py`; the selectors' names are the script's
([audio-scripts.md](audio-scripts.md#sgold)). How a headset is noticed: [sgold-accessory.md](sgold-accessory.md).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 44 | **The route.** Melodies, songs and MIDI go to the headset by the loudspeaker's request with DL_Dest Wire instead of Speaker, and WiredAcc HsetSt or HsetMono. The reset is the same. The DSP's chain has no filter 612F and record 6015 carries 2000 instead of 1000; the limiters stay. Command 2A sends 0 (MicMute MuteOff) like the loudspeaker's. PMIC, after the reset, at 16 kHz: 5B 72, 5C 72, 5A 03, 59 30, 52 72, 55 03, 43 22, then the gain in **53**. Others: C75 and ME75 52 10, 55 61, 56 01, 43 02; CF75 43 02; CX75 and M75 5B 7A, 43 00 then 02, and 52 **70** for a stereo headset, 52 72 and 43 20 then 02 for a mono one. Everywhere else both headsets have one route. All DSP commands are the script's too: 24 to 26 on pipe 1, then the player's own start, 25 on pipe 2 with word 3 = 3 | all 16 | `stock_headset.py`; recordings below, and `sgold_call_trace.py --headset` for the DSP on the S66, C65 and CX75 | from stock data; verified (emulator) per the table |
| 45 | **Volume steps**, register 53, by VolPlayer, both headsets: **A2 9E 9A 96** on 14 phones, **B0 to 96 in steps of 2** (14 steps) on the CX75 and M75; step 0 is B9 (mute). Command 28 gives the level 4000 on every phone, the C6V included. So the loudest is 96 everywhere | all 16 | `stock_headset.py` | from stock data; the recorded steps verified (emulator) |
| 46 | **What goes there.** The start melody at step 2 (the CX75's at 8, the M75's at 5), tones at 8 kHz and MIDI at 32 kHz. **A key's click stays on the loudspeaker** (44, 46, 42) | per the table | recordings | verified (emulator) |
| 46a | **The fade-in for the ear** (selector ASP ON) adds records 39 and 3B to the DSP's chain and nothing in the PMIC. The caller asks for it, word +14 of its request. The S66's start melody has it, the C65's and CX75's don't. The CX75 also has a timer that puts it on for application sounds started right after a call (`AuMa_StartASPAfterVC` A02D6020, `AuMa_SetAspForHandle` A02D6100) and off again (`AuMa_ReconfigureHandlesForAsp` A02D6180). **Not clear from the stocks read so far:** whether each phone's ringtone asks for it | s66, c65, cx75 | s66 v34 `audio_routing_selectors_build` A0BC8B34; cx75 v25; recordings | verified (emulator) for the start melodies; the callers from stock code |
| 47 | **The headset's microphone** is UL_Source ExtMic, the request builder's device 7. Against the phone's own (fact 38): 49 44, 4A 00, 4C 0C then CC, nothing in 48; the DSP's chain has another filter 0108 and a gain 0015 of 2000, and no gate. The gains are the same on all 16; 5B and commands 2C and 25 follow the phone as in fact 38 | all 16 | `audio_routing_selectors_build` s66 v34 A0BC8B34; `stock_headset.py` | from stock code and data |
| 48 | **Both at once** (DL_Dest Spk+Wr, the builder's device 8): 50 and 53 are set, both with their own step's gain | all 16 | A0BC8B34; the scripts | from stock data |
| 49 | **The CX75 and M75 decode MP3 and AAC in another chip**, an Epson "SACC" with a firmware the stock loads (`sddsacc_*`, `phddsacc_*`). Its sound reaches the PMIC at up to 48 kHz (DL_PCM0_S MP3-AAC, 59 70 and 80) without the DSP. No other stock has a route above 32 kHz, and what the DSP plays from a file is 16 kHz mono at most | cx75, m75 | cx75 v25 `phddsacc_cmd_start_mp3` A0A8A328, `sddsacc_mp3_start` A08DC284; the scripts | from stock code and data |

**FW89** runs the phone's own script for all of it (`platform/dsp/sgold_headset.c`): a song at 16 kHz mono, the
synth at 32 kHz, a volume change and the microphone are the script's requests, and the trace of each is
compared with the script by `test/emu/sgold_headset.py`. What it decides itself:

- **What rings fades in** (fact 46a): ringtones, alarms and message tones have ASP on, on every phone,
  because they come unasked; music has it off.
- **Volume:** the last of audiod's 15 steps are the script's own; below its quietest the rest is digital, as on
  the loudspeaker.
- **The recorder at 16 kHz** has the script's route with the converter and its line at 16 kHz (59 bits 0 and 1,
  words 5 and 7 of command 25) and record 0108 made for that rate. The DSP's words end at 1, so the
  S66's is 1.3 dB quieter than at 8 kHz.
- **The CF75** plays on a stereo headset too, which its stock refuses.

Recorded: the stock started in the emulator with the headset plugged in; each time it switched sound to the
headset, all its PMIC writes, reset included, were those of one request of its script (`stock_headset.py --run`).

| Phone | Firmware | Stereo headset | Mono headset |
|---|---|---|---|
| S66, S65, CX65, CX70, C65, C72, SL65, C75, ME75, CX75 | v34, v58, v50, v56, v56, v22, v53, v24, v22, v25 | the same | the same |
| M75, SP65, C6V | the dumps at hand | the same | the same |
| CF75 | v23 | silent: the stock refuses it | the same |
| M65, SK65 | v58, v50 | not recorded: this dump doesn't start; the emulated phone has no connector | – |

## Open questions

- The meaning of the kind byte values 1 and 3, the third count byte (4), and code 06 at [4,2] on
  the SL65 (fact 13).
- Whether the S1D13732 of the CX75 and M75 answers the identity check of fact 3 and has the
  S1D13716's card controller (fact 5): the stocks expect it to.
- How the SGOLD stocks identify the PMIC, if at all (fact 19).
- Whether any SGOLD board has an amplifier outside the PMIC.
- Light on the M65 and SP65 (fact 23).
