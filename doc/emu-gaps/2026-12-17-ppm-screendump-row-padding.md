# PPM screenshots of a 130-pixel-wide screen are skewed

- Phones: c65, c72, sl65 (130 × 130 panels); any screen whose width isn't a multiple of 4
- Status: open, reproduced on 631b8405c5; the cause is confirmed. It is QEMU's own code
  (`qemu/ui/ui-qmp-cmds.c`), not the phone models'

## What happens

Screenshots of the C65 and SL65 have a diagonal seam, rows tinted magenta and green, and white rows
at the bottom. The emulated panel is right. `ppm_save()` writes `pixman_image_get_stride(linebuf)`
bytes per row, and pixman rounds a row up to a multiple of 4 bytes, so a 130-pixel row (390 bytes)
becomes 392. PPM has no row padding, so every reader sees each row start 2 bytes later than the one
before. Widths of 128, 132, 176 and 240 need no padding.

## What should happen

Each row is `width * 3` bytes.

## Minimal reproducer

```sh
E="python3 tools/emu/emu.py"
$E start ppm --device siemens-c65 --flash <copy of C65v56>
$E wait ppm --seconds 25
$E mon ppm stop
$E mon ppm "screendump /tmp/c65.ppm"
$E mon ppm "screendump /tmp/c65.png -f png"
$E stop ppm
stat -c %s /tmp/c65.ppm    # 50975: a 15-byte header and 130 rows of 392 bytes, not 390
```

The PNG is correct: it equals the PPM with the last 2 bytes of each row dropped.

## Effect on FW89

`tools/emu/emu.py shot` uses the PPM, so it can't be used to accept the C65, C6V, C72 and SL65
screens. `screendump -f png` gives a correct picture.
