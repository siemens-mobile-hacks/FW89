# EL71 and E71: the panel module's strap on DIF_CS1 reads low in every step

- Phones: el71, e71
- Status: open, seen in the source and board files of 631b8405c5

## What happens

The stock EL71 tells its four panel modules apart by a strap: with DIF_CS1 (GPIO 26) as an input it
drives DIF_CD (25), DIF_D0 (24) and DIF_D1 (30) low, then high, one after the other, and reads CS1
after each change ([../hw/display.md](../hw/display.md) facts 68, 69). In the emulator CS1 is an
unconnected input and reads 0 in all six reads. The stock's table takes that as type 2 (the JBT6K71,
the emulator's panel), sub-variant 1, so the picture is right.

## What should happen

CS1 reads what the emulated module's flex wiring gives. Which type 2 row (sub 0, 1 or 2: CS1
following D1, nothing or D0) a real JBT6K71 module gives isn't known. Types 1 and 3 can't be
presented at all; the owner's prototype E71 reads 0x28, type 3
([2026-12-15-pd161971a-panel.md](2026-12-15-pd161971a-panel.md)).

## Minimal reproducer

```sh
E="python3 tools/emu/emu.py"
$E start strap-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --trace-io GPIO --trace-time
# trace.log 0.971-1.078 s: six reads of GPIO_PIN26_DISP_CS1 at PC A04D1BB0, all DATA LOW
$E stop strap-el71
FW89_FULLFLASH_EL71=… python3 tools/emu/haltest.py --board el71 --suite dif   # "strap 0x00"
```

## Effect on FW89

FW89 drives the JBT6K71. The refusal of the L5F30007T (type 1, no driver), the PD161971A's selection
(type 3) and the other sub-variants are covered by the host tests `test_panel_detect` and
`test_display` only. A phone's strap is in its log (`display: panel strap 0x..`) and in
`fw89 display-info`.
