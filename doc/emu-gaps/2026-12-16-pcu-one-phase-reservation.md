# osmo-pcu: one-phase GPRS reservations outlive a multislot class update

- Project: OsmoPCU 1.5.3, not the emulator
- Phones: el71, s75
- Status: open; needs the two-cell Osmocom network

## What happens

The first uplink is assigned before the PCU knows the multislot class. Both PCUs initially used Rx=4
and Tx=4, then logged downlink class 1/0 and updated the MS class from 0 to 1. Their downlink
assignments still had mask 3C hex (TN2–5), more than the single receive slot the phones advertise.
In `src/gprs_ms.c`, `ms_set_ms_class` updates only the class field; in `src/alloc_algo.cpp`,
algorithm B reads both stored reservations and calls `find_multi_slots` only if one is absent. The
attach still succeeds (PDP Context Accept).

## What should happen

A reservation follows the class once it is known.

## Minimal reproducer

With EL71 and S75 debug images and the test network stopped:

```sh
python3 third_party/siegsm/test/emu/gsmnet_access.py --no-build --one-phase --packet
grep -hE 'Rx=|MS class|Allocated: .*slots' build/gsmnet/logs/pcu?.log
```

## Effect on FW89

The test reports the wider grant separately from the capability and checks the phone's selection
against both masks. A successful attach doesn't show reception on all four slots.
