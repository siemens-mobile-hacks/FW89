# Battery and other analog inputs are fixed for the whole run

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bsp e0a5937), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task T0.2
- Status: fixed in pmb887x-emu 2f6ddc8e2e (qemu 8f5e126e3e, bsp 43e8e23): the battery is a board
  peripheral, `[peripheral.BATTERY] type = "battery" voltage = 3700`
  (`bsp/lib/data/board/include/mixins/siemens-analog.toml`), whose `voltage` a board file sets at
  start and `qom-set /machine/peripheral/BATTERY voltage MV` changes while the phone runs
  (`qemu/hw/analog/battery/battery.c`); `VCXO_TEMP`'s `temperature` likewise. 2026-12-18, FW89
  EL71 debug image: started at 3800 mV powerd read `raw=3802`; after `qom-set ... voltage 3500`
  the next reading was `raw=3502`. `tools/emu/emu.py` now starts every phone at its `BATTERY_MV`
  (3800 mV, `--battery`), so no test meets "Battery low"; see "Since the fix" below.

## What happens

The ADC inputs come from the board's `[analog]` table, read once at machine creation
(`qemu/hw/arm/pmb887x/board/analog.c`); there is no property or monitor command to change them
later. Both the ELKA and the x75 include set `M_0` = 9300 Ω, `M_1` = resistor divider
330 k/220 k with value 3700, `M_7` = 14800 Ω, `M_9` = 15000 Ω.

With the stock firmware (`--trace-io ADC`, runs of about two minutes) almost every conversion
returns `ADC_DATA0` = 0xF1A (3866): EL71 1654 of 1665 reads, S75 1607 of 1618. The other 11
reads on each phone (0x9BA, 0x646, 0xFFF and others) all fall within 0.83–0.84 s of start. Both phones show a battery icon with one bar, unchanged
for the whole run.

## What should happen

On a phone the battery voltage falls while it runs and rises while it charges; the firmware's
gauge, low-battery warning and shutdown follow it. A test needs to set the battery voltage (and
the charger's) while the phone runs.

## Minimal reproducer

```sh
E="python3 tools/emu/emu.py"
$E start emu-adc --device siemens-s75 --flash "$FW89_FULLFLASH_S75" --trace-io ADC --trace-time
$E wait emu-adc --seconds 40
grep -c 'ADC_DATA0' build/run/emu-adc/trace.log
grep 'ADC_DATA0' build/run/emu-adc/trace.log | awk '{print $6}' | sort | uniq -c | sort -rn | head
$E shot emu-adc tmp/battery.png                  # one bar
$E stop emu-adc
```

## Effect on FW89

The battery gauge can be checked at one fixed level only. Low-battery warning, low-battery
shutdown and the charging screen (D10 "Power") can't be tested in the emulator.

**powerd (T4.3):** the gauge is checked in the emulator at the fixed level only (EL71 3715 mV →
19 %, S75 3686 mV → 13 %, S68 3631 mV → 3 %). The filter, the held level, the low and empty
alerts and the switch-off are tested on simulated discharges in `test/host/powerd`, and in the
emulator with a voltage faked inside powerd (`fw89 powerd fake-mv`), after the ADC
([../powerd.md](../powerd.md)).

**The S68 (2026-12-11):** the emulator converts M_1 with the nominal gain, and each phone corrects
the code with its own calibration (EELITE block 67, [../hw/battery.md](../hw/battery.md) facts
9–10). The owner's S68 (gain 2931, offset 6284) turns the emulator's 3700 mV into 3631 mV: near
empty for the stock (RamCap 2 %, a sliver in the icon, battery.md fact 27) and for FW89 (3 %, the
low alert), though above both cut-offs, so neither switches off. The value can be set at start,
not changed later: `pmb887x-emu --device` also takes a path to a board TOML, and one that
`extends` the bsp's board file could set `analog.M_1`'s `value` (the bsp's include sets 3700;
`board.extends` is resolved relative to the file's own directory, `board/board.c`). Not tried;
FW89's tests keep the bsp's board.

**The S75 (2026-12-17):** with the current S75 fullflash's calibration (gain 2987, offset 6419) the
same 3700 mV reads 3674 mV, 10 %: powerd raises the low alert, and "Battery low" comes up after
the boot screen and stays over whatever screen is next until a key closes it. Over the video
screen it refused every direct transfer (`gfx-yuv: layer`) and showed in the video tests'
screenshots (the orient and overlay failures). `test/emu/video_test.py` closes it as a user
would, as `ramboot_test.py` does for the S68.

## Since the fix (2026-12-18)

`emu.py start` writes `build/run/NAME/board.toml`, which extends the device's board (a name, a path
or a `+variant`) and sets the battery to `--battery MV`, by default `BATTERY_MV` = 3800 mV, above
every board's low level (0 keeps the board's 3700 mV). Readings at 3800 mV: EL71 3802 mV, 55 %; S75
3772 mV, 37 %; S68 3831 mV, 64 % (powerd_test). The tests' handling of "Battery low" went:
`uidemo.close_low_battery` (a soft key, then `powerd fake-mv 3900`) became
`uidemo.boot_screen_gone`, which waits for the boot screen and fails if "Battery low" is up; the
soft-key steps in `logs_test`, `key_click_test`, `restart_test`, `power_test` and `ramboot_test` and
`powerd_test`'s own 3800 mV board file are gone. powerd's low, empty and charging levels are still
faked inside powerd (`fw89 powerd fake-mv`), which tests the policy after the ADC;
`test/emu/sgold_charge.py` drives the S66's battery with `qom-set`. `power_test` expects
`BATTERY_MV`; `tools/emu/haltest.py` starts with `--battery 0`, as its ADC suite checks the
board's own voltage.
