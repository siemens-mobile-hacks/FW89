# The two-cell network delivers one downlink per phone

- Phones: all on `--gsm trxmux`
- Status: open, seen in the source of 631b8405c5 (`bts` 721aa69)

## What happens

In `bts/trxmux/trxmux.py`, `attach` assigns a client one cell and `read_downlink` forwards each
cell's bursts only to its own client; `gsm_osmotrx_downlink_burst` (`qemu/hw/gsm/gsm-osmotrx.c`)
rejects an ARFCN other than the configured downlink. Two phones can call each other through Osmocom,
but neither receives both carriers. In a paired call the EL71 synchronised to 512 and the S75 to
517, neither to the other cell, and all 24 measurement results had NUM_NEIGH=0. A second emulator
instance supplies another subscriber on another cell, not a second downlink to the first receiver.

## What should happen

A receiver hears every cell in range, so that a phone can check a neighbour's BSIC, reselect and
hand over.

## Minimal reproducer

With one EL71 and one S75 debug build and the network stopped:

```sh
python3 third_party/siegsm/test/emu/gsmnet_pair.py --no-build --trace-meas --name neighbour-pair
```

Compare the successful FBSB results in the serial logs under `build/run/neighbour-pair-*/` with the
BSC's measurement results in `build/gsmnet/logs/bsc.log`. A neighbour's ARFCN in the cell monitor
can come from broadcast information; its identity is confirmed only by decoding its SCH. Don't infer
a BSIC from the network configuration.

## Effect on FW89

- Neighbour BSIC, reselection and inter-cell handover can't be tested. Reassignment to another
  timeslot of the same cell can.
- A phone camped on one cell searches the other's carrier in vain. A failed search can cost it
  blocks of a one-shot broadcast, so a CBCH page sent once may be missed; the
  `gsmnet_cbch.py --multipage` test passes when the page is repeated. Successful neighbour
  synchronisation and the timing after it need both signals
  ([../hw/gsm-l1.md](../hw/gsm-l1.md#idle-synchronisation-between-scheduled-jobs-on-el71)).
