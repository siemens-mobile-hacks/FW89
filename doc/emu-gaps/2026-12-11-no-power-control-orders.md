# The built-in cell holds transmit power constant

- Phones: all on `--gsm cell`
- Status: open, seen in the source of 631b8405c5

## What happens

The built-in cell broadcasts MS_TXPWR_MAX_CCH 5 and puts the fixed level 5 in the L1 header of every
downlink SACCH block (`qemu/hw/gsm/gsm-bts.c`: `GSM48_MS_TXPWR_MAX_CCH`, `SACCH_MS_POWER_LEVEL`).
There is no option, monitor command or control loop to change them. A phone on it transmits at PCL 5
all the time, so a level ordered on the SACCH, the change at the reporting period and the 2 dB steps
(3GPP TS 45.008 4.7) never happen.

## What should happen

The built-in cell takes a level from the monitor (or a `--gsm-ms-power` option) and puts it in the
SACCH header (3GPP TS 44.004 7.2).

## Minimal reproducer

```sh
python3 tools/emu/emu.py start power-cell --device siemens-el71 --flash <EL71v45 fullflash> \
	--accessory data-cable --gsm-gsmtap 127.0.0.1
```

Every downlink SACCH block in the GSMTAP copy carries MS power level 5; the stock's ramp RAM
(`--trace-io TPU`, TPU_RAM +0x380 to +0x40C) is the same at every transmitting frame.

## Effect on FW89

FW89's level change on a channel (`third_party/siegsm/platform/gsm-l1/l1_txpower.c`) is checked by
the host test `test_l1_agc` (`l1_txpwr_toward()`) and with the Osmocom network, which does order
levels: an EL71 on a paired call received PCL 7 to 15 in turn, and its uplink headers followed
([../hw/gsm-l1-calibration.md](../hw/gsm-l1-calibration.md) fact 47). Stock and FW89 programmed
identical ramps at PCL 7 and 10
([../gsm-test-network.md](../gsm-test-network.md)). None of this
measures a phone's emitted power.
