# The Bright 6PLA model gives front-end code 1 the lowest gain; the stock orders it between 2 and 0

- Phones: e71
- Status: open, seen in the source of 631b8405c5

## What happens

`bright_6pla_lna_gain_db()` (`qemu/hw/gsm/bright-6pla/bright-6pla.c`) maps the gain telegram's bits
5:4 as 0 → 0 dB, 2 → −18 dB and every other code, 1 and 3, → −36 dB. The model also ignores R0 and
R3–R7.

## What should happen

The E71 stock's four-code gain builder (A0B144AC, its range in bits 11:8) sends ranges 0–3 as codes
0x30, 0x20, 0x10, 0x00 ([../hw/gsm-l1-rf-bright6pla.md](../hw/gsm-l1-rf-bright6pla.md) fact 7), and
its three-code builder sends 0x30, 0x20 and 0x00 for ranges 0–2, which the model places at −36, −18
and 0 dB. So code 1 belongs between −18 and 0 dB. Its value isn't known: there is no datasheet, and
the stock E71 never sent code 1 in a 46 s trace (scan, search, camp, transmit).

## Minimal reproducer

Read `bright_6pla_lna_gain_db()`.

## Effect on FW89

None: FW89 sends codes 3, 2 and 0 only, as the stock's normal path does.
