# PMIC key-click generator not modelled (crash sound)

**Date:** 2026-12-15. **Board:** all (D1094 on EL71, E71, S75, S68). **Component:** pmb887x-emu PMIC model.

## Problem

When the stock firmware crashes, it writes the D1094's key-click generator registers:
AMPLIFIER_GAIN_2 (0x44) = 0x24, TONE_CONTROL (0x46) = 0x5F, MONO_CONTROL (0x42) = 0x08. These
writes come from an exit hook ([../hw/pmic.md](../hw/pmic.md) facts 37–41), and the real phone
makes a short sound. The emulator stores the registers but produces no sound. Its audio output
gets nothing from the PMIC's tone generator, so the crash sound, and the key clicks generally,
can't be heard or checked there.

FW89 plays its own crash sound on the same generator at a panic (decisions.md D101). It can be
checked in the emulator only as bus writes.

## Minimal reproducer

On a flash image (not a RAM boot), run `fw89 crash-beep` on the debug console under
`emu.py … --trace-io PMIC --trace-time`. The expected PMIC writes, at I2C address 0x31:

```
44 = 24
46 = 2F
42 = 00
42 = 08        then 150 ms
42 = 00
42 = 08        then 150 ms
```

The console prints `crash-beep: 0`. The stock's own sequence (EL71v45, a KSAT fatal exit) is
`44 = 24, 46 = 5F, 42 = 08` (pmic.md fact 13 trace, 208.403 s).

## Expected

Each rising edge of 0x42 bit 3 (KEY_CLICK_EN) plays a click on the earpiece/loudspeaker path. Its
length comes from 0x46 bits 4:0, its tone from bits 6:5 and its level from 0x44 bits 7:6. The
encodings aren't known from documentation (pmic.md fact 39). A model needs the owner's recording
of a real phone, or the Dialog datasheet.

## Status

Not worked around. FW89's beep is implemented from the stock's sequence with different values and
host-tested on a fake bus (`test/host/hal/test_pmic_crash_beep.c`). On 2026-12-15 the EL71 debug
image put the six writes on the emulated bus both from `fw89 crash-beep` and from a real panic
(`fw89 logs crash`: the writes came after `crash: report written to EXIT`, with the two clicks
150.1 ms apart). Only hardware can show what it
sounds like.

**2026-12-15, later:** pmb887x-emu 9c9b5764b5's PMIC model has the generator
(`qemu/hw/pmic/d1094xx/d1094xx.c`, `d1094xx_click_write`, `d1094xx_click_render`: the tone from
TONE_LEVEL's frequency, the duration in cycles of it, KEY_CLICK_EN cleared when they have run, a
cold start after 950 ms idle). Whether the build FW89 tested with already had it was not checked.
FW89's key press now uses the same generator ([../hw/pmic.md](../hw/pmic.md) fact 42, D103); `test/emu/key_click_test.py` sees the key press's three writes on this emulator; a WAV capture of
`fw89 crash-beep` and of a key press is still to be made.
