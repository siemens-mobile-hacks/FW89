# PPM screenshots of a 130-pixel-wide screen are skewed: `screendump` writes row padding

- Phone(s): c65, c72, sl65 (the 130 × 130 panels); any screen whose width isn't a multiple of 4
- Emulator: /workspace/pmb887x-emu-latest, commit 631b8405c5 (qemu ea7781bb72). First seen on
  2f6ddc8e2e. The code is QEMU's own (`ui/ui-qmp-cmds.c`), not the phone models'
- Found by: SGOLD small panels (fw89-sgold-boards), 2026-12-17; cause found 2026-12-21
- Status: open, cause confirmed

## What happens

Screenshots of the C65 and SL65 have a diagonal seam, rows tinted magenta and green, and white rows
at the bottom. The emulated panel is right: the display controller, the LH15KAH2 and the L2F50250
draw the frame the phone sent. Only the PPM file is wrong.

`ppm_save()` converts each row into a pixman line buffer and writes
`pixman_image_get_stride(linebuf)` bytes of it. Pixman rounds a row up to a multiple of 4 bytes, so a
130-pixel row (390 bytes) is written as 392. PPM has no row padding, so every reader sees each row
start 2 bytes, two thirds of a pixel, later than the one before. Widths of 128, 132, 176 and 240 have
no padding, which is why the other phones' screenshots are right.

## What should happen

Each row should be `width * 3` bytes. Writing that instead of the stride would fix it.

## Minimal reproducer

With the clean C65v56 (or SL65v53, `siemens-sl65`), take both formats of the same frame:

```sh
E="python3 tools/emu/emu.py"
$E start ppm --device siemens-c65 --flash C65v56.bin
$E wait ppm --seconds 25
$E mon ppm stop
$E mon ppm "screendump /tmp/c65.ppm"
$E mon ppm "screendump /tmp/c65.png -f png"
$E stop ppm
stat -c %s /tmp/c65.ppm    # 50975: a 15-byte header and 130 rows of 392 bytes, not 390
```

The PNG is correct. On both phones it equals the PPM with the last 2 bytes of each row dropped.

## Effect on FW89

`tools/emu/emu.py shot` uses the PPM, so the C65, C6V, C72 and SL65 screens can't be accepted by its
screenshots. Not worked around. `screendump -f png` gives a correct picture.
