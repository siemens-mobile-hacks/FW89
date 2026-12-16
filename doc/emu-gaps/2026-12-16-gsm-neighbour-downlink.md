# The paired network delivers one downlink per phone

## Reproduction

Use the two-cell network with one EL71 and one S75 debug build. From
FW89, with the network stopped and both fullflash paths configured, run

```sh
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --trace-meas --name neighbour-pair
```

Compare the successful FBSB results in the two serial logs under
`build/run/neighbour-pair-*/` with the BSC's measurement results in
`build/gsmnet/logs/bsc.log`. A neighbour's ARFCN in the cell monitor
can come from broadcast information. Confirming its identity requires
decoding its SCH.

## Observations

During the 2026-12-16 paired in-call SMS run (`incall-4`, SieGSM
747b4ba including 86b55c0), the EL71 synchronized to 512 and the S75
to 517. Neither synchronized to the other cell. The BSC received
reports including valid FULL and SUB downlink quality on both links.
All 24 results through the first BTS 0 disconnect had NUM_NEIGH=0.
[Clock skew](2026-12-16-gsm-trx-clock-skew.md) also interrupted this
run. It does not explain the routing restriction.

In the installed emulator's `bts/trxmux/trxmux.py`, each cell has one
attached client (lines 111–124). Downlink delivery at lines 174–175
sends that cell's bursts only to its own client. This agrees with the
[network audit](../research/emulator-gsm.md). A second emulator instance
supplies another subscriber on a different cell. It does not supply
a second downlink to the first receiver.

Checking a fresh neighbour BSIC, reselection and inter-cell handover
requires two cell signals at one receiver. Do not infer BSIC from the
network configuration. Same-cell timeslot reassignment can be tested
independently.
