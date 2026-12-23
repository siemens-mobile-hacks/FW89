# The emulated PMIC has no part for the stock's types 1, 3 and 5 or for an unknown identification

- Phones: el71, s75, s68
- Status: open, seen in the source of 631b8405c5

## What happens

`d1094xx_get_reset_regs()` in `qemu/hw/pmic/d1094xx/d1094xx.c` picks the reset registers,
IDENTIFICATION (0x00) included, from the `revision` property and knows five parts: 0xED (0x85), 0xEC
(0x94), 0xDB (0xFC), 0xBB (0x9C) and 0xAA (0x86). Any other revision is refused. The EL71, S75 and
S68 boards use 0xED. In the stock's decode (id & 0x87, [../hw/pmic.md](../hw/pmic.md) fact 16) these
are types 2, 0, 0, 0 and 4. No part presents type 1 (0x04), type 3 (0x05), type 5 (0x06, EL71 only)
or an identification the stock doesn't know (type 0xF).

## What should happen

Real phones carry other parts: the owner's S75 reads 0x25 (ST, model 5, revision 4), type 3. The
stock branches on types 0/1, 2/3, 4/5 and 0xF (pmic.md facts 24–36). An identification property for
0x04, 0x05/0x25, 0x06 and an unknown value would let those paths run.

## Minimal reproducer

```sh
grep -n 'case 0x' /workspace/pmb887x-emu-latest/qemu/hw/pmic/d1094xx/d1094xx.c   # ec ed db bb aa only
tools/emu/haltest.py --board s75 --suite pmic --name gap-pmic --pmic aa   # 0x86, type 4: works
```

## Effect on FW89

Types 1, 3, 5 and 0xF are covered by host tests only (`test/host/hal/test_pmic_types.c`, every
identification on every board). Type 3 takes the same paths as type 2 on every board, so the owner's
S75 part is covered by the 0x85 runs.
