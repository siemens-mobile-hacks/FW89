# EL71 board data: slider switch names swapped, two key names differ

- Phone(s): el71
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bsp e0a5937), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: schematics research ([../hw/board-el71.md](../hw/board-el71.md) facts 4–6, 10–13, 60)
- Status: open

## What happens

`bsp/lib/data/board/siemens-el71.toml`:

1. aliases `MMCI_DAT1 = "OPEN_CLOSE_SW1"` (GPIO 39) and `DIF_HD = "OPEN_CLOSE_SW2"` (GPIO 99),
   and fixes `OPEN_CLOSE_SW2 = 1`;
2. names the keys at [1,6] `MUSIC` and [2,6] `PLAY_PAUSE`;
3. has the comment `# HWID 407` above strap values that give 408 (TYPE4 = 1).

## What should happen

From the EL71 service schematic (`/workspace/reference/schematic/EL71_schem/TD_Repair_EL71 Diagram
Set_R1.0.pdf`):

1. DIF_HD (GPIO 99) is `OPEN_CLOSE_SW1` and MMCI_DAT1 (GPIO 39) is `OPEN_CLOSE_SW2` (page 6,
   sheet10). SW1 is driven by the slider board's hall switch S3251 (page 32, sheet28
   "OPEN_CLOSE_DETECTION"); SW2 doesn't cross the slider connector (page 31). The pins in the bsp
   are right (the stock firmware's trace in
   [2026-12-06-el71-slider-fixed.md](2026-12-06-el71-slider-fixed.md) reads pin 99 high, pin 39
   low); only the names are swapped. Trace output therefore labels the hall switch "SW2".
2. The slider keypad labels KP_IN1 × KP_IN5_OUT6 "DIRECT LINE" (SG2904) and KP_IN2 × KP_IN5_OUT6
   "MUSIC" (SG2909) (page 33, sheet29). The bsp's names may come from the stock firmware's key
   codes; the stock key table should decide.
3. The ID straps (page 6, sheet10: only HW_DET_MOB_TYPE4 pulled up) give 408; the comment is a typo.

## Minimal reproducer

Not run (found in a document task). In the bsp checkout:

```sh
grep -n 'OPEN_CLOSE\|HWID\|keys.MUSIC\|keys.PLAY_PAUSE' lib/data/board/siemens-el71.toml
```

## Effect on FW89

None on behaviour: FW89's board data lists both slider pins (`fw89_board_slider_gpio` = {39, 99})
and uses the bsp's key names only for roles. But `boards/el71.toml` maps the music role to `MUSIC`
= [1,6], the key the hardware labels DIRECT LINE; T3.3 should confirm which key the stock firmware
treats as the music key before settling the role map. The swapped slider names make traces and
FW89 debug output misleading.
