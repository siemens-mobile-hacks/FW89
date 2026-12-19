# The emulated PMIC has no part for the stock's types 1, 3 and 5 or for an unknown identification

- Phone(s): el71, s75, s68
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the D1094 model still knows revisions EC, ED, DB, BB and AA only (source).
  Filed on /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: the PMIC "any revision" task (2026-12-12)
- Status: open

## What happens

`qemu/hw/pmic/d1094xx/d1094xx.c` picks its reset registers, IDENTIFICATION (0x00) included, from
the `revision` property, and knows five parts (`d1094xx_get_reset_regs()`): 0xED (0x85), 0xEC
(0x94), 0xDB (0xFC), 0xBB (0x9C) and 0xAA (0x86). Any other revision is refused ("Unknown PMIC
revision"). The EL71, S75 and S68 board files use 0xED. In the stock's decode (id & 0x87,
[doc/hw/pmic.md](../hw/pmic.md) fact 16) these are types 2, 0, 0, 0 and 4. No part presents
type 1 (& 0x87 = 0x04), type 3 (0x05, such as the owner's S75 PMIC 0x25), type 5 (0x06, EL71
only) or an identification the stock doesn't know (type 0xF, for example 0x00).

## What should happen

Real phones carry other parts: the owner's S75 reads 0x25 (`pmic: id 0x25 (ST model 5
revision 4)`, [doc/hardware-bringup.md](../hardware-bringup.md)). The stock firmware branches on
types 0/1, 2/3, 4/5 and 0xF (pmic.md facts 24–36). A part (or an identification property) for
0x04, 0x05/0x25, 0x06 and an unknown value would let the stock's and FW89's paths for them run.

## Minimal reproducer

```sh
grep -n 'case 0x' /workspace/pmb887x-emu/qemu/hw/pmic/d1094xx/d1094xx.c   # ec ed db bb aa only
# FW89's device variant sets the revision (tools/emu/emu.py PMIC_REVISIONS); there is no value
# for 0x25:
tools/emu/haltest.py --board s75 --suite pmic --name gap-pmic --pmic aa   # 0x86, type 4: works
```

## Effect on FW89

FW89's handling of types 1, 3, 5 and 0xF is covered by host tests only
(`test/host/hal/test_pmic_types.c`, every identification on every board) and by the code facts.
Types 0, 2 and 4 also run in the emulator (`haltest.py --pmic ec|ed|aa`). Type 3 takes the
same paths as type 2 on every board, so the owner's S75 part is covered by the 0x85 runs. Nothing
is worked around.
