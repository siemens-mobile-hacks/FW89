# The R65 boards have no microphone

- Phones: s66, s65, cx65, cx70, m65, c65, c72, sl65, c75, me75, cf75, sk65
- Status: open, seen in the board files of 4338c1f979

## What happens

`include/siemens-sgl-r65.toml` and `siemens-sk65.toml` have no `[peripheral.MICROPHONE]`, so a recording is silent, although the PMIC
model has the input, its supply and its gains. `include/siemens-sgl-sirius.toml` (CX75, M75) has one.

## What should happen

The stocks record through the same PMIC input as on the CX75 (49 = 22, 48 = CC; doc/hw/sgold-board-facts.md fact
38), so host audio should reach it.

## Minimal reproducer

```sh
grep -L 'peripheral.MICROPHONE' /workspace/pmb887x-emu-latest/hwdb/board/include/siemens-sgl-*.toml
```

With `[peripheral.MICROPHONE]`, `type = "microphone"`, `pins = { A = "PMIC:MIC1A", B = "PMIC:MIC1B" }` in a board
file that extends the S66's, the stock's route records what the host plays.

## Effect on FW89

`tools/emu/emu.py` adds it for its tests: `--device siemens-s66+mic`.
