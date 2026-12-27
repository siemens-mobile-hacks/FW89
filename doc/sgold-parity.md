# What SGOLD phones don't have yet

The gaps between FW89 on the SGOLD phones (PMB8875, image `sgold-132x176`) and on the SGOLD2 phones
(EL71, E71, S75, S68). The rule is [D117](decisions.md): SGOLD images get everything their hardware
and stock allow, new work lands on both families together, and an exception names its reason here.
What isn't listed is the same on both. A gap that closes is removed from this list; its number isn't
reused.

The phones and what works on each are in [sgold-port.md](sgold-port.md).

## Battery protection

Every SGOLD phone FW89 knows warns of a low battery and switches off when it is empty, at voltages
FW89 chose ([powerd.md](powerd.md#sgold-battery-protection)); a real battery running out has not been
tried. **On a phone FW89 doesn't know** ([hw/sgold-generic.md](hw/sgold-generic.md)) it can't read the
battery: no level, no warning, no switch-off. Charge in time there. Erase drives and Drive sizes then
ask for a full charge before they go on.

Started by its charger alone, a phone FW89 knows only charges
([hw/sgold-s66-power.md](hw/sgold-s66-power.md#the-start)); one it doesn't know starts normally.

## Not there yet

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Telephony, call lists, Messages, SIM menu, speed dial, GPRS | yes | not built. The Phone menu has no GSM row, and the dialler has no Call: it takes `*#06#` and the like and keeps a number in Contacts. The debug image can only look at the network (`fw89 cell-scan`, receive only, [hw/gsm-l1-sgold.md](hw/gsm-l1-sgold.md)). The SIM is started on installed images | layer 1 for the PMB8875 |
| **P2** RAM image per phone | every phone | S66, S65 and SL65 start; only the S66 and S65 write their volumes | hardware ID, cable timing and image check for the other phones |
| **P3** Bluetooth, PAN, SSH over it | yes | not built, the Settings row is hidden | hardware facts of the S66's and SK65's Bluetooth first |
| **P6** Image name | the image's | `s66` in the header of the 16-phone image | rename |
| **P9** Restart | yes | yes, with each stock's own reset ([hw/sgold-s66-power.md](hw/sgold-s66-power.md#restart)); not from a RAM boot; emulator only | a phone: that the PMIC lives through the reset |
| Firmware updates from an `.upd89` file ([updates.md](updates.md)) | yes | on installed images; emulator only | an update from the card, and any update, on a phone; the SK65 (its second flash die) and the CF75 with a Spansion flash; from a RAM boot, where the way back to the stock would be lost |
| Loudness | the stock's volume steps | the stock's steps, up to its loudest, on every phone ([hw/sgold-board-facts.md](hw/sgold-board-facts.md) facts 34-37) | below the quietest step the volume is digital, where the DSP's gate cuts quiet passages |
| Sound path | stereo PCM, speaker and headset, DSP decoders | mono at 16 kHz, speaker and headset, over the DSP's IMA transport; MP3 and AAC decoded by the ARM; MIDI on the DSP | |
| Low and empty battery alerts, automatic switch-off | yes | yes, at voltages of FW89's own; not on a phone no board knows ([above](#battery-protection)) | a real battery running out |
| Charge-only start | yes | yes, except after a switch-off where FW89 can't write `/data` (SK65, a Spansion CF75); emulator only | a phone: a start by the charger, and a switch-off with it in |
| Memory card | read and write | S66, S65 and SP65, **read-only** until the write path has run on a phone; none on the CX75 and M75, whose stocks drive it through the S1D13732 | [hw/sgold-s66-card.md](hw/sgold-s66-card.md) |
| Web browser | Agave ([browser.md](browser.md)) | none | the phones have no network yet |
| Card paging | RAM images | no | |
| Camera | EL71 and E71 | none: the bridge's camera side isn't driven ([camera.md](camera.md)) | |
| USB mass storage | installed images | no | |
| Debug RAM image | yes | no: 8 MiB must hold everything | |

**Sound**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Wired headset in a call | its own route and microphone | the call stays on the earpiece | the scripts' routes for it |
| SRT tones on the PMIC's ringer (`fw89 audio srt N 3`) | yes, for tests only | the DSP's generator only | none: no feature plays through the ringer |
| Sound decoded on the DSP: AAC, MP3, FLAC | yes | the ARM decodes | in *Sound path* above |
| MP3 and AAC in the CX75's and M75's Epson chip | none on SGOLD2 | the ARM decodes, 16 kHz | their stocks play up to 48 kHz stereo through it ([board facts](hw/sgold-board-facts.md), fact 49): needs its firmware from the fullflash |

**Camera and video**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| AAC encoder in the `codecs` package (recorded videos, Bluetooth) | yes | not built | with the camera and the microphone |
| Hot code of FFmpeg in SDRAM while a video plays | 60 KB ([video.md](video.md)) | runs from flash | the packages' saved layout has no room for it: it goes in together with a new one |

**Power and accessories**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Deep sleep with the clocks stopped (`CPU_SCCU_SLEEP`) | installed images | by each phone's own steps, without a network ([sleep.md](sleep.md#the-sgold-phones)); not with Bluetooth on; emulator only | a phone of each order: `power-info`'s sleep lines, or the log's `use` lines; between paging blocks once layer 1 runs; the Bluetooth controller's low-power mode |
| The panel's low-power mode while the screen is off | EL71, E71 | the stock's reduced mode on the idle screen, on the panels that have one ([hw/sgold-small-panels.md](hw/sgold-small-panels.md#the-panels-reduced-mode)); emulator only | a phone: the dark screen's picture, and the picture once the light is on |
| Start by an alarm: only the alarm, the rest after a yes | yes | yes, except where FW89 can't write `/data` (SK65, a Spansion CF75): no alarm can be kept there; emulator only | a phone |
| Light that follows the battery's voltage (`display_backlight_scale`) | the stock's percentages | the stock's; emulator only | an M65: the keypad's light at a full battery |
| The DSP's clock off while nothing uses it | 4 s after the last use | at once, as the stock ([hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md#the-dsps-clock)); emulator only | a phone: sound, a MIDI file and a recording after a pause; `dsp: clock off` in the log |
| Flashlight | EL71, S75 | no phone has the LED ([hw/flashlight.md](hw/flashlight.md) fact 4) | nothing |

**Bluetooth and storage**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Settings → Storage → Format memory card | yes | no | the card's write path |
| Shell in the release image (NSH, for SSH) | yes | debug image only | with P3 |
| `fw89 bt`, `flash-refuse`, `rww` | yes | no | |

**Telephony**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Settings → Phone, Developer (release), the cell monitor | yes | no | layer 1 |
| Apps store, network time | yes | no: nothing to reach a network with | GPRS or Bluetooth PAN |
| Call tones: ringing, busy, waiting, failed | yes | no | layer 1; the tone generator is under *Sound* |

**Tests**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Emulator tests of the apps: Files, player, video, Java, organizer, T9, menu, themes | EL71, S75 | `sgold-full` opens every app; Files and Java's MIDI have a test | the same scripts take `s66` where they don't depend on the console |

## Reduced on purpose in the SGOLD RAM image

The RAM image must fit code and data into 8 MiB. It leaves out Java
([java.md](java.md#midlet-heap-on-the-s66)), Terminal, Video, Calculator,
Calendar, Notes, the converters, the timers, Gallery and World time, Vorbis and FLAC, powerd and the
SIM start. The DSP starts with the first sound, which keeps the cable's clock until then.

## Exceptions

| Item | Reason |
|---|---|
| CPU speed 104 MHz by default, 208 MHz only after a 30 s trial | the PMB8875 is rated for 125 MHz ([hw/sgold-208-evidence.md](hw/sgold-208-evidence.md)) |
| Storage starts after the UI, and a setup screen exists | the card sits behind the display bridge; an SGOLD stock can have an unknown layout ([storage.md](storage.md)) |
| Mixed flash protection map | the stock's volumes lie between FW89's code banks; the NOR guard still refuses everything outside them |
| FIQ self-test at every start | a diagnostic, harmless |
| Key roles | the phones' own keys |
| `fw89` commands for SGOLD2's own chips | the chips aren't there |

The debug console and the NSH shell exist on the installed debug image
(`tools/fw89.py build --board sgold-132x176 --debug`).
