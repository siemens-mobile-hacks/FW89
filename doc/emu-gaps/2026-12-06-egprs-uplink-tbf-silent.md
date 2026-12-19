# EGPRS cell: the phone acknowledges its uplink assignment but never sends

- Phone(s): el71 (the s75 announces the same EDGE capability; not run)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: not rerun (needs the Osmocom EDGE cell); can't tell. qemu 1ca9080373 changed
  only the built-in cell's TBF assignment. Filed on /workspace/pmb887x-emu, commit ef7555cf19 (qemu
  96ef1208ad, bts 01955ac), binary `build-fresh/pmb887x-emu`; Osmocom network from native packages
  (`tools/gsmnet/gsmnet.py`, OsmoPCU 1.5.3, OsmoBTS 1.12.0 osmo-bts-trx)
- Found by: task S8.1
- Status: open; cause not isolated

## What happens

On a cell with EDGE enabled (`gsmnet.py start --egprs`, BSC `gprs mode egprs`), the stock EL71
registers, but GPRS attach never completes: `AT+CGACT=1,1` gets no answer for more than 150 s.
The phone announces EGPRS multislot class 10 ([../hw/radio-capabilities.md](../hw/radio-capabilities.md)),
so the PCU gives it EGPRS uplink TBFs. With osmo-pcu's TBF logging at debug level, each attempt
goes:

1. `TBF(UL:…:E:…)` allocated on TS 4, Packet Uplink Assignment sent on PACCH (TS 7).
2. `Rx Packet Control Ack (reason=UL_ASS)`: the phone decoded the assignment and answered.
3. The TBF enters FLOW, and no uplink RLC block arrives: N3101 counts up to its maximum, T3169
   expires, the TBF is freed.

That repeated 24 times in one run; the same failure (N3101 exceeded) appeared in all three runs.
On the same network with `gprs mode gprs`, the attach succeeds.

Possibly related: the emulator's TRX link accepts only downlink bursts of exactly 148 bits
(`qemu/hw/gsm/gsm-osmotrx.c:184-186`, `gsm_osmotrx_store_downlink`), so 8PSK bursts (MCS-5–9)
can't reach the phone, and the emulator's air interface has no 8PSK at all. The failing step,
though, is the phone's first uplink data block, which at the PCU's initial MCS would be GMSK.

## What should happen

An EDGE phone on an EDGE cell sends its uplink data on the assigned TBF (at least at the GMSK
MCS-1–4), and the attach completes as on a GPRS-only cell.

## Minimal reproducer

```sh
python3 tools/gsmnet/gsmnet.py start --sgsn PATCHED_SGSN --egprs    # see the research doc §3
# PCU debug log: telnet to the cell's PCU VTY (gsmnet.cell_values(N)['PCU_VTY_PORT']),
#   enable / logging enable / logging level tbf debug / logging level tbful debug
python3 tools/gsmnet/stock_check.py --out tmp/egprs --skip sms,call
python3 tools/gsmnet/gsmnet.py stop
grep -c 'N3101 exceeded' build/gsmnet/logs/pcu*.log
```

`stock_check` stops at the GPRS step (no answer to `AT+CGACT`/`AT+CGATT?`); one of the
`pcu*.log` files has many `N3101 exceeded MAX (10)` lines for `TBF(UL:…:E:…)`.

## Effect on FW89

- **G2:** FW89 can't test EGPRS in the emulator. Until this is fixed FW89 should announce GPRS
  only (no EGPRS multislot class in the MS Radio Access Capability), which also keeps it working
  on EDGE cells in the emulator.
