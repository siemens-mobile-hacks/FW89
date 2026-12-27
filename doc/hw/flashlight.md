# LED flashlight (torch)

## Summary

Five of the emulator's phones have a flash LED a firmware can use as a torch: the EL71, CL61, S75,
SL75 and M81. The LED hangs on the backlight's boost voltage (VBOOST) and has two switches: a steady
one, limited to a small current, and a trigger that adds a low resistance for the camera flash. **The
torch is the steady switch plus VBOOST, with the trigger left low.** On the EL71 (and by its firmware
the CL61) the steady switch is SGOLD2 GPIO 63. On the S75, SL75 and M81 it is GPIO3 of the ATI W2182,
register 0x41C. The E71, M72, S68, C81 and all SGOLD phones have no torch.

The stock treats the torch as one more light next to display and keypad: on or off, no brightness, no
timeout of its own. The one point that needs care is the shared boost, which must run while any of
the lights is on and may stop only after the last one.

FW89 has no torch yet; "Adding it to FW89" lists what an implementation has to change.

Inputs: Ghidra projects in `/workspace/ghidra-projects` (program versions in "Function names"), the
clean dumps, the schematics in `/workspace/reference/schematic`, and emulator runs of 2026-12-25
(pmb887x-emu-latest, `--sim none --trace-io GPIO,PMIC,MMICIF --trace-time`). In those runs gdb
stopped the stock at a light request a key press had caused and changed its arguments to the
torch's, so the stock's own light task did the rest. Nothing here was tried on a phone.

## Which phones

| Phone (HWID) | Torch | Steady switch | Flash trigger | VBOOST switch | Basis |
|---|---|---|---|---|---|
| EL71 (0x28) | **yes** | GPIO 63 `LED_FL_EN` | GPIO 112 `LED_FL_TRIG` | LIGHT_CONTROL (0x14) bit 2 | facts 1, 5–9 |
| CL61 (0x27) | **yes**, but its own dump doesn't light it | GPIO 63 | GPIO 112 | SUPPLY_ENABLE_2 (0x07) bit 2 | facts 1, 10; no schematic |
| S75 (0x20) | **yes** | W2182 GPIO3 | W2182 GPIO17 | LIGHT_CONTROL bit 2 | facts 1, 11–15 |
| SL75 (0x2E) | **yes** | W2182 GPIO3 | W2182 GPIO17 | LIGHT_CONTROL bit 2 | facts 1, 5, 16 |
| M81 (0x25) | **yes** | W2182 GPIO3 | not checked | LIGHT_CONTROL bit 2 | facts 1, 16; no schematic |
| C81 (0x2C) | no | – | – | – | facts 1, 3 |
| E71 (0x2D), M72 (0x2F), S68 (0x24) | no | – | – | – | facts 1, 2 |
| C65, C72, C75, CF75, CX65, CX70, CX75, M65, M75, ME75, S65, S66, SK65, SL65 | no | – | – | – | fact 4 |
| CL61A, SK65RU, SL98, SX1 | not examined | | | | emulator boards without a Ghidra project here |

## Facts

### The light service and the phones

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **The stock's light table says which lights a phone has**, by hardware ID. Light 0 is the display, 1 the keypad, 2 a PWM light, 4 the torch, 6 the slider/status light, 7 the camera flash. The torch is present for HWID 0x27 and 0x28 in the EL71, E71, M72 and CL61 builds, for 0x28 in the S68v52 and C68 builds, always in the S75, SL75, M81, C81F and S120 builds, and in the C81 build for every HWID except 0x24 and 0x2C. So a build that has torch code doesn't prove the phone has the LED | SGOLD2 | `light_get_hw_config` (addresses below), its code run in Unicorn for every light and HWID over each dump | from stock code |
| 2 | HWIDs of the phones, from their own dumps: S75 0x20, S68 0x24, M81 0x25, CL61 0x27, EL71 0x28, C81 0x2C, E71 0x2D, SL75 0x2E, M72 0x2F. With fact 1 the E71, M72 and S68 have no torch. The S68's schematic has no flash LED nets either ([board-s68.md](board-s68.md) fact 56) | SGOLD2 | `tools/re/stock_hwid.py` | from stock code |
| 3 | The C81's schematic draws the flash LED circuit, marked "Only for Hawk" with its parts not fitted, which agrees with fact 1's exception for 0x2C | c81 | C81 schematic p25 | schematic |
| 4 | **No SGOLD phone has a torch light.** Their tables hold the display and the keypad, on some phones also light 2, on the baseband's PWM. Their "flash" menus belong to the clip-on accessory, which wasn't examined | SGOLD | `light_get_hw_config` and `light_get_channel` of each project (addresses below); on the S66 `illu_unit_config` | from stock code |

### Circuit

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 5 | VBOOST → R4903 → flash LED → V4903 (gate `LED_FL_EN`) → R4904 → GND. A transistor sensing R4904 limits the steady current. `LED_FL_TRIG` switches V4904, which puts 11R in parallel: the camera flash current. Both gates have pull-downs. R4904 is 75R on the EL71 and 56R on the S75 and SL75 | el71, s75, sl75 | EL71 p22/sheet49, S75 and SL75 p26/sheet49; [board-el71.md](board-el71.md) facts 52, 63, [board-s75.md](board-s75.md) fact 45 | schematic |
| 6 | The steady LED current is about 0.65 V / R4904: 9 mA on the EL71, 12 mA on the S75 and SL75. Such a current is harmless when left on; the trigger's is not | el71, s75, sl75 | fact 5 | inference |
| 7 | `LED_FL_OFF` (GPIO 43, T_OUT0) follows the GSM transmitter. It blanks only the trigger path, and the boost if VSIM1CTRL is high as well. It can't switch the torch off | el71, s75, sl75 | fact 5's sheets; [board-el71.md](board-el71.md) facts 49, 50 | schematic |

### EL71 and CL61

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 8 | **On:** GPIO 63 = 0x0700 (manual output, high), then VBOOST, unless it already runs: LIGHT_ENABLE 0C = 07, LIGHT_CONTROL 14 = 3E, a short sleep, 0C = 05 (the backlight's own start, [backlight.md](backlight.md) fact 1). **Off:** if every other light is at zero, first the boost off (14 = 3A), then GPIO 63 = 0x0500. GPIO 112 isn't touched; at start the stock leaves it in ALT4 (0x0050), level low. Traced: GPIO 63 high at 23.040 s and low at 58.763 s with the boost already running for the keypad; the order with the boost off is from the code | el71 | EL71v45 `camflash_set_enable` A052160C, `light_all_levels_zero` A0519510, `light_boost_power_down` A051947C; emulator trace | from stock code + trace |
| 9 | **The display's timeout leaves the torch lit.** Torch on at 14.21 s; the backlight then faded to 12 = 13 = 00 at 35.12 s and 14 = 3A was *not* written, up to the end of the run at 56 s. Without the torch 14 = 3A follows the fade (21.60 s in the other run). In the same 42 s the torch didn't go off by itself | el71 | emulator trace; `light_set_level` A051956C | from stock code + trace |
| 10 | **The CL61's dump accepts the torch request but never lights the LED.** Its table has the torch for 0x27 (fact 1), but its `camflash_init` takes the pins only for HWID 0x28, and `camflash_set_enable` does nothing without that. In the emulator (HWID 0x27) the power budget granted the request and GPIO 63 stayed low. The EL71v45 build accepts 0x27 and 0x28 alike, so the CL61 is meant to have the same wiring; that its LED is on GPIO 63 is an inference. The CL61 starts VBOOST with 07 = 0D (bit 2), not LIGHT_CONTROL | cl61 | CL61 dump `cl61_2`, `camflash_init` A0AB00B0, `camflash_set_enable` A0AB0294; EL71v45 `camflash_init` A0521424; emulator trace | from stock code + trace; wiring: inference |

### S75, SL75 and M81

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 11 | **The torch is W2182 register 0x41C bit 3** (GPIO3's level); bit 19, its output enable, is already set by the chip's set-up ([w2182.md](w2182.md) facts 13, 14). On: read 0x02080000, write **0x02080008**. Off: read 0x02080008, write **0x02080000**. Each time the stock then repeats the same write and writes 0x424 back unchanged (0x000013F7) | s75 | S75v47 `w2182_set_torch_led` A020DD1C, `w2182_set_gpio` A020DA90; emulator trace, on at 15.180 s, off at 15.277 s | from stock code + trace |
| 12 | **The chip's registers are out of reach in the pin bypass**, where the stock (and FW89) keeps the chip to draw. For each switch the stock leaves the bypass (GPIO 87 low), writes, and returns (GPIO 87 high), about 95 ms in all, most of it its full chip set-up. The LED keeps its state in the bypass | s75 | emulator trace (GPIO 87 low 15.133 s, high 15.227 s; low 15.228 s, high 15.324 s) | from stock code + trace; LED state in the bypass: inference |
| 13 | The light task asks for the W2182 first and switches the LED when the chip is granted; if it is refused the torch doesn't change. While it uses the chip it holds it under the name "Light" | s75 | S75v47 `Illumination_HandleMessage` A020E964, `w2182_claim` A02AD00C, `w2182_release` A02ACEE8 | from stock code |
| 14 | VBOOST follows the EL71's rule: started after the LED switch unless it already runs, stopped before the LED switch when every other light is at zero. Traced: with the torch on, the backlight faded to 00 at 47.91 s and 14 = 3A didn't follow | s75 | S75v47 `camflash_set_enable` A02B0880, `light_all_levels_zero` A0210850; emulator trace | from stock code + trace |
| 15 | A W2182 that is powered but not set up lights the LED as soon as VBOOST runs, and its reset pulse puts GPIO3 back to that state | s75 | [board-s75.md](board-s75.md) fact 47 | hardware |
| 16 | The SL75, M81, C81 and C81F builds have the same torch routine on the same W2182 pin, GPIO3. Whether the SL75's and M81's chip set-up leaves 0x41C at the S75's 0x02080000 wasn't read, so set bit 3 by read-modify-write there. The emulator can't check it: its SL75 and M81 boards have no W2182, and the stock switches off when the torch request takes the chip out of the bypass | sl75, m81 | `w2182_set_torch_led` (addresses below); emulator runs, SL75v52 and M81v51 | from stock code |

### Limits

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 17 | The torch takes only on and off: any level above 0 is on, and the fade time is ignored. The menu action reads the torch's level and requests the opposite, 100 or 0 | SGOLD2 | EL71v45 `MenuAct_POCKET_LAMP` A06F6616, `SetIllumination` A04BD61C, `camflash_handle_message` A05208DC | from stock code |
| 18 | Before switching on, the light service asks the power supervisor for current, and leaves the torch off when it is refused; the supervisor can also take it back later, which switches the torch off. The request is a peak followed by a steady value: 250 then 60 on the EL71 and CL61, 200 then 80 on the S75, 200 then 70 on the SL75. The unit is presumably mA drawn from the battery | el71, cl61, s75, sl75 | EL71v45 consumer records A01D7EA4 (0x27, 0x28), A01D7E14 (0x20), A01D7E5C (0x2E); `Illumination_RequestPower` A0520540, `pwcs_check_consumer_allowed` A01A5404 | from stock code; unit: inference |
| 19 | The stock's abnormal exit drives GPIO 63 and GPIO 112 low | el71 | EL71v45 `camflash_reset_pins` A0521CD8 | from stock code |

## Adding it to FW89

These are recommendations, not facts. All of them follow from the numbered facts.

### Shared by all phones

- **Give VBOOST two users, display and torch**, in `hal/src/light/light.c`. Today
  `hal_light_display(0)` always stops the boost, so the first screen timeout would switch the torch
  off. With the torch on it should write the sinks to 0 and leave the boost running (facts 9, 14);
  the boost stops when both users are off.
- **Order.** On: LED switch, then the boost if it isn't running. Off: if the display is dark the
  boost first, then the LED switch.
- **`hal_light_boost_off()` stays the emergency stop.** It must clear the torch's state too, since it
  darkens the LED whatever the switch does. Shutdown, restart and the hand-over to the updater need
  it, and so does a crash on the S75, where the chip keeps GPIO3 high.
- **Never raise the trigger.** GPIO 112 (EL71) and W2182 GPIO17 (S75) stay low (facts 5, 6).
- **No brightness.** Offer on and off. The sleep code must treat a lit torch like a lit display.
- **An automatic off after some minutes and a refusal at low battery** are worth having: the stock
  has no timeout, only its power supervisor (facts 9, 18), which FW89 lacks.
- Board data: say in `boards/<board>.toml` `[light]` whether a board has a torch and on which path
  (`gpio` or `w2182`), so boards without one report -ENODEV.

### EL71 (and a CL61 board)

1. Leave GPIO 63 and 112 in `rest_low`, so every start begins with the LED off.
2. On: GPIO 63 manual output high, then the boost by fact 8 if needed. Off: the reverse.
3. A CL61 board would need `boost = "vboost"` (fact 10) and a check of the wiring on a phone.

### S75 (and SL75 or M81 boards)

1. **Leave the bypass, write, return.** `hal_w2182_bypass(false)`, read 0x41C, change bit 3, write,
   read back, `hal_w2182_bypass(true)`. FW89 needs no new chip set-up for it; `hal_w2182_dump()`
   already makes the same round trip. No DIF frame may run meanwhile, so it needs the display's lock.
2. **D46 has to change** from "GPIO3 reads low" to "GPIO3 reads as the torch wants it, driven as an
   output". `recheck_flash()` in `hal/src/w2182/w2182_chip.c` stops the boost and clears
   `flash_held_off` when it reads bit 3 set, so with the torch on the next `hal_w2182_bypass(false)`
   would darken both the LED and the display. The checks in `hal/src/pmic/pmic_allow.c` and `platform/pmic/route.c` use
   the same flag. An unexpected high level must still stop the boost.
3. RAM boots need the pair (0x41C, 0x02080008) in the W2182 allow-list (D38).
4. Any chip power-down or reset (`hal_w2182_power_down()`) needs the boost off first, as now
   (fact 15), and leaves the torch off.

### Checking it

- EL71, emulator: `--trace-io GPIO,PMIC`. GPIO 63 goes 0x0700 and 0x0500, GPIO 112 doesn't change,
  and 14 = 3A comes only after both lights are off. Test the four orders of display and torch.
- S75, emulator: `--trace-io GPIO,PMIC,MMICIF`. Look for the two values of fact 11 at 0xFA000000
  after index 0x0001041C.
- On a phone: first a steady dim light on the back, never a flash; then the screen timeout with the
  torch on, sleep, a restart and the switch-off. If the LED is bright or gets hot, take the battery
  out at once ([hardware-bringup.md](../hardware-bringup.md)).

## Open questions

- The real LED and battery currents (facts 6, 18) haven't been measured. About 10 mA through the LED
  and a steady budget of 60–80 don't obviously agree.
- The CL61's and M81's wiring (no schematics), and the SL75's and M81's 0x41C value (fact 16).
- Whether the menu entry is shown on the SL75, M81 and CL61, and on which key the EL71 offers it.
- The CL61A, SK65RU, SL98 and SX1.
- The clip-on flash accessory of the SGOLD phones.

## Function names

The addresses of the light service and the flash LED driver in each project. The names come from the
EL71v45 program, and for the W2182 functions from the S75v47 one, where the functions were
identified by reading them. In the other programs each was found by its machine code, with call
targets and data addresses left out and structure offsets allowed to differ, its position between its
neighbours, and a comparison with the bytes in the project. The names were added on 2026-12-25; a
function that already had a name kept it.

`light_boost_power_up` and `light_boost_power_down` are called `light_vboost_on` and
`light_vboost_off` where a project had those names first.

### EL71 family

Programs: EL71v45, CL61 `cl61_2` (2019-03-16 dump), E71v45, E71Av32 (db129.2), M72 (SVN00, V133),
S68v52, C68 prototype.

| Function | EL71 | CL61 | E71 | E71A | M72 | S68 | C68 |
|---|---|---|---|---|---|---|---|
| `pwcs_check_consumer_allowed` | A01A5404 | – | A01A55C0 | A01A404C | A0AA2B00 | – | – |
| `Illumination_GetBatteryCompensatedLevel` | A04BD538 | A0A860D4 | A04B7170 | A04B4F34 | A0AA5024 | A0179E34 | A0743D20 |
| `SetIllumination` | A04BD61C | A0A861B8 | A04B7254 | A04B5018 | A0AA5108 | A0179F18 | A0743E04 |
| `Light_GetChannelInfo` | A04BD720 | A0A862BC | A04B7358 | A04B511C | A0AA520C | A017A01C | A0743F08 |
| `light_deinit` | A04BD77C | A0A86318 | A04B73B4 | A04B5178 | A0AA5268 | A017A078 | A0743F64 |
| `Illumination_GetLevelRange` | A04BD980 | A0A8651C | A04B75B8 | A04B537C | A0AA546C | A017A27C | A0744168 |
| `camflash_on_finished` | A04BD9D4 | A0A86570 | A04B760C | A04B53D0 | A0AA54C0 | – | A07441BC |
| `camflash_request_mode` | A04BD9FC | A0A86598 | A04B7634 | A04B53F8 | A0AA54E8 | A017A2F8 | – |
| `SLI_SetState` | A04BDB9C | A0A86738 | A04B77D4 | A04B5598 | A0AA5688 | A017A498 | – |
| `Illumination_LoadEepromScaling` | A04BDBF8 | A0A86794 | A04B7830 | A04B55F4 | A0AA56E4 | A017A4F4 | A0744364 |
| `Illumination_Init` | A04BDCB4 | A0A86850 | A04B78EC | A04B56B0 | A0AA57A0 | A017A5B0 | A0744420 |
| `light_allocate_channel` | A0519040 | A00D9C14 | A0512DF8 | A050E594 | A0ADB310 | A01CD124 | A07720A0 |
| `light_start_pwm_channels` | A0519190 | A00D9D64 | A0512F48 | A050E6E4 | A0ADB460 | A01CD274 | A07721F0 |
| `light_boost_power_up` | A0519314 | A00D9EE8 | A05130CC | A050E868 | A0ADB5E4 | A01CD3F8 | A0772374 |
| `light_boost_power_down` | A051947C | A00DA050 | A0513234 | A050E9D0 | A0ADB74C | A01CD560 | A07724DC |
| `light_all_levels_zero` | A0519510 | A00DA0E4 | A05132C8 | A050EA64 | A0ADB7E0 | A01CD5F4 | A0772570 |
| `light_set_level` | A051956C | A00DA140 | A0513324 | – | A0ADB83C | A01CD650 | – |
| `light_stop_pwm_channels` | A051974C | A00DA290 | A0513504 | A050EC10 | A0ADBA50 | A01CD830 | A077271C |
| `light_shutdown_channel` | A05198E8 | A00DA42C | A05136A0 | A050EDAC | A0ADBBD0 | A01CD9CC | A07728B8 |
| `light_set_pasic_enable` | A05199C4 | A00DA508 | A051377C | A050EE88 | A0ADBCAC | A01CDAA8 | A0772994 |
| `light_boost_hold` | A0519A8C | A00DA5D0 | A0513844 | A050EF50 | A0ADBD74 | A01CDB70 | A0772A5C |
| `light_get_hw_config` | A051FFC8 | A00DAA90 | A0519D80 | A051546C | A00CF804 | A01D2D28 | A0774720 |
| `light_get_channel` | A05200E0 | A00DABA8 | A0519E98 | A0515584 | A00CF934 | A01D2E1C | A0774814 |
| `Illumination_CreateProcesses` | A05201A0 | A0AAEE38 | A0519F58 | A0515644 | A077B75C | – | A07748D4 |
| `Illumination_PostShutdown` | A05201C4 | A0AAEE5C | A0519F7C | A0515668 | A077B780 | – | A07748F8 |
| `Illumination_GetCepId` | A05201E4 | A0AAEE7C | A0519F9C | A0515688 | A077B7A0 | A01D2F20 | A0774918 |
| `Illumination_InitFadeTimers` | A0520274 | A0AAEF0C | A051A02C | A0515718 | A077B830 | – | A07749A8 |
| `Light_ProcessClose` | A05203E4 | A0AAF07C | A051A19C | A0515888 | A077B9A0 | – | A0774B18 |
| `Illumination_ReleasePower` | A05204A4 | A0AAF13C | A051A25C | A0515948 | A077BA60 | A01D31E0 | A0774BD8 |
| `Illumination_RequestPower` | A0520540 | A0AAF1D8 | A051A2F8 | A05159E4 | A077BAFC | – | – |
| `camflash_handle_message` | A05208DC | A0AAF574 | A051A694 | A0515D80 | A077BE98 | – | – |
| `Illumination_ApplyLevel` | A0520E3C | A0AAFAD4 | A051ABF4 | A05162E0 | A077C3F8 | A01D3AF0 | A077558C |
| `Illumination_HandleMessage` | A0520ED8 | A0AAFB70 | A051AC90 | A051637C | A077C494 | – | – |
| `Illumination_CalcFadeStep` | A052136C | A0AAFFFC | A051B124 | A0516808 | A077C928 | A01D3ECC | A0775AC4 |
| `camflash_init` | A0521424 | A0AB00B0 | A051B1DC | – | A00CF9F4 | – | – |
| `camflash_set_enable` | A052160C | A0AB0294 | A051B3C4 | A0516AA0 | A00CFBDC | A01D4164 | A0ABE12C |
| `camflash_set_manual_trigger` | A0521674 | A0AB02FC | A051B42C | A0516B08 | A00CFC44 | A01D41CC | A0ABE194 |
| `camflash_arm_timer` | A0521734 | A0AB03BC | A051B4EC | A0516BC8 | A00CFD04 | A01D428C | A0ABE254 |
| `camflash_start_timer` | A0521878 | A0AB0500 | A051B630 | A0516D0C | A00CFE48 | A01D43D0 | A0ABE398 |
| `camflash_stop_timer` | A0521944 | A0AB05CC | A051B6FC | A0516DD8 | A00CFF14 | A01D449C | A0ABE464 |
| `camflash_deinit` | A0521A10 | – | A051B7C8 | – | A00CFFE0 | – | – |
| `camflash_set_finish_callback` | A0521B2C | A0AB07A4 | A051B8E4 | A0516FB0 | A00D00FC | A01D4674 | A0ABE63C |
| `camflash_set_callback` | A0521B38 | A0AB07B0 | A051B8F0 | A0516FBC | A00D0108 | A01D4680 | A0ABE648 |
| `camflash_call_callback` | A0521B44 | A0AB07BC | A051B8FC | A0516FC8 | A00D0114 | A01D468C | A0ABE654 |
| `camflash_is_battery_low` | A0521B6C | A0AB07E4 | A051B924 | A0516FF0 | A00D013C | A01D46B4 | A0ABE67C |
| `camflash_set_power_on_callback` | A0521B98 | A0AB0810 | A051B950 | A051701C | A00D0168 | A01D46E0 | A0ABE6A8 |
| `camflash_set_power_off_callback` | A0521BA4 | A0AB081C | A051B95C | A0517028 | A00D0174 | A01D46EC | A0ABE6B4 |
| `camflash_is_strobe_on` | A0521BB0 | A0AB0828 | A051B968 | A0517034 | A00D0180 | A01D46F8 | A0ABE6C0 |
| `camflash_strobe_off_isr` | A0521BBC | A0AB0834 | A051B974 | A0517040 | A00D018C | A01D4704 | A0ABE6CC |
| `camflash_strobe_on_isr` | A0521C68 | A0AB08E0 | A051BA20 | A05170EC | A00D0238 | A01D47B0 | A0ABE778 |
| `camflash_reset_pins` | A0521CD8 | – | A051BA90 | – | A00D02A8 | A01D4820 | – |
| `camflash_strobe_off_hisr` | A0521D3C | A0AB09B8 | A051BAF4 | A05171C4 | A00D030C | A01D4884 | A0ABE850 |
| `camflash_strobe_on_hisr` | A0521D64 | A0AB09E0 | A051BB1C | A05171EC | A00D0334 | A01D48AC | A0ABE878 |
| `SLI_ReportError` | A0521D94 | A0AB0A10 | A051BB4C | A051721C | A04218A0 | A01D48DC | A0ABE8A8 |
| `sli_init` | A0521E20 | – | A051BBD8 | – | A042192C | – | – |
| `SLI_SelectOutputMode` | A0521F04 | A0AB0B38 | A051BCBC | A0517344 | A0421A10 | A01D4A48 | – |
| `SLI_Deinit` | A0522014 | – | A051BDCC | – | A0421B20 | – | – |
| `SLI_WriteMode` | A052208C | – | A051BE44 | – | A0421B98 | – | – |
| `SLI_GetCurrentMode` | A0522128 | A0AB0D64 | A051BEE0 | A0517570 | A0421C34 | A01D4C64 | A0ABEBE8 |
| `sli_gpio_init` | A0522134 | A0AB0D70 | A051BEEC | A051757C | A0421C40 | A01D4C70 | A0ABEBF4 |
| `SLI_ReleaseResources` | A05221F8 | A0AB0E34 | A051BFB0 | A0517640 | A0421D04 | A01D4D34 | – |
| `GetHWID` | A05613A4 | A0769C60 | – | – | – | – | – |

### S75 family

Programs: S75v47, SL75 SW52, C81 (`c81_fixed_norm`), M81 SW45, C81F SW40, S120 stock, S85 (`C1F0`),
X75 prototype (db21.2).

| Function | S75 | SL75 | C81 | M81 | C81F | S120 | S85 | X75 |
|---|---|---|---|---|---|---|---|---|
| `Illumination_GetBatteryCompensatedLevel` | A01B6344 | A01B63D8 | A01B63E4 | A01B6348 | A01B4AE0 | A01B8A6C | – | A09B9E70 |
| `SetIllumination` | A01B642C | A01B64C0 | A01B64CC | A01B6430 | A01B4BC8 | A01B8B54 | – | – |
| `Light_GetChannelInfo` | A01B6598 | A01B662C | A01B6638 | A01B659C | A01B4D34 | A01B8DA8 | – | A09BA0A8 |
| `light_deinit` | A01B65F4 | A01B6688 | A01B6694 | A01B65F8 | A01B4D90 | A01B8E04 | – | A09BA104 |
| `Illumination_GetLevelRange` | A01B6808 | A01B689C | A01B68A8 | A01B680C | A01B4FA4 | A01B9024 | – | A09BA230 |
| `Illumination_LoadEepromScaling` | A01B68AC | A01B6940 | A01B694C | A01B68B0 | A01B5048 | A01B90C8 | A01B0940 | A09BA2D4 |
| `Illumination_Init` | A01B6968 | A01B69FC | A01B6A08 | A01B696C | A01B5104 | – | – | – |
| `w2182_set_gpio` | A020DA90 | A020DB6C | A020D120 | A020D048 | A020B21C | – | – | – |
| `w2182_set_torch_led` | A020DD1C | A020DDF8 | A020D3AC | A020D2D4 | A020B4A8 | – | – | – |
| `light_get_hw_config` | A020E140 | A020E21C | A020D7D0 | A020D6F8 | A020B8CC | A0238BF4 | A021A174 | A011551C |
| `light_get_channel` | A020E1C8 | A020E2A4 | A020D88C | A020D780 | A020B954 | A0238C7C | – | – |
| `Illumination_GetCepId` | A020E2E4 | A020E3C0 | A020D9A8 | A020D89C | A020BA70 | A0238D98 | – | – |
| `Illumination_RequestPower` | A020E388 | A020E464 | A020DA4C | A020D940 | A020BB14 | – | – | – |
| `Illumination_ReleasePower` | A020E8C8 | A020E9A4 | A020DF8C | A020DE80 | A020C054 | A023903C | – | – |
| `Illumination_HandleMessage` | A020E964 | A020EA40 | A020E028 | A020DF1C | A020C0F0 | – | – | – |
| `light_allocate_channel` | A0210380 | A021045C | A020FA44 | A020F938 | A020DB0C | A02338CC | A0214DF0 | – |
| `light_start_pwm_channels` | A02104D0 | A02105AC | A020FB94 | A020FA88 | A020DC5C | A0233A1C | A0214F40 | – |
| `light_boost_power_up` | A0210654 | A0210730 | A020FD18 | A020FC0C | A020DDE0 | A0233BA0 | A02150C4 | – |
| `light_boost_power_down` | A02107BC | A0210898 | A020FE80 | A020FD74 | A020DF48 | – | – | – |
| `light_all_levels_zero` | A0210850 | A021092C | A020FF14 | A020FE08 | A020DFDC | A0233D90 | – | – |
| `light_set_level` | A02108B0 | A021098C | A020FF74 | A020FE68 | A020E03C | A0233DF0 | A0215310 | – |
| `light_stop_pwm_channels` | A0210A00 | A0210B6C | A0210154 | A020FFB8 | A020E18C | A0233F40 | A0215460 | – |
| `light_shutdown_channel` | A0210B9C | A0210D08 | A02102F0 | A0210154 | A020E328 | A02340DC | A02155FC | – |
| `light_set_pasic_enable` | A0210C78 | A0210DE4 | A02103CC | A0210230 | A020E404 | A02341B8 | A02156D8 | – |
| `light_boost_hold` | A0210D40 | A0210EAC | A0210494 | A02102F8 | A020E4CC | – | – | – |
| `light_is_boost_active` | A0210E28 | A0210F94 | A021057C | A02103E0 | A020E5B4 | – | – | – |
| `GetHWID` | A0245ECC | – | – | – | – | – | – | – |
| `w2182_release` | A02ACEE8 | A02AD2A8 | A02B0984 | A02B0470 | A02AEC9C | – | – | – |
| `w2182_claim` | A02AD00C | A02AD3CC | A02B0AA8 | A02B0594 | A02AEDC0 | – | – | – |
| `camflash_set_enable` | A02B0880 | A02B0C40 | A02B4320 | A02B3E08 | A02B2638 | – | – | – |

### SGOLD

Programs: the version each project holds. On the S65 (and the S66) the first function was already named
`illu_unit_config`.

| Project | `light_get_hw_config` | `light_get_channel` |
|---|---|---|
| C65 | A1190E0C | A1190EA4 |
| C6V | A1343CAC | A1343D44 |
| C72 | A119DE18 | A119DEB0 |
| C75 | A0883CBC | A0883D54 |
| CF75 | A088CE90 | A088CF28 |
| CX65 | A126A1CC | A126A264 |
| CX70 | A11A57DC | A11A5874 |
| CX75 | A08EE6F4 | – |
| M65 | A126AA80 | A126AB18 |
| M75 | A08E9E68 | – |
| ME75 | A088340C | A08834A4 |
| S65 | A129A310 | – |
| SK65 | A09D6A9C | A09D6B10 |
| SL65 | A1275A6C | A1275B04 |
