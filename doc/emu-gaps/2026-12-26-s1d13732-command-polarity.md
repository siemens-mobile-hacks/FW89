# The S1D13732 ignores the serial command and data polarity (register 003C bit 7)

- Phones: cx75, m75 (seen on the CX75 with an LR38826A)
- Status: open, seen in the source of 4338c1f979

## What happens

Behind the S1D13732 the LCD's command/data line is FPLINE. `s1d13732_transfer_word()`
(`qemu/hw/gpu/s1d13732/s1d13732.c`) always drives it low for a word 3000 (single command) and high
for a word 1000 (single data). Register 003C is stored and nothing reads its bit 7.

The CX75v25 stock drives the LR38826A with 16-bit register words whose bytes it all sends as 3000
words. It sets 003C bit 7 where the panel needs the line in the other state (A0B161D0, A0B15C40,
A0B15CC4, A0B15FDC, A0B162E8). In the emulator the line keeps one level, the panel model takes no
register, and the screen stays black. FW89, which drives the panel the same way, is black there too.

## What should happen

With 003C bit 7 set, FPLINE has the opposite level during single command words. That is an inference
from the stock's use of the bit; no S1D13732 manual is at hand.

## Minimal reproducer

`tools/re/stock_panel.py` puts the LR38826A on the CX75's board and its strap (panel select on FPDAT5)
into a private copy of the emulator's board files:

```
# FW89_FULLFLASH_CX75 set, the image built (tools/fw89.py build --board sgold-132x176 --debug)
python3 test/emu/sgold_panels.py --board s66 --name gap --no-build --only cx75-e0
```

Both the stock and FW89 send the panel's words, as the test shows, and neither shows a picture.
