# The BRF6150 answers HCI without its 32 kHz slow clock

- Phone(s): el71
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the BRF6150's inputs are still NSHUT_DOWN and CTS_HCI only: no slow clock
  (bsp, source). Filed on /workspace/pmb887x-emu-bt, commit b843c39334 (qemu 650b85d36e, bsp
  7a6bccba5d), binary /workspace/pmb887x-emu-bt/build/pmb887x-emu
- Found by: EL71 hardware check, FW89 9915e5ad (HARDWARE-9915e5ad.md §2)
- Status: open

## What happens

The model `hw/bluetooth/brf6150/brf6150.c` has two inputs, `NSHUT_DOWN` and `CTS_HCI`
(lines 1150–1151). It boots `BRF6150_BOOT_US` after reset release and answers H4 commands whether
or not the phone supplies the slow clock. With GPIO 61 left at its reset state and
`CGU_CON2.CLK32K_EN` clear, FW89 9915e5ad still passed `test/emu/bluetooth_test.py --board el71`:
discovery, pairing, PAN and HTTP.

## What should happen

On the phone the controller needs CLK32. FW89 9915e5ad without it, on the owner's EL71: reset
release, CTS active after 130 ms, HCI Reset sent (`tx=4`, transmit FIFO empty), then no byte and
no framing or overrun error for 2.5 s (`bluetooth: cmd 0c03 failed -110`, `rx=0`). Stock EL71v45
routes GPIO 61 to CLK32 (ALT1, 0xA04D65B8, 0.136 s) and sets `CLK32K_EN` (0xA054EAA0) 15 µs
before its reset pulse, and never clears it ([../hw/bluetooth.md](../hw/bluetooth.md)). The
model should stay silent on HCI until CLK32 runs, while still raising RTS, as the phone did.

## Minimal reproducer

```sh
git checkout 91722e57   # before the CLK32 fix
python3 tools/fw89.py build --board el71 --debug
FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin \
  python3 test/emu/bluetooth_test.py --board el71 --name gap --no-build   # PASS; fails on the phone
```

## Effect on FW89

The missing slow-clock setup passed every emulator check and reached the phone. The driver now
follows stock (badc9a8b); with it the owner's EL71 reached Ready and PAN on 2026-12-13. Until
the model checks the clock, only a phone run proves the clock setup.
