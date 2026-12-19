# One-phase GPRS reservations outlive a class update

- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: not rerun (needs the two-cell Osmocom network); can't tell.

EL71 and S75 debug images with SieGSM 016bc8b, two local cells,
OsmoPCU 1.5.3. Start with the test network stopped and both donor
paths configured. Run the following alone.

```sh
python3 third_party/siegsm/test/emu/gsmnet_access.py --no-build --one-phase --packet
grep -hE 'Rx=|MS class|Allocated: .*slots' build/gsmnet/logs/pcu?.log
```

The first uplink is assigned before the PCU knows the multislot
class. In the paired SMS report run with PCU tracing, both PCUs
initially used Rx=4 and Tx=4 and granted uplink mask 10 hex. Both
then logged downlink class 1/0 and updated the MS class from 0 to 1.
Their downlink assignments still had mask 3C hex (TN2–5). This
exceeds the single receive slot advertised by the phones. Both
phones reported the common TN4 and PDP Context Accept.

The matching 1.5.3 sources explain the sequence. In `src/gprs_ms.c`
lines 619–629, `ms_set_ms_class` updates the class field. In
`src/alloc_algo.cpp` lines 770–790, algorithm B reads both stored
reservations and calls `find_multi_slots` only if one is absent.
The test reports the wider grant separately from the capability and
checks the handset selection against both actual masks. A successful
attach does not verify reception on all four slots. No PCU settings
or driver scheduling rules were changed to force this result.
