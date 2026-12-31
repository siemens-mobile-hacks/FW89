# What SGOLD phones don't have yet

The gaps between FW89 on the SGOLD phones (PMB8875, image `sgold`) and on the SGOLD2 phones
(EL71, E71, S75, S68, C81). The rule is [D117](decisions.md): SGOLD images get everything their hardware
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
| Telephony | yes | on installed images. In the emulator it finds the cell, shows signal and operator, asks for the PIN and the PUK, has the SIM card's menu, fixed dialling and the card's messages, registers and attaches to GPRS on all three transceivers, with the stock's radio programs ([hw/gsm-l1-sgold.md](hw/gsm-l1-sgold.md#fw89-against-the-stocks)); calls have sound both ways by each phone's own routing script ([hw/audio-scripts.md](hw/audio-scripts.md#a-call-on-sgold)), messages go out and come in, ringing and busy sound as from the stock, the network sets the clock, and pages load over GPRS ([sgold-port.md](sgold-port.md#telephony-in-the-emulator)) | a headset in a call; a phone on a live network |
| **P6** Image name | the image's | `s66` in the header of the 16-phone image | rename |
| **P9** Restart | yes | yes, with each stock's own reset ([hw/sgold-s66-power.md](hw/sgold-s66-power.md#restart)); not from a RAM boot; emulator only | a phone: that the PMIC lives through the reset |
| Firmware updates from an `.upd89` file ([updates.md](updates.md)) | yes | on installed images; emulator only | an update from the card, and any update, on a phone; from a RAM boot, where the way back to the stock would be lost |
| Loudness | the stock's volume steps | the stock's steps, up to its loudest, on every phone ([hw/sgold-board-facts.md](hw/sgold-board-facts.md) facts 34-37) | below the quietest step the volume is digital, where the DSP's gate cuts quiet passages |
| Sound path | stereo PCM, speaker and headset, DSP decoders | mono at 16 kHz, speaker and headset, over the DSP's IMA transport; MP3 and AAC decoded by the ARM; MIDI on the DSP | |
| Low and empty battery alerts, automatic switch-off | yes | yes, at voltages of FW89's own; not on a phone no board knows ([above](#battery-protection)) | a real battery running out |
| Charge-only start | yes | yes; emulator only | a phone: a start by the charger, and a switch-off with it in |
| Web browser | Agave, preinstalled ([browser.md](browser.md)) | over GPRS, and over Bluetooth on the phones that have it; in the apps file of each layout; a running phone can't install it | memory for its install |
| Chinese, Japanese and Korean text | the font preinstalled | boxes until the font is installed from its file, after an app is removed if there is no room | room in the apps area |
| Card paging | RAM images | no | |
| FW89 started from the memory card under the stock ([ramboot.md](ramboot.md#from-the-memory-card-s75-v47-el71-v45)) | EL71 v45, S75 v47 | no | a patch for each stock version |
| RAM console commands | yes | no: 8 MiB must hold everything | |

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
| Camera's debug commands `camera-dump` and `camera-bench` | EL71, E71 | `camera-record` only | the raw frames are the camera interface's, which SGOLD hasn't got |
| Video recording | up to 15 pictures a second | 4 to 6 at 176 × 144 and 128 × 96 ([video-recording.md](video-recording.md#measured)) | the bridges' own video coding, as the stocks |
| Raw photos (BMP) | yes | none: the bridge only gives JPEGs | |
| Hot code of FFmpeg in SDRAM while a video plays | 60 KB ([video.md](video.md)) | runs from flash | the packages' saved layout has no room for it: it goes in together with a new one |

**Power and accessories**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Deep sleep with the clocks stopped (`CPU_SCCU_SLEEP`) | installed images | by each phone's own steps, between paging blocks and with the radio off ([sleep.md](sleep.md#the-sgold-phones)), with Bluetooth on too; emulator only | a phone of each order: `power-info`'s sleep lines, or the log's `use` lines |
| The panel's low-power mode while the screen is off | EL71, E71 | the stock's reduced mode on the idle screen, on the panels that have one ([hw/sgold-small-panels.md](hw/sgold-small-panels.md#the-panels-reduced-mode)); emulator only | a phone: the dark screen's picture, and the picture once the light is on |
| Start by an alarm: only the alarm, the rest after a yes | yes | yes, on every phone, the SK65 and a CF75 with the Spansion flash included; emulator only | a phone |
| Light that follows the battery's voltage (`display_backlight_scale`) | the stock's percentages | the stock's; emulator only | an M65: the keypad's light at a full battery |
| The DSP's clock off while nothing uses it | 4 s after the last use | at once, as the stock ([hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md#the-dsps-clock)); emulator only | a phone: sound, a MIDI file and a recording after a pause; `dsp: clock off` in the log |
| Flashlight | EL71, S75 | no phone has the LED ([hw/flashlight.md](hw/flashlight.md) fact 4) | nothing |

**Keys**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Letter keyboard | no such part | the SK65's letter keys reach the input service (`fw89 key-log`), but no screen takes them: text is typed with the digits | key codes for the letters in the SDK, and the editor's use of them, Shift and the symbols |

**Bluetooth, USB and storage**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Bluetooth | yes | on the S66, S65, SP65, CX75, M75 and SK65, by their stocks' start and controller sleep; emulator only, with a played controller | a phone: `bluetooth: bluemoon ready event=…` and the `bt: controller` lines |
| Memory card | yes | on the S66, S65, SP65, CX75 and M75, read and written as the stocks do ([hw/sgold-s66-card.md](hw/sgold-s66-card.md)); emulator only | a phone |
| USB disks | yes | in installed images, in the stocks' order on all 16 ([hw/usb.md](hw/usb.md#sgold-phones)); emulator only | a phone |
| Writing the SK65's second die and the CF75's Spansion flash | no such parts | as their stocks do ([hw/sgold-flash.md](hw/sgold-flash.md)); emulator only | a phone |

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
| 208 MHz by default as on the SGOLD2, but checked at every switch, with a 30 s trial at each start, and 104 MHz while the screen is dark | the PMB8875 is rated for 125 MHz and can't sleep deeply at 208 ([hw/sgold-208-evidence.md](hw/sgold-208-evidence.md)) |
| Storage starts after the UI, and a setup screen exists | the card sits behind the display bridge; an SGOLD stock can have an unknown layout ([storage.md](storage.md)) |
| Mixed flash protection map | the stock's volumes lie between FW89's code banks; the NOR guard still refuses everything outside them |
| FIQ self-test at every start | a diagnostic, harmless |
| Key roles | the phones' own keys |
| `fw89` commands for SGOLD2's own chips | the chips aren't there |

The debug console and the NSH shell exist on the installed image
(`tools/fw89.py build --board sgold`).
