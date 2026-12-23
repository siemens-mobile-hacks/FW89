# What SGOLD phones don't have yet

The gaps between FW89 on the SGOLD phones (PMB8875, image `sgold-132x176`) and on the SGOLD2 phones
(EL71, E71, S75, S68). The rule is [D117](decisions.md): SGOLD images get everything their hardware
and stock allow, new work lands on both families together, and an exception names its reason here.
What isn't listed is the same on both. A gap that closes is removed from this list; its number isn't
reused.

The phones and what works on each are in [sgold-port.md](sgold-port.md).

## No battery protection

**FW89 on an SGOLD phone doesn't warn of a low battery and never switches the phone off when the
battery is empty.** `services/powerd/src/sgold_powerd.c` has no alerts, no automatic switch-off and
no charge-only start: a phone that is started by its charger starts normally. So:

- The battery level shows on the S66, S65 and CX70 only; on every other SGOLD phone there is none.
- Watch the level and switch off or charge in time. What happens when the battery runs out is left
  to the PMIC.
- Switching off by hand works.

To do: the alerts and the switch-off of SGOLD2's powerd ([powerd.md](powerd.md),
[hw/sgold-s66-charging.md](hw/sgold-s66-charging.md)).

## Not there yet

| Item | SGOLD2 | SGOLD | To do |
|---|---|---|---|
| Telephony, Messages, SIM menu, speed dial, GPRS | yes | not built. The debug image can only look at the network (`fw89 cell-scan`, receive only, [hw/gsm-l1-sgold.md](hw/gsm-l1-sgold.md)). The SIM is started on installed images | layer 1 for the PMB8875 |
| **P2** RAM image per phone | every phone | S66, S65 and SL65 start; only the S66 and S65 write their volumes | hardware ID, cable timing and image check for the other phones |
| **P3** Bluetooth, PAN, SSH over it | yes | not built, the Settings row is hidden | hardware facts of the S66's and SK65's Bluetooth first |
| **P4** Fast `memset` | yes | off in every SGOLD image (`Make.defs`) | measure on the S66; no reason is recorded |
| Java on Jazelle | yes | software interpreter | |
| **P5** Install kits for the other phones | kit | install files for layout A phones only (`tools/sgold/flasher.py`), the ready archive for the S66 only | layouts B: descriptor and boot hook checks, the crash log sector (7E0000 holds stock code there: install erases it, undo restores it) |
| **P6** Image name | the image's | `s66` in the header of the 16-phone image | rename |
| **P7** Crash beep | yes | no | the PMIC's beeper registers from the stock |
| **P8** DSP clock gated with the screen off | yes | no | |
| **P9** Restart | yes | `-ENOTSUP`, "unavailable" in the menu | find the stock's restart sequence, prove it in the emulator, then on a phone |
| **P10** Switch-off steps | audio and radios stopped in order | flush and sync only | with P3 and telephony |
| **P11** Panels and side keys | – | C65 straps 29 and 2F, C72 36, CF75 37 select controllers FW89 doesn't drive; side keys of the CX75, M75 and CF75 (stock codes 14 and 15) do nothing | [hw/sgold-board-facts.md](hw/sgold-board-facts.md) |
| **P12** Accessory lines | yes | none: no headset detection or output, and no return to 115200 baud when a cable is changed. After 3 s of a wrong rate, or with `+++`, the port comes back ([obex.md](obex.md#speed)) | read the PMB8875's accessory line |
| Sound outside the S66 and S65 | – | the DSP needs the 0602 mask; other phones start without sound | |
| Sound path | stereo PCM, speaker and headset, DSP decoders | mono speaker at 16 kHz over the DSP's IMA transport; MP3 and AAC decoded by the ARM; MIDI on the DSP | |
| **Low and empty battery alerts, automatic switch-off, charge-only start** | yes | **none** ([above](#no-battery-protection)) | |
| Battery level and charging | yes | S66, S65 and CX70 only | the other phones' measuring and charging facts |
| Turn-off reason | logged and written to EXIT | not read | |
| Memory card | read and write | S66 and S65, **read-only** until the write path has run on a phone; none on the CX75 and M75, whose stocks drive it through the S1D13732 | [hw/sgold-s66-card.md](hw/sgold-s66-card.md) |
| Card paging | RAM images | no | |
| Camera | EL71 and E71 | none: the bridge's camera side isn't driven ([camera.md](camera.md)) | |
| USB mass storage | installed images | no | |
| Default packages (Music, Java, Browser, Video, FFmpeg and most apps) | installed with the kit's apps file | not in the install files: each one must be installed by hand, the menu says "Not installed" until then ([s66-flasher.md](s66-flasher.md#build-outputs)) | an apps file in the kit (`tools/sgold/kit.py`) |
| Debug RAM image | yes | no: 8 MiB must hold everything | |
| Powerd test fakes (`fw89 powerd fake-…`) | debug images | no | |
| Default test coverage | EL71, E71, S75, S68 | only with `CHECK_BOARDS="s66 s65"` and the `sgold-*` tests | |

## Reduced on purpose in the SGOLD RAM image

The RAM image must fit code and data into 8 MiB. It leaves out Terminal, Video, Browser, Calculator,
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
| No crash log on an S66 with the old 201-sector disk | the disk has that sector |

The debug console and the NSH shell exist on the installed debug image
(`tools/fw89.py build --board sgold-132x176 --debug`).
