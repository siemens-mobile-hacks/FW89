# The virtual GSM carrier has a fixed input level

- Phones tested include EL71 and S75
- Emulator is /workspace/pmb887x-emu-latest at 902ba35e62, build/pmb887x-emu
- Found during the stock RF comparison on 2026-12-19
- Status open

## What happens

The HD15515x model uses HD15515X_FAKE_SIGNAL_LEVEL_DBM (-60) in
`qemu/hw/gsm/hd15515x/hd15515x.c` when computing ADC amplitude. Bright 6PLA
and PMB627x also have fixed levels. The built-in network and RF object expose
no input-level control. The Osmocom transport supplies fixed uplink RSSI in
`qemu/hw/gsm/gsm-osmotrx.c`. Changing the ARFCN exercises a different channel
calibration, without imposing a different incident signal.

## Minimal reproducer

From FW89, with FW89_FULLFLASH_EL71 set, run

```sh
python3 tools/emu/emu.py start rf-level --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --serial
python3 tools/emu/emu.py mon rf-level 'qom-list /machine/peripheral/RF'
python3 tools/emu/emu.py mon rf-level 'qom-list /objects/gsm0'
python3 tools/emu/emu.py mon rf-level 'qom-list /machine/peripheral/VCXO_TEMP'
python3 tools/emu/emu.py stop rf-level
```

The network has arfcn, pcs1900, gsmtap and netdev. The thermistor exposes an
integer temperature, which the live test sets successfully.

## What should happen

An adjustable per-carrier input level before receiver gain and clipping would
allow a controlled fade and recovery. A change during reception should affect
the next sample even if the gain telegram stays constant. See
[gsm-l1-rf.md](../hw/gsm-l1-rf.md), facts 12, 13 and 22, for the receiver
feedback and the differing DSP observations during scan and camp.

## Effect on FW89

Stock comparisons are limited to the fixed carrier. The host sweep exercises
the gain calculation with synthetic monitor readings. Absolute RXLEV, camp
tracking under fading, emitted power and spectral compliance remain unverified.
