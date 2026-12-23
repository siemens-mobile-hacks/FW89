# S75: the panel module's strap on DIF_CS1 reads low in every step

- Phones: s75
- Status: open, seen in the source and board files of 631b8405c5

## What happens

The stock S75 tells its panels apart by a strap: with DIF_CS1 (GPIO 26) as an input it drives DIF_CD
(25) and DIF_D0 (24) and reads CS1 three times ([../hw/display.md](../hw/display.md) fact 40). In
the emulator CS1 reads 0 in all three steps (strap 000). The stock S75 v40 and v47 then log "Unknown
display detected" and fall back to the SSD1286, which is also the emulator's panel, so the picture
is right for the wrong reason. A board file with another panel gives the same strap
([2026-12-16-s75-panel-selection.md](2026-12-16-s75-panel-selection.md)).

## What should happen

For the emulated SSD1286 module CS1 should read 1 in all three steps (strap 111), the value the
stock takes as "ALPS_SOLOMON_SSD1286". The evidence is the stock's decision, not a measurement. The
owner's S75 has the PCF8882 and gives strap 001
([../hw/s75-s68-panels.md](../hw/s75-s68-panels.md)).

## Minimal reproducer

```sh
FW89_FULLFLASH_S75=… python3 test/emu/display_test.py --board s75
# serial.log: display: panel strap 000: unknown, ssd1286 as in stock
FW89_FULLFLASH_S75=… python3 tools/emu/haltest.py --board s75 --suite dif   # "strap 0"
```

## Effect on FW89

FW89 follows the stock (unknown → SSD1286 with a warning), so the S75 tests run on the fallback path
only. The selection by strap is covered by the host test `test_panel_detect`.
