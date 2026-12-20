# The built-in cell holds transmit power constant

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the built-in cell still orders a fixed SACCH power level (source). Filed on
  /workspace/pmb887x-emu, commit ef7555cf19, binary /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task G6 (transmit power the stock's way)
- Status: reproduced on the built-in cell. The two-cell Osmocom network now issues orders.

## External network on 2026-12-19

External registration runs on EL71 received PCL 7 and 10 in separate
runs. Stock and FW89 programmed identical ramps at each order. During a
two-phone FW89 call the EL71's downlink SACCH at FN 4718 ordered 8,
and the uplink reported 7 at 4718 and 8 at 4822. A BTS clock shutdown
at 5199 cut the trace short. The [external comparison](../research/gsm-osmocom-comparison.md)
includes the stock call and the distinction between power commands
and measured output.

## Updated 2026-12-16

The paired call in `night7-pair` stayed up long enough for the EL71 to receive
successive power levels from 7 to 15. They appear in the low five bits of the
first downlink SACCH octet, and subsequent uplink headers reflect them.
See [calibration fact 47](../hw/gsm-l1-calibration.md) for the observed frames
and the timing test. This does not measure the phone’s physical transmit power.

## What happens

The built-in cell (`--gsm cell`, the default) broadcasts MS_TXPWR_MAX_CCH 5 and puts the fixed
level 5 in the L1 header of every downlink SACCH block (`qemu/hw/gsm/gsm-bts.c`:
`GSM48_MS_TXPWR_MAX_CCH`, `SACCH_MS_POWER_LEVEL`, line 852). Nothing changes them: no option, no
monitor command, no power control loop. A phone on it transmits at PCL 5 from the access burst to
the end of every dedicated channel, so a level ordered on the SACCH, the change at the reporting
period and the 2 dB steps (3GPP TS 45.008 4.7) never happen.

The Osmocom network (`tools/gsmnet/gsmnet.py`, `--gsm trxmux`) could order one:
OsmoBSC 1.15's enable-mode command `bts 0 trx 0 timeslot <tn> sub-slot <ss> ms-power <dBm>`
changes a live channel's level, and `ms max power` the cell's. But its dedicated channels are
short: the location update's SDCCH and the call of `test/emu/gsmnet_call.py` last about a second
(its MSC ends calls to its own subscribers), two or three SACCH periods, too little for an order to
arrive and the steps to follow.

## What should happen

A test cell that can order levels: the built-in cell taking a level from the monitor (or a
`--gsm-ms-power` option) and putting it in the SACCH header, or a dedicated channel on the
Osmocom network that stays up (a call that is put through, or one held by the test) so that
`ms-power` can be sent during it. Evidence for the wanted behaviour: 3GPP TS 45.008 4.7 and 44.004
7.2 (the ordered level in the SACCH L1 header).

## Minimal reproducer

```sh
python3 tools/emu/emu.py start g6-cell --device siemens-el71 --flash /workspace/es89/EL71v45.bin \
	--accessory data-cable --gsm-gsmtap 127.0.0.1
```

Every downlink SACCH block in the GSMTAP copy carries MS power level 5, from the first to the
last; the stock's ramp RAM (`--trace-io TPU`, TPU_RAM+0x380 to +0x40C) is the same at every
transmitting frame.

## Effect on FW89

FW89's level change on a channel (`l1_tx_param()`, `l1_tx_frame()` in
`platform/gsm-l1/l1_txpower.c`: the ordered level from the next reporting period on, one 2 dB step
every 13 frames) is checked only by the host test (`l1_txpwr_toward()`), not in the emulator, and
not against the stock: the stock's own rule for applying an order on a dedicated channel wasn't
found in the code (the level reaches `FUN_a0b1ec72` through paths not traced) and no trace has
one.
