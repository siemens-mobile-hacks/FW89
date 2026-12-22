# C65 and SL65 frames show skewed and striped, though the DIF carries correct 130x130 frames

- Phone(s): c65, c72 (LH15KAH2 model), sl65 (L2F50250 model); FW89 on c65 shows the same
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: no change to the SGOLD display path since 2f6ddc8e2e; not rerun. Filed on
  /workspace/pmb887x-emu, commit 2f6ddc8e2e, binary build-fresh/pmb887x-emu (its bsp)
- Found by: SGOLD small panels (fw89-sgold-boards), 2026-12-17
- Rerun 2026-12-21 on emulator 631b8405c5 (qemu ea7781bb72, hwdb 30775c5): unchanged (C65v56)
- Status: open, cause unconfirmed

## What happens

The C65v56 stock reaches its "Siemens C65" screen at 18-25 guest seconds, but the screenshot is
wrong. A diagonal seam runs from about (43,0) to (118,112). On each side of it the picture is
shifted horizontally, so "mens C65" sits at the left and "Sie" at the right. Alternate rows are
tinted magenta and green, and the bottom 17 rows are white. The SL65v53 stock's idle picture shows
the same seam and row tinting. FW89's C65 frame, sent word by word by the CPU (BSY poll, no DMA),
renders skewed the same way (coordinator's report).

The traffic on the bus is correct. In the stock C65 trace the panel gets, before every frame,
RS high words 0401 0500 0682 0781 1B00. These select the LH15KAH2 window x 1..130, y 0..129, and
the model logs X_START 01, Y_START 00, X_END 82, Y_END 81. Then come 16900 RS-low halfwords (first
by the CPU, the rest by DMA channel 1). Taking those 16900 DIF_TB values from the trace and laying
them out 130 per row as RGB565 gives a correct, upright image. The SL65 sends 2A 01 82, 2B 01 82, 2C
and 16900 RS-high RGB565 words (window 1..130 x 1..130), which the L2F50250 model parses as
CASET/PASET/RAMWR.

The S6B33B2 model on the CF75 (128 wide, gram_x 0) shows both the stock's and FW89's frames
correctly. The two failing models are the 130x130 ones in a 132x132 GRAM with gram_x 1. The DIF
runs at BR 3 (C65) and BR 2 (SL65) there, and at BR 2 on the CF75. FW89's CPU-driven frames fail
too, so DMA pacing is not the cause.

## What should happen

The screenshot should show the 130x130 picture the guest sent: the stock's own words laid out at
the window the stock set. The evidence is stock firmware behaviour, the stock's frame as decoded
from its DIF_TB words.

## Minimal reproducer

From the FW89 root, with the clean C65v56 (or SL65v53; device `siemens-sl65`):

```sh
export PMB887X_EMU=/workspace/pmb887x-emu/build-fresh/pmb887x-emu
E="python3 tools/emu/emu.py"
N=gap-c65-skew
$E start "$N" --device siemens-c65 --flash /workspace/fullflashes/clean-fullflashes/C65v56.bin \
    --trace-io DIF,GPIO --trace-log LCD0 --trace-time
$E wait "$N" --seconds 25
$E shot "$N" "tmp/$N.png"
$E stop "$N"
grep -E 'LCD0\]: WR (04|05|06|07) ' "build/run/$N/trace.log" | tail -8
```

To see the correct frame, take the DIF_TB writes (F1B00020) of the last burst after the
`0401 0500 0682 0781 1B00` words. Expand the trace's `[xN]` repeats and keep the writes made
while GPIO25 is low. Draw them 130 per row as RGB565. Keep the screenshots and traces private
(stock content).

## Effect on FW89

The C65, C6V, C72 and SL65 display paths can't be accepted by screenshot in the emulator; only the
bus traffic can be compared with the stock's. Not worked around.

Related: the CF75 gap of 2026-12-13 (black stock screen) no longer reproduces on this emulator:
CF75v23 draws its 128x160 "Siemens CF75" screen with the bsp's S6B33B2 profile (30 s run,
`--device siemens-cf75`).
