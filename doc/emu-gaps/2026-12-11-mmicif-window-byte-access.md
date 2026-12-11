# The MMICIF window rejects byte accesses: the W2182's index registers can't be read

- Phone(s): s75
- Emulator: /workspace/pmb887x-emu (qemu `hw/arm/pmb887x/mmicif.c`, the same in
  /workspace/pmb887x-emu-local)
- Found by: sound round 5 (the v47 bus-trace harness, [../hw/w2182.md](../hw/w2182.md) fact 64)
- Status: open

Follows [2026-12-07-s75-w2182-host-bus.md](2026-12-07-s75-w2182-host-bus.md) (no device behind
the window). Even with a device on the window, byte accesses never reach it.

## What happens

`mmicif_mmap_ops` declares `.valid.min_access_size = 2`, so qemu refuses every byte load and
store in the W2182 window (0xFA000000-0xFAFFFFFF) before the device sees it. The stock S75
firmware reads and writes the chip's index registers with bytes: a halfword
`(index & 0xF) | ((index & 0x10) << 3)` to 0xFA020000, then `ldrb`/`strb` at 0xFA000000 (v47
A03F03D0, A03F041C; v40 fact 8). The refused read leaves the stock's register at 0, so its chip
check (v47 A038D818: index 5 must be 0x11 and index 4 0x01) fails with 0x0C and the whole chip
set-up is skipped after the id read.

## What should happen

Byte accesses go to the device like halfword and word accesses (`.valid.min_access_size = 1`).

## Minimal reproducer

With a W2182 model on the window (the local test patch in the coordinator's kit,
`0003-fw89-local-w2182-stub.patch`, which also answers index 4 = 0x01 and index 5 = 0x11), run
the stock S75 v47 and set a gdb breakpoint at A038DD7C (the return from A038DA44): r0 = 0x0C,
and the stub logs no index read. With `min_access_size = 1` r0 = 0 and the set-up runs.

## Effect on FW89

None on FW89's own code (hal/w2182 reads index registers the stock's way, and the emulator has
no W2182 anyway). It blocked the stock trace of fact 64 until the local build allowed bytes.
