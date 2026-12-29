# The PMIC never has an event latched before the start, nor overtemperature at all

- Phones: all; seen on an sl65
- Status: open, seen in the source of 4338c1f979 (`qemu/hw/pmic/d1094xx/d1094xx.c`)

## What happens

`d1094xx_recv` answers a read of IRQ_STATUS_1 with bit 0 (charger) only, and of IRQ_STATUS_2 with
bit 4 (USB) only. IRQ_STATUS_1 bit 2, overtemperature, is never set, no property sets it, and every
start reads 0 unless a charger or USB is there.

## What should happen

An owner's SL65 (PMIC ID FC, type 0 revision 15; FW89 385ab380, 2026-12-29) answered FW89's first
read of the status at a start with 0x04 0x00, after a TURNOFF_REASON of 0x08:

```
pmic: id 0xfc (Dialog model 4 revision 15), last turn-off 0x08 by-register
charger: none, events 0x80 (status 0x04 0x00)
charger: PMIC overtemperature, switching off
```

The stocks are made for this: `pasic_init` reads both bytes once and checks only bits 0 and 1 of the
first (completion tag 2), and overtemperature is fatal only in later reads (tag 1), see
[../hw/sgold-s66-charging.md](../hw/sgold-s66-charging.md) fact 2. So a model needs status bits that
can be set before the start, bit 2 among them, and that raise PM_INT when not masked.

Not known: whether a read clears bit 2, as FW89 and the stock's order assume (the log has one read
only), and what sets it.

## Minimal reproducer

There is no way to set the bit, so only its absence can be shown:

```sh
E="python3 tools/emu/emu.py"
$E start gap-ot --device siemens-sl65 --flash <FW89 fullflash> --serial --trace-io PMIC
grep -E 'READ\[1\] 0[12]:' <trace.log>     # 01: 00 and 02: 00 at every start
$E stop gap-ot
```

A property `overtemp` of `/machine/peripheral/PMIC`, settable on the command line, would do.

## Effect on FW89

No emulator test could show that FW89 switched off a phone the stock starts.
`test/host/platform/test_pmic_info_sgold.c` covers the first read with a status that a read clears.
