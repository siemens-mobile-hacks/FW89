# EL71: the panel module's strap on DIF_CS1 reads low in every step

- Phone(s): el71 (e71 likewise, not run)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the panel strap is still not modelled (source). Filed on
  /workspace/pmb887x-emu-bt, commit b843c39334, binary /workspace/pmb887x-emu-bt/build/pmb887x-emu
- Found by: task EL71 panel detection (research review item 6)
- Status: open

## What happens

The stock EL71 tells its four panel modules apart by a strap: with DIF_CS1 (GPIO 26) as an
input it drives DIF_CD (25), DIF_D0 (24) and DIF_D1 (30) low, then high, one after the other,
and reads CS1 after each change ([../hw/display.md](../hw/display.md) facts 68, 69). In the
emulator CS1 reads 0 in all six reads, in the stock v45 and in FW89. No pin "follows", which
the stock's table takes as type 2 (the JBT6K71, the emulator's panel), sub-variant 1. So the
picture is right, but the strap is not modelled: CS1 is an unconnected input.

## What should happen

CS1 should read what the emulated module's flex wiring gives. Which of the type 2 rows (sub 0, 1
or 2: CS1 following D1, nothing, or D0) a real JBT6K71 module gives is not known: no phone's
strap value has been read yet (FW89 logs it, `display: panel strap 0x.. (cd .. d0 .. d1 ..)`, and
`fw89 display-info` shows it). Until then the emulator's 0x00 can't be called wrong, only
unmodelled; types 1 and 3 can't be presented at all.

## Minimal reproducer

```sh
E="python3 tools/emu/emu.py"
$E start strap-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --trace-io GPIO --trace-time
# trace.log 0.971-1.078 s: six reads of GPIO_PIN26_DISP_CS1 at PC A04D1BB0, LR A060A480,
# all 00000100 (DATA LOW), between the writes of fact 68
$E stop strap-el71
FW89_FULLFLASH_EL71=… python3 tools/emu/haltest.py --board el71 --suite dif   # "strap 0x00"
```

## Effect on FW89

None for the EL71's own panel: FW89 follows the stock table and drives the JBT6K71. The refusal
of the L5F30007T (type 1, no FW89 driver), the PD161971A's selection (type 3, the E71
prototype's 0x28; [2026-12-15-pd161971a-panel.md](2026-12-15-pd161971a-panel.md)) and the other
sub-variants are covered by the host tests `test_panel_detect` and `test_display` only.
