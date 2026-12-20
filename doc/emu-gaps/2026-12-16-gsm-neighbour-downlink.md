# The paired network delivers one downlink per phone

- Phones: EL71 and S75
- Status: open. Source rechecked 2026-12-20 on pmb887x-emu dd0ab6e4fe
  (QEMU 0831352cbc, BTS 721aa69). The neighbour test was not rerun.

In `bts/trxmux/trxmux.py`, `attach` assigns a client one cell and
`read_downlink` forwards each cell's bursts only to its client.
In `qemu/hw/gsm/gsm-osmotrx.c`, `gsm_osmotrx_downlink_burst` rejects
an ARFCN different from the configured downlink. The two phones can
call through Osmocom, but neither receives both carriers for comparison.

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

## Idle search during a one-shot broadcast

Run the paired network's TN0 combined test with both debug images.

```sh
python3 third_party/siegsm/test/emu/gsmnet_cbch.py --no-build --multipage --name multi
```

In `retry2-multi` on 2026-12-16 the S75 on 512 received a complete
CBCH page at FN 7784–7937 and first blocks at 8192 and 8600. The log
only identifies the block sequence, so the topic of each first block
is uncertain. After the expected skip at 9008, the receiver logged
none of 9416, 9467 or 9518. Only the 0x33 tail at 9569 arrived. The
next four blocks at 9824–9977 and later repetitions could not replace
the missing first page, sent once by this test. In `retry3-multi`
the same test passed on both phones. The S75 logged a first block
at 7784, skipped 8192 and received full pages starting at 8600 and
9008. Both runs preceded the SDCCH/8 paging refresh. TN0 decisions
do not use that paging mask.

Later in the failed run a gap between FN 15689 and 16352 spanned a
failed FBSB on 517 at 15868 and reacquisition of 512 at 16158.
An earlier failure on 517 at 2506 and the 30-second GSM322 retry
interval are consistent with an intervening search. Rate-limited
FBSB logging does not establish whether it overlapped FN 9416.
The missing second downlink guarantees no successful 517 acquisition
on that receiver. It does not require leaving the serving cell for
hundreds of frames. [Stock idle synchronisation](../hw/gsm-l1.md#idle-synchronisation-between-scheduled-jobs-on-el71)
schedules a bounded attempt between serving jobs. A failed search
and subsequent reception can be checked here. Successful neighbour
synchronisation and timing restoration need both signals.

## Host SCTP requirement

After a session interruption the host running kernel 6.12.118 refused
SCTP sockets. A minimal check independent of the firmware is

```sh
python3 -c 'import socket; socket.socket(socket.AF_INET, socket.SOCK_STREAM, 132).close()'
```

This raised OSError 93 (protocol not supported). OsmoMSC failed to
open SGs and OsmoCBC failed to bind SBc-AP. Both exhausted 20 restarts
during `gsmnet_cbch.py --no-build --sdcch8 3 --loaded`. The phone
could camp but could not register. Check the MSC and CBC logs under
`build/gsmnet/logs` even if the supervisor and BSC report running.
Repeat on a host with SCTP support.
