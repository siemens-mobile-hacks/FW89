# SGOLD (PMB8875): status and the remaining phones

FW89 runs on the S66 in the emulator. The other x65/x75 phones are not ported; they are the
open part of D2 and D92. This file lists what is left; the results of the port are in the
documents it points to.

## The S66

Done in the emulator, 2026-12-13 (D92, D93):

- Images: `sgold-132x176` installed, `--ram` cable boot, the `s66` diagnostic shell, the bare
  and NSH diagnostics ([development.md](development.md), [ramboot.md](ramboot.md)).
- Startup and detection, 8 MiB SDRAM, 104 MHz: [hw/sgold-startup.md](hw/sgold-startup.md),
  [hw/boot-handover.md](hw/boot-handover.md).
- Storage on the stock's volumes, Erase drives: [hw/sgold-ffs.md](hw/sgold-ffs.md),
  [hw/sgold-flash.md](hw/sgold-flash.md), D96.
- DSP, audio and Java in 8 MiB: [spikes/sgold-full.md](spikes/sgold-full.md),
  [hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md).
- Flasher kit, install and restore: [s66-flasher.md](s66-flasher.md),
  [s66-installation.md](s66-installation.md).

The S66 does not share an executable with the S75 and S68 (D93): the 132×176 kit carries two.
Only the bare diagnostic is one file for all three ([spikes/sgold-bare.md](spikes/sgold-bare.md)).

Open on the S66:

| Item | Where it stands |
|---|---|
| Hardware | Nothing was run on a physical phone; installation, the cable-loader bypass and recovery from an interrupted write are unverified ([s66-installation.md](s66-installation.md), [s66-flasher.md](s66-flasher.md)). |
| Card | The stock reaches its MMC through the S1D13716; the emulator has no card on PMB8875 ([emu-gaps](emu-gaps/2026-12-13-s66-mmc.md), [hw/sgold-s66-card.md](hw/sgold-s66-card.md)). No card driver, so no card paging (D89). |
| Charging, power policy, restart | Absent or unqualified ([spikes/sgold-full.md](spikes/sgold-full.md), Integration); the S66 is in no row of [hw/driver-status.md](hw/driver-status.md). |
| Telephony, radio | Messages and the SIM menu are hidden on the S66; GSM layer 1 is not ported to PMB8875. |
| Audio | Headset detection and output, MIDI, voice routing and simultaneous streams are unqualified ([hw/sgold-s66-power.md](hw/sgold-s66-power.md), [hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md)). |
| Browser, Video | Left out of the 8 MiB build; whether they fit is unmeasured. |

## The other SGOLD phones

| Phones | SDRAM | Display transport | Panel |
|---|---:|---|---|
| S65, CX65, CX70, M65 | 8 MiB | DIF → Epson S1D13716 | LR38826 |
| C75, CF75, ME75 | 8 MiB | DIF → Epson S1D13716 | SSD1286 |
| CX75 | 16 MiB | DIF → Epson S1D13732 | PCF8882 |
| M75 | 16 MiB | DIF → Epson S1D13732 | SSD1286 |
| SK65, SK65 RU | to confirm | Direct serial DIF | LR38826 |

Eleven profiles after the S66, in `boardgen.py`'s `R65` table except the CF75. The C65, C72 and
SL65 (130×130) stay out of scope.

Done:

- **P0 stock audit:** eleven of twelve profiles reach idle and take keys in the emulator; the
  CF75's display stays black ([hw/sgold-stock.md](hw/sgold-stock.md),
  [emu-gaps](emu-gaps/2026-12-13-cf75-stock-display.md)). Bootcore, EEPROM and partition
  boundaries are recorded in the same place and in [hw/sgold-r65-peripherals.md](hw/sgold-r65-peripherals.md).
- **Detection data:** hardware IDs, straps and bootcore versions per model; the SK65 key matrices
  (`tools/boardgen/boardgen.py`).
- **S66 hardware reusable as is:** S1D13716 with the LR38826, the D1094 PMIC, the R65 DSP,
  NOR on CS0, the 8 MiB memory map.

Open, in the order that keeps each step testable:

1. **Panels.** SSD1286 behind the S1D13716 (C75, CF75, ME75), then the S1D13732 with PCF8882
   and SSD1286 (CX75, M75). Panel strap readings and physical variants are unverified.
2. **Identification.** C65, C75 and CX65 share straps (hardware ID 341,
   [hw/boot-handover.md](hw/boot-handover.md) fact 43); CX75, ME75 and C72 use another numbering;
   M75 and SK65 have no known numeric ID. These models need a second field (the stock's model
   string at `0x210`), or are refused. Detection on PMB8875 must not use SGOLD2's 400-based formula.
3. **The 16 MiB models.** Heap on the upper 8 MiB, with the static image inside the common 8 MiB.
4. **SK65.** Direct serial DIF, the I²C keyboard expander, both QWERTY layouts chosen by the
   install package (a setting later), keyboard position sensing.
5. **Board descriptors** for each model in `boards/` and the `sgold-132x176` image, one model per
   step, with its emulator tests in `scripts/check.sh`; then the Flasher kit map and the
   rehearsal for each ([s66-installation.md](s66-installation.md)).
6. **Per-model facts** before any sequence is implemented: EEPROM boundaries, the card connection
   (PMB8875 has no MMCI), charging tables, DSP stream and RF front end.

Not planned: one executable for PMB8875 and PMB8876 (D93), and the 130×130 phones (D2).
