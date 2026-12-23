# The virtual GSM carrier has a fixed input level

- Phones: all
- Status: open, seen in the source of 631b8405c5

## What happens

The RF models use a fixed −60 dBm input when they compute the ADC amplitude
(`HD15515X_FAKE_SIGNAL_LEVEL_DBM`, `PMB627X_…` and `BRIGHT_6PLA_…` in `qemu/hw/gsm/`), and the
Osmocom path sends a fixed uplink RSSI of −60 dBm (`GSM_OSMOTRX_UPLINK_RSSI_MINUS_DBM` in
`gsm-osmotrx.c`). Neither the network nor the RF object has an input-level property. Changing the
ARFCN exercises another channel's calibration, not another signal. The noise is in
[2026-12-11-rx-level-and-noise-fixed.md](2026-12-11-rx-level-and-noise-fixed.md).

## What should happen

An adjustable per-carrier input level before the receiver gain and clipping would allow a controlled
fade and recovery. A change during reception should affect the next sample even if the gain telegram
stays the same ([../hw/gsm-l1-rf.md](../hw/gsm-l1-rf.md) facts 12, 13 and 22).

## Minimal reproducer

```sh
python3 tools/emu/emu.py start rf-level --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --serial
python3 tools/emu/emu.py mon rf-level 'qom-list /machine/peripheral/RF'
python3 tools/emu/emu.py mon rf-level 'qom-list /objects/gsm0'     # arfcn, pcs1900, gsmtap, netdev: no level
python3 tools/emu/emu.py stop rf-level
```

## Effect on FW89

Comparisons with the stock are limited to one level. The host sweep exercises the gain calculation
with synthetic monitor readings. Absolute RXLEV, camp tracking under fading, emitted power and
spectral compliance are unverified.
