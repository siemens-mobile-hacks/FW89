# Triggered ADC conversions never convert: the stock reads its board temperature as -30 °C

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu, binary /workspace/pmb887x-emu/build-fresh/pmb887x-emu
  (`qemu/hw/arm/pmb887x/adc.c`)
- Found by: the board temperature task (2026-12-11, D38 amendment)
- Status: open

## What happens

The stock samples its AMC channels with conversions the TPU triggers (ADC_CTRL ENTRIG, 8-sample
buffers; [../hw/battery.md](../hw/battery.md) fact 31). The emulator's ADC converts only on a
START write with ENSTOP or FREQ set (`adc_io_write` → `adc_start_conversion`); in the triggered
mode nothing converts, so ADC_DATA keeps the last single conversion's code, 0xF1A, for the whole
run (the battery side of this is [2026-12-06-battery-adc-fixed.md](2026-12-06-battery-adc-fixed.md)).

For the board temperature (AMC channel 3: +M_0 −M_9 with the 120 µA source, fact 28) both halves of
the offset pair read 0xF1A, the offset clamps to +30 (fact 30), every code is 0xEFC, and through
each phone's calibration that is above the NTC table's first point: the stock's channel 3 holds
243.0 K (−30.0 °C) from its first cycle on (fact 36), whatever `analog.M_0` says. Its transmit
power's temperature state therefore stays 0 (below block 15's low threshold) in every emulator
run. Only the start-up single conversions see the input: 0x9BA/0x646 at the default 9300 Ω,
21.6 °C (EL71) and 22.0 °C (S75), which is state 1.

FW89 reads the sensor with single conversions, so it sees the input: at the default board it is in
state 1, one ramp profile further on than the stock on map entries with bit 15
([../hw/gsm-l1-calibration.md](../hw/gsm-l1-calibration.md) facts 33, 38). On the EL71 at DCS 512
(map entry with bit 15) `tx_power_test.py`'s comparison at the default board finds the ramp RAM
different in 7 words (0x3B8, 0x3BC, 0x3C0, 0x3CC, 0x3D0, 0x3D4, …), everything else equal.

## What should happen

A triggered conversion converts the selected input at each trigger and fills the buffer, as the
single conversion does; the stock's channel 3 then follows `analog.M_0`. On hardware the stock's
temperature state follows the board's temperature (the stock code, facts 31–34).

## Minimal reproducer

```sh
E="python3 tools/emu/emu.py"
$E start emu-temp --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --accessory data-cable \
	--trace-io ADC --trace-time
# after 40 s of phone time (the trace's last timestamp):
$E mon emu-temp xp /1wx 0xA8D84358          # the current AMC result table
$E mon emu-temp xp /32hx <that address + 0x80>   # entries 0x10-0x13: 0x0efc 0x097e ...
grep -c 'ADC_DATA0' build/run/emu-temp/trace.log
grep 'ADC_DATA0' build/run/emu-temp/trace.log | awk '{print $6}' | sort | uniq -c | sort -rn | head -3
$E stop emu-temp
```

Entries 0x11–0x13 (channel 3's minimum, maximum and mean) show code 0x0EFC and value 0x097E
(2430, 0.1 K) with M_0 at 9300 Ω and with any other `analog.M_0` in a board file that extends
`siemens-el71` (the emulator's `--device` takes a path).

## Effect on FW89

`test/emu/tx_power_test.py` can't compare FW89's temperature state with the stock's at the
emulator's default input: the stock's reading is the stale code. The test runs both on a board
file whose M_0 makes FW89 read what the stock reads, 243.0 K (`analog.M_0` 20 kΩ: the code
clips at full scale, also above the table's first point), so both are in state 0 and the ramps are
compared as before. FW89's own reading at other inputs (states 1 and 2) is checked without the
stock: the host test `test_temperature` (the phone's calibration and table at run time) and the
emulator test's FW89-only runs at 9300 Ω (about 22 °C, state 1) and 3 kΩ (about 63 °C, state 2). Whether the stock moves to
state 1 or 2 on a warm phone and FW89 with it is a hardware check.
