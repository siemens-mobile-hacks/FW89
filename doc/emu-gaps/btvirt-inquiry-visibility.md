# btvirt reports page-only devices in an inquiry

- Project: BlueZ's virtual radio `btvirt`, not the emulator
- Phones: s75 (any with a BRF6150)
- Status: open

## What happens

A phone with Discoverable off still appears in an inquiry, with its edited name. btvirt's
`emulator/btdev.c` filters inquiry results on bit 1 of the scan enable, the bit for paging.

## What should happen

Bit 0 controls inquiry scan, bit 1 allows paging a known address. FW89's HCI Write Scan Enable goes
from 3 to 2 when hidden and back to 3 when visible (checked by the host controller test), so a
hidden phone must not answer an inquiry.

## Minimal reproducer

Turn Bluetooth on, open My device and turn Discoverable off. From a second virtual controller call
`inquire(path)` of `tools/emu/bt_peer.py`.

## Effect on FW89

Discoverability can be checked only over a physical radio.
