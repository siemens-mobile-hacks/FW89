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

## Sequence

1. `power_init()` at board start (`os/nuttx/boards/pmb887x/src/pmb887x_power.c`): fact 1, then
   find block 67 in the board's EELITE region (read from flash, never written) and parse fact 8.
2. Per reading (`power_battery_read()`): fact 2, under a lock; fact 11 and fact 9, or nominally
   (code difference · 1000 / 4095 / 0.44 · (330 k + 220 k) / 220 k).

## Open questions

- The hardware's real battery reading: compare `fw89 power-info` with a multimeter on a phone.
- Whether the stock corrects the code with the inverted conversion (fact 11).
- The temperature input and the charger's current (types 1–4) are not used in v1.
