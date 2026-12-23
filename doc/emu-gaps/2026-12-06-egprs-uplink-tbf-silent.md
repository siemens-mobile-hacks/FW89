# EGPRS cell: the phone acknowledges its uplink assignment but never sends

- Phones: el71 (the s75 announces the same EDGE capability; not run)
- Status: open, cause not isolated; not rerun on 631b8405c5 (needs the Osmocom EDGE cell). First
  seen with OsmoPCU 1.5.3 and OsmoBTS 1.12.0

## What happens

On a cell with EDGE enabled (`gsmnet.py start --egprs`, BSC `gprs mode egprs`), the stock EL71
registers but GPRS attach never completes: `AT+CGACT=1,1` gets no answer for more than 150 s. The
phone announces EGPRS multislot class 10
([../hw/radio-capabilities.md](../hw/radio-capabilities.md)), so the PCU gives it EGPRS uplink TBFs:

1. `TBF(UL:…:E:…)` allocated on TS 4, Packet Uplink Assignment sent on the PACCH (TS 7).
2. `Rx Packet Control Ack (reason=UL_ASS)`: the phone decoded the assignment and answered.
3. The TBF enters FLOW and no uplink RLC block arrives: N3101 counts to its maximum, T3169 expires,
   the TBF is freed.

That repeated 24 times in one run and appeared in all three. With `gprs mode gprs` the attach
succeeds.

Possibly related: the TRX link takes only downlink bursts of exactly 148 bits
(`gsm_osmotrx_store_downlink` in `qemu/hw/gsm/gsm-osmotrx.c`) and the air interface has no 8PSK, so
MCS-5–9 can't reach the phone. The failing step, though, is the phone's first uplink data block,
which at the PCU's initial MCS would be GMSK.

## What should happen

An EDGE phone sends its uplink data on the assigned TBF, at least at the GMSK MCS-1–4, and the
attach completes as on a GPRS-only cell.

## Minimal reproducer

```sh
python3 tools/gsmnet/gsmnet.py start --sgsn PATCHED_SGSN --egprs   # ../gsm-test-network.md
# PCU debug log: telnet to the cell's PCU VTY (gsmnet.cell_values(N)['PCU_VTY_PORT']),
#   enable / logging enable / logging level tbf debug / logging level tbful debug
python3 tools/gsmnet/stock_check.py --out tmp/egprs --skip sms,call
python3 tools/gsmnet/gsmnet.py stop
grep -c 'N3101 exceeded' build/gsmnet/logs/pcu*.log
```

## Effect on FW89

EGPRS can't be tested in the emulator. FW89 announces GPRS only, which also keeps it working on EDGE
cells there.
