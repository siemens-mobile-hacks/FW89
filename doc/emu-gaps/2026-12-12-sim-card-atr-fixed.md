# The virtual SIM card's ATR is fixed: no card with another TA1 can be presented

- Phone(s): el71, s75, s68
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: the SIM PPS follow-up (TA1 0x18, 2026-12-12)
- Status: open

## What happens

`qemu/hw/smartcard/gsm-sim.c` answers every reset with the constant `GSM_SIM_ATR` = 3B 10 95
(TA1 0x95: Fi 512, Di 16). Its properties (`imsi`, `operator`, `ki`, `pin1`/`pin2`/`puk1`/`puk2`,
`pin1-enabled`, `storage`) and `emu.py start`'s `--sim-*` options change nothing in the ATR.
The other card model, `iso7816-host-card.c`, takes its ATR from a host PC/SC reader (libcacard
`VReader`), which the container doesn't have.

## What should happen

Real cards differ: the owner's EL71 card answers `3b 16 18 72 04 01 01 01 00` (TA1 0x18, Fi 372,
Di 12; doc/hw/sim.md fact 16). The stock firmware picks a different PPS for each TA1 (doc/hw/sim.md
fact 24): none for no TA1, 01 or 11; FF 10 94/95 for 94, 95 and 96; FF 00 FF for every other value.
Only the 95 path can be traced. An ATR property (for example `atr=3B9618...`) on `gsm-sim` would
let the stock's other paths and rates 0 and 1 be traced.

## Minimal reproducer

```sh
tools/emu/emu.py start stock --device siemens-el71 --flash EL71v45.bin --accessory data-cable \
	--trace-io SIM --trace-time --gsm off
grep -m4 'SIM_RXB' build/run/stock/trace.log   # 3B 10 95 on every boot, whatever --sim-* says
```

## Effect on FW89

The stock's handling of TA1 other than 0x95 is taken from its code only (doc/hw/sim.md fact 24):
the PPS FF 00 FF, the PPS FF 10 94 7B, and the rates 0 (BRF 0x5D, TXSPC 3, RXSPC 0x28) and 1
(BRF 0x10, TXSPC 2, RXSPC 0xFF) are not traced. FW89's choice for each TA1 is covered by a host
test (`test/host/platform/test_sim_pps.c`), not by an emulator run. Nothing is worked around.
