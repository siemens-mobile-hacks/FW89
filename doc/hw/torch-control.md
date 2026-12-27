# Steady flashlight

The steady lamp and the camera strobe are separate controls. The stock light service
assigns the pocket lamp channel 4 and the strobe channel 7. EL71 v45
`MenuAct_POCKET_LAMP` (A06F6616) reads the level and asks `SetIllumination`
(A04BD61C) for the opposite level, 100 or 0. `camflash_handle_message` (A05208DC)
treats every nonzero request as on. There is no brightness setting or timer.

## Hardware selection

Stock `light_get_hw_config` in the EL71 v45 and E71 v45 Ghidra projects (A051FFC8
and A0519D80) offers the torch on hardware IDs 0x27 and 0x28. EL71 is 0x28 and
E71 is 0x2D. The S68 v52 table (A01D2D28) offers it only on 0x28. S68 is 0x24
and lacks the LED nets ([board-s68.md](board-s68.md), fact 56). Hardware IDs
come from `tools/re/stock_hwid.py`. The S75 v47 light task uses the bridge below.

- EL71 v45, `camflash_init` A0521424, `camflash_set_enable` A052160C.
  GPIO63 is the steady switch, 0x0700 on and
  0x0500 off. GPIO112 is the trigger. Leave it low.
- S75 v47, `Illumination_HandleMessage` A020E964, `w2182_claim` A02AD00C,
  `w2182_release` A02ACEE8, `w2182_set_torch_led` A020DD1C and
  `w2182_set_gpio` A020DA90: leave bypass, read 0x41C, change GPIO3 bit 3
  and return to bypass. The stock trace changes 0x02080000 to 0x02080008 and
  back. GPIO17 and GPIO18 in 0x420 are the triggers and stay low.

Sheet 49 of both schematics shows the transistor sensing R4904 to limit steady
current. The trigger adds a low resistance in parallel. See [EL71](board-el71.md)
facts 52 and 63 and [S75](board-s75.md) fact 45.

## Shared boost

EL71 `light_all_levels_zero` A0519510, `light_boost_power_down` A051947C and
`light_set_level` A051956C, S75 `camflash_set_enable` A02B0880 and
`light_all_levels_zero` A0210850. Close the steady switch before starting VBOOST
if it is off. Stop it before opening the switch if no other light needs it.
With the torch lit, display timeout zeros both PWM sinks but leaves LIGHT_CONTROL
bit 2 set. The stock emulator traces show the same order on both phones. See
[backlight.md](backlight.md) and [D46](../decisions.md#d46-s75-verifies-the-flash-led-switch-before-enabling-the-shared-boost).

The Camera uses the steady lamp as its flash ([../camera.md](../camera.md#zoom-exposure-and-flash)).
The S75's camera is on the same chip but doesn't write 0x41C, so it works with the torch lit
(`test/emu/camera-bridge.walk`).
