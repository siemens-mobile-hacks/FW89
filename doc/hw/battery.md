# Battery voltage: ADC and calibration

## Summary

The battery voltage reaches the PMB8876's measurement ADC (0xF4C00000, the stock firmware's
"AMC") on input M_1 through a resistor divider. FW89 converts it once normally and once with the
pre-amplifier input inverted, exactly as the stock firmware's start-up reading does
(`hal/src/adc/adc.c`), and turns the two codes into millivolts with the phone's own calibration
from EELITE block 67 (`platform/power/battery.c`, `platform/power/eelite.c`, read only). Without
the block it falls back to the nominal gain and the board's divider. FW89 doesn't charge: it reads
nothing about the charger here ([pmic.md](pmic.md), "Charger").

Results in the emulator (battery input emulated at 3700 mV): EL71 3715 mV, S75 3686 mV
(calibrated), 3704 mV on both nominally; the HAL suite `test/hal/suites/adc.c`, the host test
`test/host/platform/test_power.c` and `test/emu/power_test.py` check them.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | Stock start-up set-up (stock trace 0.8338 s): `ADC_CLC` = 0x100, then 0x108 (EDIS); `ADC_ANA_CTRL` \|= BG_PWUP (0x2); `ADC_CLK` = 0x0D04 (K = 4, L = 13); `ADC_CTRL` = ADCON. | el71 | Ghidra /es89/EL71 amc_en_clc A01AF878, A01D6568 (band gap), amc_setup A01AFAE8; stock trace (`--trace-io ADC`) | from stock code; verified (emulated) |
| 2 | Stock battery conversion: `ADC_CTRL` = 0x28000002 (ADCON \| ENSTOP \| MX = M_1), a wait of 0x28 (≈40 µs), `ADC_CTRL` = 0xA8000002 (\| START), wait for `ADC_STAT.READY`, read `ADC_DATA0`; then the same with INV: 0xA8000042. | el71 | Ghidra /es89/EL71 FUN_a01af938 (wait), ReadFromADC A01AFABC; stock trace | from stock code; verified (emulated) |
| 3 | Later the stock switches to triggered conversions (ENTRIG), synchronised with the radio; the emulator doesn't model them and returns a stale 0xF1A. FW89 uses single conversions only. | el71, s75 | stock trace; [../emu-gaps/2026-12-06-battery-adc-fixed.md](../emu-gaps/2026-12-06-battery-adc-fixed.md) | verified (emulated) |
| 4 | M_1 is the battery through a divider of 330 kΩ (to the battery) over 220 kΩ (to ground). | el71, s75 | bsp `lib/data/board/*.toml` `[analog]` (via boardgen `FW89_BOARD_ADC_BATTERY`, `fw89_board_adc[]`) | from the bsp; not measured on hardware |
| 5 | The codes are 12 bit centred on 0x800 for a ±1 V pre-amplifier output; the inverted conversion mirrors the normal one around the middle (normal + inverted ≈ 0x1000). | el71, s75 | emulator `qemu/hw/arm/pmb887x/adc.c`; HAL suite adc: 0xD37 + 0x2C9 = 0x1000 | verified (emulated) |
| 6 | Pre-amplifier gain on M_1: 0.44 (nominal). With fact 4, 3700 mV at the battery gives 0xD37 normally and 0x2C9 inverted. | el71, s75 | emulator `adc.c`; HAL suite adc | verified (emulated); hardware gain not measured |
| 7 | EELITE block 67 is the ADC ("AMC") calibration block; its version byte is 0 for an older layout and 1 for the one below. | el71, s75 | Ghidra /es89/EL71 FUN_a01ae194 (block 0x43 at A01AE1DC, message "Calibration Block") | from stock code |
| 8 | Layout version 1: byte 6 = number of calibration entries, byte 9 = n, entries from offset 0x1C + 4·n; each entry is type (1 byte), 1 byte, length (2 bytes), data. | el71, s75 | Ghidra /es89/EL71 FUN_a01ae000, FUN_a01ae568, getter FUN_a01ae520 | from stock code; both fullflashes parse this way |
| 9 | Entry type 0 is the battery channel: data = gain (u16, per 1000 codes), offset (u16, mV), and mV = code · gain / 1000 − offset. Type 2 is offset − code · gain / 1000; types 1, 3, 4 feed a temperature table. | el71 | Ghidra /es89/EL71 FUN_a01b11d0 (type 0), FUN_a01b0d34 and FUN_a01b0d7c (type 2) | from stock code |
| 10 | Values in the fullflashes used here: EL71 gain 3004, offset 6447; S75 gain 2987, offset 6419 (both version 1). The owner's S75 (SW v47) logged the same 2987 / 6419 in RAM boot (`power: battery calibration v1 gain 2987 offset 6419`), and its own backup's block 67 holds them, so FW89 read the right block on hardware. But the S75v40 fullflash, from another phone with a different EELITE, has the very same numbers, so they may be per model or per batch rather than per phone; that they are a factory calibration of each phone is no longer assumed. | el71, s75 | `test/host/platform/test_power.c` with `FW89_FULLFLASH_*` and on the owner's S75 v47 backup; owner's log 2026-12-06 | verified (fullflash, hardware); "per phone" doubtful |
| 11 | Which code the stock puts into fact 9 (the normal one, or one corrected with the inverted one) is not known. FW89 uses (normal + 0x1000 − inverted) / 2, which removes the ADC's offset if fact 5 holds; in the emulator it equals the normal code. | el71, s75 | — | inference |
| 12 | The EELITE partition: SG layout (S75: 128 KiB, header "EELITE" at the start, 16-byte index entries from the end, data with a trailing version byte, first valid entry counts) and NSG layout (EL71: 256 KiB, header in the last 32 bytes of the fourth 64 KiB block, 32-byte entries, blocks up to 16 bytes stored inline, the last valid entry counts). Entry states masked with 0xAAAAAAAA: 0xAAAAAA80 valid. | el71, s75 | bsp `unit/eeprom.c` (MIT); FW89's own reader `platform/power/eelite.c`, checked on both fullflashes | verified (fullflash) |

## Facts: the stock's battery gauge

Read in Ghidra /es89/EL71 and in the emulated RAM of both stock firmwares (T4.3: stock started
with the data cable, RAM read 30 s after start with `emu.py mon NAME xp` and `pmemsave`). The
"battery indicator" process is AKKU_ANZEIGE (process table A01D7284).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 13 | Interpolation tables ("type 1"): a descriptor (+8 input shift, +9 output shift, +0xC input offset, +0x10 output offset, +0x14 a sub-structure with the segment count at +8 and the segments at +0xC). A segment is 0x1C bytes: x0, x1, y0, y1 (32 bit), a slope word, then the indices of the previous and next segment (0xFFFF at the ends). The result is piecewise linear between (x0, y0) and (x1, y1). | el71 | Ghidra FUN_a01ae894 (case 1) and its helpers; segment layout from the emulated RAM | from stock code; verified (emulated) |
| 14 | Each battery type has two voltage curves, an idle one and one for a loaded battery (chosen by flag A8E07367; FUN_a01a7a18 decides which cut-off applies). The type comes from GetBattTypeByIndex (FUN_a01a64dc); the pointer pairs are at A01D9C14 (8 bytes per type). The curves are built in RAM at start; the descriptors in flash point there. | el71 | Ghidra FUN_a01a8550, FUN_a01a64dc, table A01D9C14 | from stock code |
| 15 | **The curve maps mV to "used capacity" in per mille.** EL71, type 2 (the type the stock picks in the emulator), idle: 3398→1000, 3590→970, 3641→956, 3657→941, 3669→913, 3694→870, 3734→799, 3769→698, 3787→598, 3814→499, 3867→399, 3925→299, 3997→186, 4141→0. Loaded: 3046→1000 … 4037→0 (12 points). | el71 | emulated RAM A8F5F14C (idle), A8F5F2D4 (loaded); descriptors A01DEDCC, A01DEDF4 | verified (emulated) |
| 16 | The S75's stock holds the same set of curves (twelve types, the EL71's type-2 pair among them) and picks another one in the emulator. Idle: 3452→1000, 3548→986, 3613→971, 3649→957, 3662→943, 3681→900, 3711→857, 3738→800, 3771→700, 3786→600, 3812→500, 3839→443, 3920→300, 3999→171, 4139→0 (loaded: 3129→1000 … 4028→0, 17 points). | s75 | emulated RAM A8E9591C (idle), A8E95AC0 (loaded); descriptor pointers at A8D03784/A8D03788 → A042F1B8, A042F1E0 | verified (emulated) |
| 17 | **Capacity:** capacity = 100 − 100 · T(mV) / T(cut-off), clamped to 0–100, where T is the curve of fact 15 and the cut-off the idle one (fact 19). Without a charger the stored capacity only goes down: a higher result is ignored (A8D8378A keeps the minimum). With a full charge (charger state 3 in FUN_a01a892c) it is set to 100. | el71 | Ghidra FUN_a01a85d0, FUN_a01a86c8, FUN_a01a892c | from stock code |
| 18 | **Shown level** (RamCap, A8D83788) = the capacity through a second table (A01D9BF4, output shifted by 4): 0–50 → 0–60 %, 50–80 → 60–90 %, 80–100 → 90–100 %, linear in between. The S75's flash has the same segments (A03F7AE8). | el71, s75 | Ghidra FUN_a01a8598; table A01D9B74; S75 fullflash search | from stock code; S75 by pattern |
| 19 | **Cut-off (battery empty):** the battery counts as empty when the measured voltage is at or below the cut-off: the idle one, or the loaded one under load. Defaults from the battery parameter block (pointer A8D8385C → A01DA1DC on the EL71, A8D0379C → A0418920 on the S75), +0x36 idle and +0x38 loaded: **EL71 3480 and 3400 mV, S75 3450 and 3350 mV**. The stock adapts them at run time from the battery type and a correction (FUN_a01a9d00), limited to +0x2A..+0x2C (EL71 3260–4050, S75 3235–4050) for the idle one and +0x2E..+0x30 (EL71 3210–3720, S75 3190–3640) for the loaded one, otherwise back to the default. In the emulator the adapted values were EL71 3597/3530 and S75 3357/3283 mV. | el71, s75 | Ghidra FUN_a01a3c4c, FUN_a01a44cc, FUN_a01a4318; flash blocks; emulated RAM A8D83858, A8D03798 | from stock code; verified (emulated) |
| 20 | Empty and no charger: capacity is forced to 0 (FUN_a01a96cc) and the empty handling starts (FUN_a01a8f24(1), fact 25). The empty test (FUN_a01a4318) compares only the measured voltage with the idle or loaded cut-off (fact 19); the level plays no part. FUN_a01a96cc returns at once while the state byte is already 5 (empty), so the empty state is kept; FUN_a01a9724 clears it (state 3, fact 26). | el71 | Ghidra FUN_a01a9220 → FUN_a01a4318, FUN_a01a96cc | from stock code |
| 21 | **Levels:** the shown level becomes 0–10 steps: above 90 → 10, 80 → 9, 70 → 8, 60 → 7, 50 → 6, 40 → 5, 30 → 4, 20 → 3, 10 → 2, 5 → 1, else 0. When it drops to 0 (5 % or less) without a charger, the stock raises its **low** message (FUN_a01a8ef8 → A09E2955, fact 25), not the empty one; if a flag (A01A918C's word) is set, the low message is cleared instead (A09E296D). At level 0 with a charger it clears both the low and the empty message (FUN_a01a8ef8(0), FUN_a01a8f24(0)). | el71 | Ghidra FUN_a01a8f40, FUN_a01a8fbc, FUN_a01a903c; Thumb A09E2954–A09E29B6 | from stock code |
| 22 | A value set to 5 when the capacity is below 11 and 60 otherwise (A8E0736C) is most likely the measuring period in seconds. | el71 | Ghidra FUN_a01a9200 | inference |
| 23 | In the emulator the stock EL71 measured 3746 mV (A8D83792) and showed 15 % (capacity 13, curve result 21): the emulated battery is near empty for the stock gauge. | el71 | emulated RAM A8D83784–A8D83794 | verified (emulated) |
| 24 | **The owner's EL71 under FW89's load** (RAM boot e87b5ca, radio on receive-only, screen at level 1, layer 1 idle): the calibrated reading fell from 3861 mV (powerd's first reading, before the services start) to 3777 mV within 20 s and to 3704 mV by 150 s, while the phone stayed cool; the owner says the battery may be old. Through the idle curve that is capacity 59 → 14. A drop this fast with a cool phone is the cell's sag under a modest load, not charge used. | el71 | owner's log 2026-12-11 (calibration v1 gain 2904 offset 6218, [el71-hardware-run-1.md](el71-hardware-run-1.md) fact 9) | verified (hardware: values); cause: inference |
| 25 | **The low and empty messages** (Thumb stubs, pointers at A01D4BA0, A01D4BAC, A01D4BB8, A01D4BC4): A09E2955 sets the word A8EBB8EC to 1 and sends GBS message 0x6160 to process 0x4209; A09E296D sets it to 0 and sends 0x6161. A09E2987 sets A8EBB8F0 to 1 and sends 0x567D; A09E299F sets it to 0 and sends 0x567E. FUN_a01a8ef8(1/0) reaches the first pair (low on/off), FUN_a01a8f24(1/0) the second (empty on/off); both do nothing while the word at A8D837B0 is set. So the stock has an explicit "empty cleared" message. | el71 | Ghidra headless on /es89/EL71: FUN_a01a8ef8, FUN_a01a8f24, the stubs disassembled as Thumb | from stock code |
| 26 | **The empty state ends when charging starts:** FUN_a01a3978 (from the battery process's handler FUN_a01a98d4; it sets a "charging started" flag at +0x28 of its block the first time) calls FUN_a01a9724, which sends low off and empty off (fact 25) and sets the state byte to 3. Nothing in the functions read here clears the empty state on a rising voltage: without a charger the capacity only falls (fact 17). FUN_a01a92b0 sends empty on again every 20 counts and after 60 sends MODEMAN_SendCmd (most likely the switch-off). | el71 | Ghidra FUN_a01a3978, FUN_a01a9724, FUN_a01a92b0 | from stock code; "charger connected" and "switch-off": inference |
| 27 | **The stock S68 at the emulator's battery** (S68 v31, the owner's fullflash; emulator 3700 mV on M_1): its start-up conversion reads 0xD37/0x2C9 as FW89's does (3631 mV through this phone's calibration, gain 2931, offset 6284), then the stale 0xF1A (fact 3). RamCap (A8D036D6, swilib v52 address, the same layout in v31) is 2 at 60 s and still 2 at 596 s; the idle screen's battery icon shows a sliver; no warning on screen, no switch-off in 10 minutes. 2 % is what facts 15–18 give for 3631 mV with its adapted idle cut-off 3529 mV ([board-s68.md](board-s68.md) fact 17). | s68 | emulator, `--trace-io ADC`; RAM A8D036D0–A8D036E2; screenshots | verified (emulated) |

## Facts: the board temperature (AMC channel 3)

Traced 2026-12-11 for the transmit power's temperature state ([gsm-l1-calibration.md](gsm-l1-calibration.md)
facts 28, 33, 38), in Ghidra /es89/EL71 (read only), in the flashes and in the emulator with
`--trace-io ADC --trace-time` on the stock EL71v45 and S75v40 (data cable, the emulator's default
inputs). No value is recorded here; the tests read them from the flash at run time.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 28 | **The sensor and the input.** `amc_setup` (A01AFAE8) selects the ADC set-up of AMC channel n through `adc_init_ch` (A01B30D4), which writes `adc_channels[k]` (A01DEEDC, u32) into ADC_CTRL's low bits: channel 3 → k = 2, 0x4018 (MX 0x18, TC 120 µA), and with flag 0x4000 → k = 9, 0x4058 (the same with INV). Channels 1 (battery temperature) and 4 (VCXO temperature) select the same 0x4018/0x4058, channel 0 (battery) 0x0002/0x0042, channels 2 and 5 M_7 with 210, 120 or 60 µA. MX 0x18 is +M_0 −M_9 (the emulator's `ADC_CH_M0_M9_B`; the bsp header's `ADC_CTRL_MX_M0_M9_B` reads 0x12, the stock writes 0x18). M_0 is `TVCXO`, the NTC beside the crystal, M_9 `BREF`, the 15 kΩ 1 % reference ([board-el71.md](board-el71.md) facts 24, 26; [board-s75.md](board-s75.md) fact 15; [board-s68.md](board-s68.md) fact 37): the board's only temperature sensor; the current source is the only bias, set in ADC_CTRL itself (TC); no switch is drawn on M_0. The same 56-byte table is in S75v40 at A042F418 and S68v52 at A03FD18C. `GetAkku(4, …)` doesn't even read channel 4's own results: its map row is channel 3's on all three phones, so the VCXO temperature the AFC takes is the board temperature ([gsm-l1-rf.md](gsm-l1-rf.md) fact 30). | el71, s75, s68 | Ghidra amc_setup, adc_init_ch, bytes A01DEEDC; flash search | from stock code |
| 29 | **The start-up reading** (`FUN_a01af938` over the list at A01D9140, from `ReadFromADC` A01AFABC): channels 0, 4, 1, 3, 2, 5, each once normally and once inverted, single conversions. Each: ADC_CTRL = 0x28004018 (ADCON, ENSTOP, MX, TC) for channel 3, a wait of 0x28 (`thunk_FUN_0008a054`; 44.5 µs in the trace), 0xA8004018 (START), READY, DATA0; then 0x28004058 / 0xA8004058. The emulator answers 0x9BA and 0x646 at its default inputs (EL71 0.8344 s, S75 0.8314 s, three pairs each: channels 4, 1, 3). The stock also rewrites BUFSIZE around each selection (`amc_set_count`), which a single conversion doesn't use. | el71, s75 | Ghidra; T-TEMP-EL71, T-TEMP-S75 | from stock code; verified (emulated) |
| 30 | **The offset.** An inverted conversion stores (normal + inverted) / 2 − 0x800, the ADC's offset, not a value (`FUN_a01af938`). One offset serves every channel: AMC result entry 0x14 (channel 4's column 0, map A01D8F6C), clamped to ±30 (a non-fatal pickoff 0xE/0xF beyond), subtracted from each channel's code (start-up `FUN_a01ae79c`, cycle `FUN_a01ad018`). Channel 4 measures the same input as channel 3 (fact 28), so the channel's own pair gives the same offset. | el71 | Ghidra | from stock code |
| 31 | **The cycle** (`FUN_a01ad754`, messages 0x1400–0x140F): every A8E09E90 ms, 30 000 in the emulated RAM (converted to TDMA frames, × 13 / 60), the AMC samples its channels with conversions triggered by the TPU (ENTRIG, 8-sample buffers; 75 a second at 2–7 s, then a group every 30 s in the trace). The results (26 entries of 8 bytes: +0 code, +2 value; double-buffered, `FUN_a01a71e8`, pointer A8D84358) hold per channel column 0 the offset, 1 the minimum, 2 the maximum and 3 the mean of the cycle's samples (`FUN_a01adc80`: sum / count), each converted. After the swap (0x140B) message 0x1411 runs the threshold monitors on the new table (`FUN_a01af36c` → `FUN_a01af13c`). | el71 | Ghidra; emulated RAM A8E09E90, A8D84358 | from stock code; verified (emulated) |
| 32 | **The conversion.** EELITE 67 (fact 8) entries of type 1, 3 and 4 are the three temperature channels, each a u16 gain and a u16 offset. `FUN_a01ae568` stores every entry by its type, so the last one of a type counts (the S68 holds three sets of five). The converters (table A01D905C: [5] type 1 `FUN_a01b1110`, [7] type 3 `FUN_a01b10b8`, [8] type 4 `FUN_a01b1168`): v = gain · code / 1000 − offset, taken as a signed 16-bit value (the flashes' offsets are negative numbers stored as u16), then the NTC table (fact 33); 0xFFFE without the entry. Block 67's mapping count (byte 7) is 0 in all three flashes. | el71, s75, s68 | Ghidra; the three flashes (`tmp/`, not kept) | from stock code |
| 33 | **The NTC table** (`FUN_a01b0fa8` with A01DDDCC, 0xDC bytes): 110 s16 values, strictly falling, one per °C from −30 °C; the result in 0.1 K is 2430 + 10·i + tenths. A value at or above the first point gives 2430, one below the last 3530. Otherwise a binary search (lo 0, hi 110; mid = (lo + hi) / 2, hi = mid when t[mid] < v, else lo = mid, while hi − lo > 1); with the last mid neither 0 nor 109: t[lo] = v gives lo, t[hi] = v gives hi, else lo plus ((t[lo] − v) · 10 / (t[lo] − t[hi])) & 0xFF tenths; with the last mid 109, 109 without tenths. The same 220 bytes (SHA-256 35f5e64a…aaa154) are in EL71v45 at A01DDDCC, EL71v41 at A01DD098, S75v40 at A041BB18 and S68v52 at A03E36D0. | el71, s75, s68 | Ghidra; flash search | from stock code |
| 34 | **The monitor's input.** The transmit loader registers the temperature monitor with (3, 3) and the battery's with (0, 3) (A0A76E46, A0A76E50; the AGC's own (3, 3) at A0A7886E); the byte map A01D8EF4 [10·a + b] gives result entry 0x13 (channel 3, column 3: the cycle's mean) and entry 3 (channel 0, column 3). A registration posts 0x1412, which runs the monitor at once on the current table. The rule is [gsm-l1-calibration.md](gsm-l1-calibration.md) fact 33; with block 15's temperature thresholds state 0 is below the low one, 1 between, 2 above the high one, with a step of hysteresis. | el71 | Ghidra; objdump of A0A76E00–A0A76E54, A0A78850 | from stock code |
| 35 | **The S68:** the same channel table (fact 28), NTC table (fact 33) and block 15 layout; EELITE 67 has three sets of five entries, the stock using the last. Its transmit stays refused (no block 27, [gsm-l1-calibration.md](gsm-l1-calibration.md) fact 29), so FW89 reads its temperature for the report only. | s68 | S68v52 flash | from stock code |
| 36 | **In the emulator the stock's temperature is a stale code.** From 1.87 s on the emulator never converts a triggered conversion and DATA keeps 0xF1A ([../emu-gaps/2026-12-06-battery-adc-fixed.md](../emu-gaps/2026-12-06-battery-adc-fixed.md)); both halves of channel 4's pair read 0xF1A, so the offset clamps to +30 and every code is 0xEFC. The EL71's result entries 0x11–0x13 hold code 0xEFC and value 2430 (−30.0 °C, the table's cold end) at 235 s, whatever M_0 is: the stock's temperature state stays 0. Its start-up pair (0x9BA/0x646) reads 21.6 °C on the EL71 and 22.0 °C on the S75 through each phone's calibration, which every flash's block 15 puts in state 1. | el71, s75 | emulated RAM A8D84550–A8D84617; [../emu-gaps/2026-12-11-stock-temperature-stale.md](../emu-gaps/2026-12-11-stock-temperature-stale.md) | verified (emulated) |

Traces (not kept): T-TEMP-EL71 `tools/emu/emu.py start <name> --device siemens-el71 --flash
EL71v45.bin --accessory data-cable --trace-io ADC --trace-time`, 235 s; T-TEMP-S75 the same with
S75v40lg1, 13 s.

**FW89's temperature** (`hal/src/adc/adc.c` `hal_adc_measure_temperature`,
`platform/power/temperature.c`, `power.c`): fact 29's pair under the ADC's lock (so the battery and
the temperature never convert together), fact 30's offset from the pair itself, fact 32's type 3
entry (the last one) and fact 33's table and search. The table comes from the stock region, where
`fw89img build-flash` copies it from the base (found by shape and SHA-256; `ntc-table`, type 3);
a RAM boot searches the stock firmware for it the same way. Layer 1 reads it every 30 s
(fact 31) and runs fact 34's monitor ([gsm-l1-calibration.md](gsm-l1-calibration.md) fact 28).
FW89 converts once per reading where the stock averages a cycle's triggered samples. `fw89
power-info` and `fw89 telephony report` print it.

**FW89's gauge** (`services/powerd`, T4.3) uses facts 15–19 per board: the board overlay's
`[battery]` table holds the idle curve and the default idle cut-off (`boards/*.toml`), FW89
computes capacity and the shown level as the stock does, holds the level while discharging,
and calls the battery empty only at the cut-off (under load at the default loaded cut-off,
`cutoff_loaded_mv`), keeping it empty until the charger changes (facts 20, 26); a low level
above the cut-off, down to 0 %, is only low (fact 21). It doesn't use the loaded curve, the adapted cut-off or the battery type
(FW89 has no battery identification): the curve is the one the stock picks in the emulator.
Since fact 24 the voltage it maps is an estimate of the unloaded voltage, with the drop under
load learned at the start and at changes of load, and the level falls by at most 1 point a
minute ([../powerd.md](../powerd.md), "Battery gauge").

## Sequence

1. `power_init()` at board start (`os/nuttx/boards/pmb887x/src/pmb887x_power.c`): fact 1, then
   find block 67 in the board's EELITE region (read from flash, never written) and parse fact 8.
2. Per reading (`power_battery_read()`): fact 2, under a lock; fact 11 and fact 9, or nominally
   (code difference · 1000 / 4095 / 0.44 · (330 k + 220 k) / 220 k).

## Open questions

- The hardware's real battery reading: compare `fw89 power-info` with a multimeter on a phone.
- Whether the stock corrects the code with the inverted conversion (fact 11).
- The temperature input and the charger's current (types 1–4) are not used in v1.
- Which battery type (fact 14) real phones report, and whether the stock switches curves at run
  time: FW89 uses the curve the stock picked in the emulator on each phone. Check with the
  stock's type variable on hardware before trusting the gauge's low end.
- The stock's adapted cut-off (fact 19) on hardware: FW89 uses the default cut-off.
- How much of fact 24's drop is the battery's age: the same battery under the stock firmware
  (its bars over 5 minutes, screen on), and `fw89 power audit` with the screen on, dimmed and
  off, tell how the reading follows the load.
