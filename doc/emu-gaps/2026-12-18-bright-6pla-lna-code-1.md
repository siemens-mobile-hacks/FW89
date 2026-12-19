# The Bright 6PLA model gives front-end code 1 the lowest gain; the stock orders it between 2 and 0

- Phone(s): e71
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: `bright_6pla_lna_gain_db` unchanged. Filed on /workspace/pmb887x-emu, commit
  2f6ddc8e2e (and pmb887x-emu-bt b843c39334, the same function),
  `qemu/hw/gsm/bright-6pla/bright-6pla.c`
- Found by: task fw89-e71-rf (the Bright 6PLA driver), 2026-12-18
- Status: open

## What happens
`bright_6pla_lna_gain_db()` maps the gain telegram's bits 5:4 as 0 → 0 dB, 2 → −18 dB and every
other code, 1 and 3, → −36 dB. A gain telegram with code 1 (0x10) therefore gets the same gain
as code 3 (0x30), the lowest.

## What should happen
The E71 stock's four-code gain builder (A0B144AC, its range in bits 11:8) sends ranges 0–3 as
codes 0x30, 0x20, 0x10, 0x00 ([../hw/gsm-l1-rf-bright6pla.md](../hw/gsm-l1-rf-bright6pla.md)
fact 7). Its three-code builder sends 0x30, 0x20 and 0x00 for ranges 0–2, which the model
places at −36, −18 and 0 dB, the AGC's order. So code 1 belongs between −18 and 0 dB (range 2 of
the four). Its exact value is not known: there is no data sheet, and the stock E71 never sent
code 1 in T-E71-RF (46 s, scan, search, camp, transmit).

## Minimal reproducer
Read the model: `bright_6pla_lna_gain_db()` in `qemu/hw/gsm/bright-6pla/bright-6pla.c`.

## Effect on FW89
None today: FW89 sends codes 3, 2 and 0 only, as the stock's normal path does. The four-code path
(ops +0x9C/+0xA0) is not used by FW89, so nothing was left undone. The model also ignores R0 and
R3–R7, so the Bright's AFC sub-range (R7) has no effect in the emulator, like the AFC itself
([2026-12-06-afc-no-effect.md](2026-12-06-afc-no-effect.md)).
