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

No SGOLD phone has a charge-only start: one that is started by its charger starts normally.

## Not there yet

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Telephony, call lists, Messages, SIM menu, speed dial, GPRS | yes | not built. The END menu has no GSM row, and the dialler has no Call: it takes `*#06#` and the like and keeps a number in Contacts. The debug image can only look at the network (`fw89 cell-scan`, receive only, [hw/gsm-l1-sgold.md](hw/gsm-l1-sgold.md)). The SIM is started on installed images | layer 1 for the PMB8875 |
| **P2** RAM image per phone | every phone | S66, S65 and SL65 start; only the S66 and S65 write their volumes | hardware ID, cable timing and image check for the other phones |
| **P3** Bluetooth, PAN, SSH over it | yes | not built, the Settings row is hidden | hardware facts of the S66's and SK65's Bluetooth first |
| **P4** Fast `memset` | yes | off in every SGOLD image (`Make.defs`) | measure on the S66; no reason is recorded |
| Java on Jazelle | yes | software interpreter | |
| **P5** Install kits for the other phones | kit | install files for layout A phones only (`tools/sgold/flasher.py`), the ready archive for the S66 only | layouts B: descriptor and boot hook checks, the crash log sector (7E0000 holds stock code there: install erases it, undo restores it) |
| **P6** Image name | the image's | `s66` in the header of the 16-phone image | rename |
| **P7** Crash beep | yes | no | the PMIC's beeper registers from the stock |
| **P8** DSP clock gated with the screen off | yes | no | |
| **P9** Restart | yes | `-ENOTSUP`, not in the END menu | the stock's reset is known in part ([hw/sgold-s66-power.md](hw/sgold-s66-power.md#restart-boundary)): find out what it does before, then prove it on a phone |
| Firmware updates from an `.upd89` file ([updates.md](updates.md)) | yes | on installed images; ends switched off instead of restarting; emulator only | a restart (P9); an update from the card, and any update, on a phone; the SK65 (its second flash die) and the CF75 with a Spansion flash; from a RAM boot, where the way back to the stock would be lost |
| **P10** Switch-off steps | audio and radios stopped in order | flush and sync only, with the same 12 s limit | with P3 and telephony |
| **P12** Accessory lines | yes | none: no headset detection or output, and no return to 115200 baud when a cable is changed. After 3 s of a wrong rate, or with `+++`, the port comes back ([obex.md](obex.md#speed)) | read the PMB8875's accessory line |
| Loudness | the stock's volume steps | the stock's steps, up to its loudest, on every phone ([hw/sgold-board-facts.md](hw/sgold-board-facts.md) facts 34-37) | below the quietest step the volume is digital, where the DSP's gate cuts quiet passages |
| Sound path | stereo PCM, speaker and headset, DSP decoders | mono speaker at 16 kHz over the DSP's IMA transport; MP3 and AAC decoded by the ARM; MIDI on the DSP | |
| Low and empty battery alerts, automatic switch-off | yes | yes, at voltages of FW89's own; not on a phone no board knows ([above](#battery-protection)) | a real battery running out |
| Charge-only start | yes | no | |
| Battery charging | yes | S66, S65 and CX70 only; every phone shows its level | the other phones: CX65, C65, C6V, M65, SP65, SL65 and SK65 have the S66's charging code, the rest another pin ([hw/sgold-board-facts.md](hw/sgold-board-facts.md) fact 29) |
| Turn-off reason | logged and written to EXIT | not read | |
| Memory card | read and write | S66, S65 and SP65, **read-only** until the write path has run on a phone; none on the CX75 and M75, whose stocks drive it through the S1D13732 | [hw/sgold-s66-card.md](hw/sgold-s66-card.md) |
| Web browser | Agave ([browser.md](browser.md)) | none | the phones have no network yet |
| Card paging | RAM images | no | |
| Camera | EL71 and E71 | none: the bridge's camera side isn't driven ([camera.md](camera.md)) | |
| USB mass storage | installed images | no | |
| Debug RAM image | yes | no: 8 MiB must hold everything | |
| Powerd test fakes (`fw89 powerd fake-…`) | debug images | no | |

**Sound**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Microphone | 16 kHz; a headset's | 8 kHz, the most the 0602 records (AMR); the phone's own only | the headset's with its route |
| Wired headset | its own route, steps and microphone | no route; `out_sgold.c` refuses the output | the stocks' routes; the detection is P12 |
| SRT tones: `.srt` files, the stock's tones, the call tones' generator | the DSP's generator | no `tone` output; no table in the image | does the 0602 have a generator |
| The DSP's own patch stream per phone | the one of its stock, from the build's fullflash | every phone gets the S66 v34's | the stocks load five: one on the S65, SP65, CX65, CX70, C65, M65, SL65 and SK65, one on the C72, C75, CF75, ME75, CX75 v25 and M75, one each on the S66, the C6V and the CX75 v13. The same command table; they differ in the AMR coder and decoder (P:5875, 5877), the interrupt entry (5895), 584E, 58DB, 58D3 and 58D4, so in what records, plays and codes speech ([hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md), "The streams of the other stocks"). Next in line, before the recovery below |
| DSP hang recovery (`dsp: hung`, restart, playback goes on) | yes | a DSP that stops leaves the phone without sound until it is switched off | |
| Sound decoded on the DSP: AAC, MP3, FLAC | yes | the ARM decodes | in *Sound path* above |

**Camera and video**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| AAC encoder in the `codecs` package (recorded videos, Bluetooth) | yes | not built | with the camera and the microphone |
| Hot code of FFmpeg in SDRAM while a video plays | 60 KB ([video.md](video.md)) | runs from flash | |
| Large copies and fills by the DMA controller (`ui/port/blend.c`) | from 2048 pixels on | the CPU copies; no SGOLD image uses the DMA controller | |

**Power and accessories**

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Deep sleep with the clocks stopped (`CPU_SCCU_SLEEP`) | release images | no | |
| Panel in standby while the screen is off | yes | the light goes off, the panel stays on | the stock's commands for each panel |
| Start by an alarm: only the alarm, the rest after a yes | yes | a normal start that rings | |
| Light dimmed at a low battery (`display_backlight_scale`) | the stock's percentages | no | |
| Flashlight | EL71, S75 | none (`display_torch_available()`) | does a phone's stock light one |
| `fw89 power-info`, `power`, `crash-beep`, `restart`, `audio lines` | yes | no | |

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
