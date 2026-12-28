# Driver status per phone

Where FW89's drivers stand on the five PMB8876 phones: what each phone uses, and what was seen
working on a physical phone. The SGOLD phones (S66, S65 and the others) are in
[../sgold-port.md](../sgold-port.md) and [../sgold-parity.md](../sgold-parity.md). The facts and
stock addresses are in the pages named in each row. No C81 has run FW89: its column says where each
value comes from, and [board-c81.md](board-c81.md#not-proven-on-a-c81) lists what is not proven.

**Phone** means seen on a physical phone; **emulator** means tested only in the emulator or by host
tests; **stock** means the values come from that phone's stock code, bytes or trace.

## Drivers

| Area | EL71 | E71 | S75 | S68 | C81 |
|---|---|---|---|---|---|
| Display ([display.md](display.md), [s75-s68-panels.md](s75-s68-panels.md)) | JBT6K71 on the DIF: phone. PD161971A, chosen by the panel strap: host tests only | the same two drivers. JBT6K71: phone; a prototype with the PD161971A was seen, its driver not tried on it | SSD1286, LR38826A or PCF8882 behind the W2182 ([w2182.md](w2182.md)). SSD1286: phone; the others: stock, emulator | L2F50333T ([board-s68.md](board-s68.md) facts 5–12). Stock | as the S75 ([board-c81.md](board-c81.md) fact 33). Stock, emulator |
| Display backlight ([backlight.md](backlight.md)) | external step-up on LIGHT_CONTROL's LED2 output | the PMIC's step-up, SUPPLY_ENABLE_2 bit 2 | as the EL71, only while the W2182 holds the flash LED off (D46) | as the EL71 | as the S75 |
| Keypad backlight | LIGHT_PWM2 follows the display's level | same | same | same | same |
| Keys ([keypad.md](keypad.md)) | matrix, END through the PMIC, slider | matrix, END | matrix, END | matrix, END | matrix, END |
| Memory card ([mmci.md](mmci.md)) | TransFlash, detect high while powered | as the EL71; polarity not checked on a phone | RS-MMC, detect low. Phone | no slot | detect low, as the S75. Stock, emulator |
| Flash ([nor-flash.md](nor-flash.md), [flash-chips.md](flash-chips.md)) | one 64 MiB die | one 64 MiB die | two 32 MiB dies, Intel or Spansion | one 64 MiB die or two of 32 MiB; two seen on a phone | two 32 MiB dies, Intel or Spansion; Intel on every known phone |
| PMIC start-up values ([pmic.md](pmic.md) facts 25–36) | stock, per PMIC type | stock, per type and for an unknown type ([board-e71.md](board-e71.md) facts 11, 12), except RF_ENABLE | stock, one image for every type | as the S75 | stock, one image for every type |
| Charging ([charging.md](charging.md)) | the stock's machine and tables; CHARGE_CONTROL cleared, then set | as the EL71 | the EL71's machine; CHARGE_CONTROL written once as a whole value | as the S75 | as the S75. Emulator |
| Bluetooth ([bluetooth.md](bluetooth.md)) | BRF6150 on USART1. Phone | same. Emulator | same. Phone | same. Emulator | same. Emulator |
| USB mass storage ([usb.md](usb.md)) | emulator | phone | phone, with the stock's connector sequence | emulator | emulator, with the S68's connector sequence |
| Vibration ([vibra.md](vibra.md)) | PMIC register 0x47 | same | same | same | same |
| Camera ([../camera.md](../camera.md)) | SGOLD2 camera interface. Phone | same driver | W2182 VIP and scaler, handset untested | the phone has none | as the S75. Emulator |
| Infrared ([irda.md](irda.md)) | the phone has no port | no port | no driver | no port | no port |
| FM radio | the phone has none | no driver | the phone has none | the phone has none | the phone has none |

What Bluetooth was tried with on each phone is in [../bluetooth.md](../bluetooth.md).

## Open

- **Charging has an open safety issue.** The PMIC reported battery overvoltage on an EL71, an E71
  and an S68 that charged under FW89, and the E71 and S68 lost power. Charging tests on the EL71 and
  S68 are paused; read [charging-overvoltage.md](charging-overvoltage.md) before any charging test.
- **The S75's and S68's single CHARGE_CONTROL write** ([charging.md](charging.md) fact 66) was read
  in the code and not seen on the bus. The emulator's charger model is limited
  ([gap](../emu-gaps/2026-12-14-charging-supervision.md)).
- **E71, RF_ENABLE:** for PMIC types 0 and 1 the stock writes 0x20, which FW89 has no per-type value
  for ([board-e71.md](board-e71.md) fact 12). Which type a physical E71 answers is unknown, and the
  stock's `sli_init` (A051A868) wasn't read.
- **The keypad light's brightness** on a phone: the emulator keeps the registers but shows no light.
