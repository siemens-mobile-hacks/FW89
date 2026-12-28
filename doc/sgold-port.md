# SGOLD phones: what runs where

FW89 on the phones with the PMB8875 (SGOLD): which models the image knows, what is tested, and where
each part is described. What these phones lack compared with the SGOLD2 phones is in
[sgold-parity.md](sgold-parity.md); installing is in [sgold-install.md](sgold-install.md).

One image, `sgold-132x176`, serves every model below and finds the phone at start from the
bootcore's model text, the hardware straps and the flash chip
([hw/sgold-hwid.md](hw/sgold-hwid.md)). Another PMB8875 phone starts as "detected-generic" on a
template ([hw/sgold-generic.md](hw/sgold-generic.md)). There is no common executable for PMB8875 and
PMB8876 ([D92](decisions.md)).

## Phones

| Phones | SDRAM | Display path | Panel (visible) | Stock volume map |
|---|---:|---|---|---|
| S66, S65, SP65, CX65, CX70, M65 | 8 MiB | DIF → Epson S1D13716 | LR38826 (132×176) | a |
| C75, ME75 | 8 MiB | DIF → Epson S1D13716 | SSD1286 (132×176) | b88 |
| CF75 | 8 MiB | DIF → Epson S1D13716 | S6B33B2 (128×160) | b88, b56 |
| C65, C6V, C72 | 8 MiB | DIF → Epson S1D13716 | LH15KAH2 (130×130) | a |
| SL65 | 8 MiB | DIF → Epson S1D13716 | L2F50250 (130×130) | a |
| CX75 | 16 MiB | DIF → Epson S1D13732 | PCF8882 (132×176) | b72 |
| M75 | 16 MiB | DIF → Epson S1D13732 | SSD1286 (132×176) | b72 |
| SK65, SK65 RU | 16 MiB | direct serial DIF | LR38826 (132×176) | sk65 |

The image uses the detected panel's visible width and height for LVGL and the SDK
([small panels](hw/sgold-small-panels.md)). The 130×130 phones use the compact fonts and icons,
a [three-row main menu](ui/README.md#main-menu) by default and a status bar on the idle screen.
Every stock's own volumes are used where its partition table keeps them, and written: also on the
CF75's Spansion part and the SK65's second die ([hw/sgold-flash.md](hw/sgold-flash.md)), where no write
has run on a phone yet.

The S66, S65, SP65, CX75, M75 and SK65 have Bluetooth ([bluetooth.md](bluetooth.md)): file transfer,
the network to and from a PC or phone, SSH once its [package](pan-ssh.md#the-package) is installed, the app store, and the time from a server. The other ten
have no controller, so Settings, Files, the app store and the browser leave all of it out.

Music plays to a Bluetooth headset in stereo, decoded and encoded by the ARM ([bluetooth.md](bluetooth.md)).
The camera works on 14 of them ([camera.md](camera.md#sgold)); the SP65 and SK65 have none, so the Camera, its
key and its package are hidden there. The RAM image leaves it out.
Every one of the 16 phones has a USB device and lends its disk, and the card, to a PC ([usb.md](usb.md)).

## Tested

| Phone | On hardware | In the emulator |
|---|---|---|
| S66 | started from the cable and installed; card detection, power and commands answer, no log shows a card mounted yet | everything FW89 has on SGOLD |
| CX70 | started; battery readings plausible; charged at 400 mA from a data cable with charging in a test build, never from a wall charger | start, charging, network |
| S65 | – | start, card, charging, sound, MIDI |
| The others | – | start, screen, keys, light, battery level, vibrator, sound and switch-off (`test/emu/phone_smoke.py`) |

### Telephony in the emulator

From `scripts/check.sh` ([gsm.md](gsm.md)); the third row by hand (`test/emu/sim_puk_test.py --board s66 --phone
cx70`, `sim_menu_test.py`). None of the phones has been on a live network.

| Phones | Proven |
|---|---|
| S66 | registration with a PIN and without, calls both ways, messages both ways, the network's time, GSM off and on, switch-off with a detach, pages over GPRS, the PUK, the card's menu, its data and messages, fixed dialling, the camera while registered |
| S66, S65, SP65, CX75, M75, SK65 | with Bluetooth on: sleep between the paging blocks, a message, a call with sound, and the controller's calls in between |
| CX70, C75, CX75, SK65 | the PIN, the PUK and the card's menu |
| C75, S65, CX70 | registration with the stock's radio programs; the C75 a call with sound |

The battery's level, charging, the vibrator and sound work on all of them ([hardware
coverage](hw/coverage.md)). On a phone no board knows, the battery can't be read (powerd answers
`-19`), and there is no sound.

## Where each part is described

| Part | Document |
|---|---|
| Start, straps, SDRAM, clocks | [hw/sgold-startup.md](hw/sgold-startup.md), [hw/sgold-s66-clocks.md](hw/sgold-s66-clocks.md), [hw/boot-handover.md](hw/boot-handover.md) |
| Flash map, volumes, EXIT | [storage.md](storage.md#flash-maps-of-the-sgold-phones), [hw/sgold-flash.md](hw/sgold-flash.md), [hw/sgold-ffs.md](hw/sgold-ffs.md) |
| Display, keys, light | [hw/sgold-s66-peripherals.md](hw/sgold-s66-peripherals.md), [hw/sgold-r65-peripherals.md](hw/sgold-r65-peripherals.md), [hw/sgold-sirius.md](hw/sgold-sirius.md), [hw/sgold-sk65.md](hw/sgold-sk65.md) |
| Board data read from every stock | [hw/sgold-board-facts.md](hw/sgold-board-facts.md), [hw/sgold-stock.md](hw/sgold-stock.md) |
| Battery, charging | [hw/sgold-s66-power.md](hw/sgold-s66-power.md), [hw/sgold-s66-charging.md](hw/sgold-s66-charging.md) |
| Sound | [hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md), [audiod.md](audiod.md), in calls [hw/audio-scripts.md](hw/audio-scripts.md#a-call-on-sgold) |
| Phone | [hw/gsm-l1-sgold.md](hw/gsm-l1-sgold.md), [gsm.md](gsm.md) |
| Card | [hw/sgold-s66-card.md](hw/sgold-s66-card.md) |
| Bluetooth | [hw/bluetooth.md](hw/bluetooth.md#the-sgold-phones), [bluetooth.md](bluetooth.md) |

## Working in the emulator

```sh
python3 tools/fw89.py build --board sgold-132x176            # installed image; --debug adds the console
python3 tools/fw89.py build --board sgold-132x176 --ram      # cable image
python3 tools/fw89.py flash --board s66 --out tmp/s66-full.bin
python3 tools/emu/emu.py start s66-full --device siemens-s66 --flash tmp/s66-full.bin --rw --serial --sim none
```

`FW89_FULLFLASH_S66` must name the untouched stock dump. For an image that other phones get too, also name
a stock dump of one phone of each other group, for example `FW89_FULLFLASH_C65`, `FW89_FULLFLASH_CX75` and
`FW89_FULLFLASH_C6V`: the DSP's patch streams come from them, and the build warns about each group without one
([hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md), "The streams of the stocks"). A call's sound needs a dump of
**every** phone, by those variables or in the folders of `FW89_SGOLD_DUMPS`: each has its own routing script
([hw/audio-scripts.md](hw/audio-scripts.md#a-call-on-sgold)), and one without a dump gets its nearest
relative's, with a warning of the build and in the phone's log.
`tools/sgold/full.py --base … --image … --out … --restore …` packs and unpacks a disposable copy and
checks it. **Never write the flat `.img` or an emulator file to a phone:** both have a hole over the
stock's volume table and data that the flasher would fill.

Tests run by name:
`CHECK_BOARDS=s66 CHECK_TESTS="sgold-full sgold-audio sgold-storage sgold-format" scripts/check.sh emu`;
`scripts/check.sh` lists the others (`sgold-*`).

Small diagnostics for bringing up another board, never installed on a phone:

| Diagnostic | Build | Test |
|---|---|---|
| Bare metal, one flash file for the S66, S75 and S68 | `os/bare/build.sh 132x176-bare`; cable: `os/bare/build.sh --ram s66` | `sgold-bare` |
| NuttX shell over the cable, no flash driver | `fw89.py build --board s66 --config nsh --ram` | `sgold-nsh` |
| UI shell, flash or cable, with every R65, CX75/M75 and SK65 profile | `fw89.py build --board s66 [--ram]` | `sgold-shell`, `sgold-r65`, `sgold-sirius`, `sgold-sk65` |

`test/emu/sgold_shell.py --profile NAME|r65|sirius|sk|all --all-keys --cycles N` runs one or more
profiles; each needs its `FW89_FULLFLASH_<PHONE>` ([hw/sgold-stock.md](hw/sgold-stock.md) names the
versions). `tools/sgold/package.py` makes the disposable flash file; `--board sk65ru` or `sk65`
picks the SK65's keyboard through a tag after the payload. The SK65's slider is driven with
`qom-set /machine/peripheral/SLIDER open false|true`. The SL65's is in [hw/sl65-slider.md](hw/sl65-slider.md);
the emulator has it with `--device siemens-sl65+slider`, without its interrupts
([emu-gaps](emu-gaps/2026-12-27-sl65-slider.md)).

## Open

1. A first charge from a wall charger on any SGOLD phone
   ([hw/sgold-s66-charging.md](hw/sgold-s66-charging.md#the-phones)).
