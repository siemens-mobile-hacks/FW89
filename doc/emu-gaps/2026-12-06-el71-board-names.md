# EL71 board data: slider switch names swapped, key names shifted, DIF_HD's EXTI7 missing

- Phone(s): el71
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bsp e0a5937), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: schematics research ([../hw/board-el71.md](../hw/board-el71.md) facts 4–6, 10–13, 60);
  items 2, 4 and 5 completed by T3.3 from the stock key table ([../hw/keypad.md](../hw/keypad.md)
  facts 13, 16–19)
- Status: fixed in bsp 8bf8f314 ("correct GPIO aliases for KE800, KE970, S75 and EL71": item 1's
  names), ed6d39f6 ("correct EL71 and S68 board data": items 2-4) and 7500e76f ("route DIF_HD to
  EXTI7 on PMB8876": item 5). FW89 follows them from bsp 43e8e23: `boards/el71.toml` takes
  `BROWSER`, `MUSIC` and `PLAY_PAUSE` by their names, and the key log's slider byte reads 01 (SW1,
  pin 99, high) for the same pin levels that read 02 under the swapped names

## What happens

`bsp/lib/data/board/siemens-el71.toml`:

1. aliases `MMCI_DAT1 = "OPEN_CLOSE_SW1"` (GPIO 39) and `DIF_HD = "OPEN_CLOSE_SW2"` (GPIO 99),
   and fixes `OPEN_CLOSE_SW2 = 1`;
2. names the keys at [1,6] `MUSIC` and [2,6] `PLAY_PAUSE`;
3. has the comment `# HWID 407` above strap values that give 408 (TYPE4 = 1);
4. names the side key at [2,10] `PTT`;
5. (`bsp/lib/data/pmb8876.cfg`, all phones) lists `DIF_HD` (GPIO 99, line 226) without an
   external interrupt function.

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
   "MUSIC" (SG2909) (page 33, sheet29). The stock key table agrees with the schematic: [1,6] has
   code 0x11 and [2,6] code 0x1D. These are the codes of the S75's [1,6] (bsp `BROWSER`, the
   OPERATOR key) and [2,6] (bsp `MUSIC`, the TASK key). In the stock EL71, [1,6] opens the music
   library and [2,6] the media player. The bsp's EL71 `MUSIC` belongs at [2,6], and [1,6] is the
   DIRECT LINE key.
3. The ID straps (page 6, sheet10: only HW_DET_MOB_TYPE4 pulled up) give 408; the comment is a typo.
4. [2,10] has code 0x15 in the stock table, the code of the S75's `PLAY_PAUSE` side key. The
   firmware has no separate PTT code (keypad.md facts 17–19).
5. The stock firmware sets GPIO 99 to input function ALT2 and enables EXTI7 for the slider
   (keypad.md facts 13–14). Expected: `ALT2_IS=SCU:EXTI7` on `DIF_HD`. The emulator's module
   table is generated from the same cfg (`qemu/hw/arm/pmb887x/gen/cpu_modules.c:363` routes EXTI7
   only from T_OUT8). So even with a movable slider, the emulator wouldn't raise EXTI7 from pin
   99.

## Minimal reproducer

Not run (found in a document task). In the bsp checkout:

```sh
grep -n 'OPEN_CLOSE\|HWID\|keys.MUSIC\|keys.PLAY_PAUSE\|keys.PTT' lib/data/board/siemens-el71.toml
grep -n 'DIF_HD' lib/data/pmb8876.cfg
```

Key codes: Ghidra `/es89/EL71`, table at A08089D4 (EL71) and A08088DC (S75); see keypad.md fact 16.

## Effect on FW89

None on behaviour: FW89's board data lists both slider pins (`fw89_board_slider_gpio` = {39, 99})
and uses the bsp's key names only for roles. `boards/el71.toml` maps the music role to the bsp's
`PLAY_PAUSE` and `play_pause` to the bsp's `MUSIC` (T3.3). FW89's key codes keep the bsp's names,
so `fw89 key-log` on the EL71 prints `MUSIC` for the DIRECT LINE key and `PTT` for the
play/pause side key. `hal/src/gpio/gpio.c` lists DIF_HD → EXTI7 itself. The swapped slider names
make traces and FW89 debug output misleading.
