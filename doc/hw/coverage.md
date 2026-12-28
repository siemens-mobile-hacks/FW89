# Hardware coverage: every phone against FW89's drivers

What each phone's hardware needs, as its stock firmware shows it, and whether FW89 has a driver for it.
The stocks are those of the Ghidra projects, 31 phone models.
E-GOLD phones (x55, x60 and older) have another processor and are out of scope
([platform.md](platform.md)).

How far each driver has been tried on a physical phone is in [driver-status.md](driver-status.md) and
[../sgold-port.md](../sgold-port.md#tested). The extractors of [../stock-analysis.md](../stock-analysis.md) check the board data against the stocks.

- **yes**: FW89 has a driver that follows the stock's sequence and works in the emulator.
- **emulator can't show it**: the driver follows the stock, but no emulator run can prove it.
- **part**: works with the limit named.
- **no**: the phone has it, FW89 has no driver.
- **–**: the phone doesn't have it.
- **unknown**: not found out from the stock.

## Phones with an FW89 image: SGOLD2 (PMB8876)

| Class | EL71 | E71 | S75 | S68 | C81 |
|---|---|---|---|---|---|
| Panels the stock can select ([display.md](display.md), [s75-s68-panels.md](s75-s68-panels.md)) | yes (JBT6K71); PD161971A: emulator can't show it | yes, as the EL71 | yes (SSD1286, LR38826A, PCF8882) | yes (L2F50333T; the L2F50126T its stock names is never selected) | yes, the S75's three: emulator can't show the LR38826A and SSD1286 |
| Display light ([backlight.md](backlight.md)) | yes | yes | yes | yes | yes |
| Keypad light | yes | yes | yes | yes | yes |
| Keys, side keys ([keypad.md](keypad.md)) | yes | yes | yes | yes | yes |
| Slider | yes, and on the SL65 ([sl65-slider.md](sl65-slider.md)) | – | – | – | – |
| Flash dies ([flash-chips.md](flash-chips.md)) | yes | yes | yes | yes | yes; protected Spansion sectors stay read-only |
| PMIC types ([pmic.md](pmic.md)) | yes | yes | yes | yes | yes |
| Battery level, temperature ([battery.md](battery.md)) | yes | yes | yes | yes | yes |
| Charging ([charging.md](charging.md)) | part: [overvoltage](charging-overvoltage.md) open | part, as the EL71 | yes | part, as the EL71 | yes, the S75's; never on a phone |
| Vibrator ([vibra.md](vibra.md)) | yes | yes | yes | yes | yes |
| Speaker, earpiece, microphone, headset ([dsp-audio-el71.md](dsp-audio-el71.md)) | yes | yes | yes | yes | yes |
| Memory card ([mmci.md](mmci.md)) | yes | yes | yes | – | yes |
| Camera ([../camera.md](../camera.md)) | yes | yes | yes, through the W2182 | – | yes, through the W2182 |
| Bluetooth ([bluetooth.md](bluetooth.md)) | yes | yes | yes | yes | yes |
| Infrared ([irda.md](irda.md)) | – | – | no | – | – |
| FM radio | – | no | – | – | – |
| USB, accessory lines ([usb.md](usb.md), [accessory.md](accessory.md)) | yes | yes | yes | yes | yes, the S68's sequence |
| Clock and alarm, SIM ([rtc.md](rtc.md), [sim.md](sim.md)) | yes | yes | yes | yes | yes |

## Phones with an FW89 image: SGOLD (PMB8875)

One image, `sgold-132x176`, drives all sixteen; it finds the board, the bridge, the panel and the flash
layout at start. **A** is the ten phones of flash layout a.

| Class | A: S66 S65 SP65 CX65 CX70 M65 C65 C6V C72 SL65 | C75, ME75 | CF75 | CX75, M75 | SK65 |
|---|---|---|---|---|---|
| Display bridge ([sgold-r65-peripherals.md](sgold-r65-peripherals.md), [sgold-sirius.md](sgold-sirius.md)) | yes (S1D13716) | yes (S1D13716) | yes (S1D13716) | yes (S1D13732) | – (serial panel) |
| Panels the stock can select ([sgold-small-panels.md](sgold-small-panels.md)) | yes, by the code the stock reads; those the emulator doesn't build: emulator can't show it | yes, as A | yes, as A | yes, as A; a panel's command polarity: [gap](../emu-gaps/2026-12-26-s1d13732-command-polarity.md) | yes |
| Second, outer display | – | – | no | – | – |
| Display and keypad light ([sgold-board-facts.md](sgold-board-facts.md) facts 21-24) | yes; the M65's and SP65's stocks don't reach their light in the emulator | yes | yes | yes | yes |
| Keys, side keys (facts 7-14) | yes | yes | yes | yes | yes, with the keyboard ([sgold-sk65.md](sgold-sk65.md)) |
| Flash ([sgold-flash.md](sgold-flash.md)) | yes | yes | yes, Intel and Spansion | yes | yes, both dies |
| RAM | 8 MiB | 8 MiB | 8 MiB | 16 MiB | 16 MiB |
| PMIC (facts 18-19) | yes | yes | yes | yes | yes |
| Battery level, temperature (facts 15-20, 27-28) | yes | yes; the ME75's stock has another level curve | yes | yes | yes |
| Charging (fact 29) | yes, as each stock does ([sgold-s66-charging.md](sgold-s66-charging.md#the-phones)); no wall charger tried on hardware | the same | the same | the same | the same |
| Vibrator | yes | yes | yes | yes | yes |
| Speaker (facts 25-37) | yes, as loud as the stock | yes (mixed route), as loud as the stock | yes, as loud as the stock | yes (Sirius route), as loud as the stock | yes, as loud as the stock |
| Earpiece, microphone, headset | no: Recorder says that the phone can't record | no | no | no | no |
| Memory card (facts 1-6) | S66, S65, SP65: yes, writing never on a phone; the others: – | – | – | yes, never on a phone | – |
| Camera, behind the bridge ([camera-stock.md](camera-stock.md)) | no: the bridge's camera side has no driver (Camera says that it can't start). S66, S65: OV9640 family or SEMCO AU70. The others from the S66 stock's lists by mobile type, not checked in their own stocks: C65, C6V (type 7) Hitachi HAM49002H0 or Agilent ADCM1700; types 0-5, 11 and 12 one of three VGA modules | no | no | no | unknown: its stock names camera drivers, as every SGOLD stock does |
| Bluetooth, PMB8761 ([bluetooth-stock.md](bluetooth-stock.md)) | S66, S65, SP65: yes, never on a phone; the others: – | – | – | CX75, M75: yes, never on a phone | yes, never on a phone |
| Infrared ([irda.md](irda.md)) | no | no | no | no | no |
| USB mass storage ([usb.md](usb.md#sgold-phones)) | yes, never on a phone; the M65 and C6V by comparison only | yes, never on a phone | yes, never on a phone | yes, never on a phone; the M75 by comparison only | yes, never on a phone, by comparison only |
| Accessory lines | no | no | no | no | no |
| Clock and alarm | yes | yes | yes | yes | yes |
| SIM | yes, started only | yes, started only | yes, started only | yes, started only | yes, started only |
| Radio | no: receive only, in the debug image ([gsm-l1-sgold.md](gsm-l1-sgold.md)) | no | no | no | no |

What stays missing is on the list of [../sgold-parity.md](../sgold-parity.md). A phone none of the
sixteen boards matches starts on a generic board ([sgold-generic.md](sgold-generic.md)): screen, keys and
light, but no battery reading, no charging and no sound; the UI says so when a song is played.

## Phones without an FW89 image

FW89 has no image for these; the table says what an image could take over. All are SGOLD2 phones with the
digit keypad table of the EL71 and S75, a PMIC at I2C 0x31, and the flash table of
[flash-chips.md](flash-chips.md) (the X75's starts with older types). "Stock's ID" is the number the
stock's own hardware check wants; the EL71's is 40, the E71's 45, the S75's 32 and the S68's 36.

| Phone | Stock's ID | Panels its stock names | Panel drivers in FW89 | Radio chip | Needs beyond an image |
|---|---|---|---|---|---|
| C68 | 45, the E71's | JBT6K71, L2F50333T | all | Bright 6PLA | |
| E71 prototype (E71A) | 45, the E71's | JBT6K71, PD161971A, L2F50333T | all | Bright 6PLA | |
| CL61 | 39 | JBT6K71, PD161971A, L2F50333T | all | Bright 6PLA | its music and side keys |
| M72 | 47 | JBT6K71, PD161971A, L2F50333T | all | Bright 6PLA | FM radio (TEA5761UK), OV7670 camera |
| S85 | 40, the EL71's | JBT6K71, L2F50126T, L2F50333T | not the L2F50126T; whether it is selected is unknown | HD155153NP | |
| S120 | 36, the S68's | as the S85 | as the S85 | HD155153NP | |
| SL75 | 46 | L2F50333T, LR38826A, PCF8882, SSD1286 | all | HD155153NP | a third flash die, the slider |
| C81, C81F | 44 | as the SL75 | all | HD155153NP | |
| M81 | 37 | as the SL75 | all | HD155153NP | |
| X75, an early S75 | no check | no name in its stock | unknown | HD155153NP | its bootcore (BC75) and flash |

Sources: `tools/re/stock_hwid.py`, `stock_rf.py`, `stock_flash.py` and `stock_keypad.py` on each stock, and
the driver names in it. Which of the named panels a stock selects was read only for the phones with an
image.
