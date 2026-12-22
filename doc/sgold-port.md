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
| Charging, power policy, restart | Charging on the S66 and S65 as their stock does, emulator-tested, not yet on hardware ([hw/sgold-s66-charging.md](hw/sgold-s66-charging.md), D120); no low or empty alerts or charge-only mode on SGOLD; power policy and restart otherwise unqualified ([spikes/sgold-full.md](spikes/sgold-full.md), Integration). |
| Telephony, radio | Messages and the SIM menu are hidden on the S66; GSM layer 1 is not ported to PMB8875. |
| Audio | Headset detection and output, MIDI, voice routing and simultaneous streams are unqualified ([hw/sgold-s66-power.md](hw/sgold-s66-power.md), [hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md)). |
| Browser, Video | Left out of the 8 MiB build; whether they fit is unmeasured. |

## The other SGOLD phones

Since 2026-12-17 the full image (sgold-132x176) carries a board for every SGOLD model of the
owner's dumps and starts the rest as detected-generic ([hw/sgold-generic.md](hw/sgold-generic.md)).
`test/emu/sgold_boards.py` (check.sh `sgold-boards`) boots each phone's stock with FW89 installed.

| Phones | SDRAM | Display transport | Panel (visible) | Stock volume map |
|---|---:|---|---|---|
| S66, S65, SP65, CX65, CX70, M65 | 8 MiB | DIF → Epson S1D13716 | LR38826 (132×176) | a |
| C75, ME75 | 8 MiB | DIF → Epson S1D13716 | SSD1286 (132×176) | b88 |
| CF75 | 8 MiB | DIF → Epson S1D13716 | S6B33B2 (128×160) | b88, b56 |
| C65, C6V, C72 | 8 MiB | DIF → Epson S1D13716 | LH15KAH2 (130×130) | a |
| SL65 | 8 MiB | DIF → Epson S1D13716 | L2F50250 (130×130) | a |
| CX75 | 16 MiB | DIF → Epson S1D13732 | PCF8882 (132×176) | b72 |
| M75 | 16 MiB | DIF → Epson S1D13732 | SSD1286 (132×176) | b72 |
| SK65, SK65 RU | 16 MiB | Direct serial DIF | LR38826 (132×176) | sk65 |

- The UI is 132×176 on every phone; a smaller panel shows its top-left part
  ([hw/sgold-small-panels.md](hw/sgold-small-panels.md)).
- Storage: the stock's own FFS volumes where its table keeps them ([hw/sgold-ffs.md](hw/sgold-ffs.md)
  facts 4-8), read-only where FW89's NOR driver doesn't write the die (the CF75's Spansion part,
  the SK65's second die). The S66 pool stays S66-only.
- Board facts per stock (card, keypad, battery calibration, light): [hw/sgold-board-facts.md](hw/sgold-board-facts.md).

Open:

1. **Battery, charging and sound** outside the S66, S65 and CX70 (emulator only,
   [hw/sgold-s66-charging.md](hw/sgold-s66-charging.md) "CX70"): powerd refuses (`powerd -19`); the calibration
   block and EELITE base of every stock are known (sgold-board-facts.md facts 15-20), and every
   stock's charging data is the S65's (`R65_CHARGE`).
2. **Panel variants**: the C65 straps also select codes 29 and 2F, the C72 36 and the CF75 37,
   whose controllers FW89 doesn't drive; the start-up log names the straps read.
3. **Side keys** of the CX75, M75 and CF75 (stock codes 14 and 15, sgold-board-facts.md).
4. **Card** on the CX75 and M75 (their stocks drive it through the S1D13732).
5. Writable storage on the CF75 (AMD command set with the stock's geometry) and the SK65's
   second die; the Flasher kit and rehearsal for each model ([s66-installation.md](s66-installation.md)).

Not planned: one executable for PMB8875 and PMB8876 (D93).
