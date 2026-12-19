# PL080 memory-to-memory transfers take no time and don't share the bus

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the PL080 model still finishes memory-to-memory transfers at once (source).
  Filed on /workspace/pmb887x-emu, commit 6c57ccee4a, binary `build-fresh/pmb887x-emu`
- Found by: spike S-display-path ([../spikes/S-display-path.md](../spikes/S-display-path.md))
- Status: open

## What happens

A channel set up for flow control 0 (memory to memory) runs its whole transfer, LLIs included,
the moment it is enabled: the terminal-count interrupt is raised at the same virtual time,
however many bytes were moved (`qemu/hw/arm/pmb887x/dmac.c`, lines 308–377 and 855–954). The
CPU's memory accesses and the DIF's channel 1 are not slowed while it runs. With
`PMB887X_MEMORY_TIMING=1` the CPU's own copies cost time, so DMA is compared against a timed CPU
copy and an untimed DMA one.

## What should happen

The PL080 moves one burst at a time over its AHB master, arbitrating with the CPU and the other
channels: a copy of n bytes takes at least n / (bus width × bus clock) and slows the other
masters on the same bus. The bsp's hardware test unit `dmac` (`unit/dmac/test.c`) checks the
transfers' results on hardware but does not time them, so the real rate is not known yet: it is
one of the spike's hardware steps.

## Minimal reproducer

A debug build of this branch, in the emulator:

```
tools/emu/haltest.py --board el71 --name gap-dma --suite dma
```

The suite's 96 x 40 copy (7680 bytes, 40 LLIs) reports 5 µs from start to the interrupt
(`tmp/hal-el71.log` of the spike), the same as a one-pixel copy. Or `test/emu/gfx_stats.py
--board el71 --protos off,dma2d --only list`: `img_dma` totals stay near zero for any size.

## Effect on FW89

The spike's DMA numbers (prototype "dma2d") are upper bounds; the decision on keeping the DMA
blits waits for the hardware timings. Nothing in FW89 depends on the timing.
