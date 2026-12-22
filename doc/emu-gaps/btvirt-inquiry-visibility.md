# BlueZ btvirt reports page-only devices in inquiry

On 2026-12-21 the S75 on pmb887x-emu dd0ab6e4fe was connected to an
isolated BlueZ btvirt peer at /workspace/pmb887x-emu-bt/build/bluez.
Turn Bluetooth on, open My device and turn Discoverable off. From a
second virtual controller call inquire(path) from tools/emu/bt_peer.py.
The phone still appears, including its edited name.

The host controller test verifies HCI Write Scan Enable goes from 3 to 2
when hidden and back to 3 when visible. Bit 0 controls inquiry scan. Bit
1 allows paging a known address. In the virtual radio's emulator/btdev.c
around line 1044, inquiry results are filtered on bit 1, the same bit
as paging around line 1562. Verify discoverability over a physical radio.
