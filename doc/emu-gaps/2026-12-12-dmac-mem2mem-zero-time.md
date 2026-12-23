# PL080 memory-to-memory transfers take no time and don't share the bus

- Phones: all
- Status: open, seen in the source of 631b8405c5 (`qemu/hw/amba/pl080-dmac/pl080-dmac.c`)

## What happens

A channel set up for memory to memory runs its whole transfer, LLIs included, the moment it is
enabled: the terminal-count interrupt comes at the same virtual time however many bytes were moved.
The CPU's memory accesses and the DIF's channel are not slowed while it runs. With
`PMB887X_MEMORY_TIMING=1` the CPU's own copies cost time, so a timed CPU copy is compared with an
untimed DMA one.

## What should happen

The PL080 moves one burst at a time over its AHB master, arbitrating with the CPU and the other
channels: a copy of n bytes takes at least n / (bus width × bus clock) and slows the other masters.
The bsp's hardware test `unit/dmac/test.c` checks the results but doesn't time them, so the real
rate isn't known.

## Minimal reproducer

`tools/emu/haltest.py --board el71 --name gap-dma --suite dma`: a 96 x 40 copy (7680 bytes, 40 LLIs)
reports 5 µs from start to the interrupt, the same as a one-pixel copy.

## Effect on FW89

DMA blit speeds measured in the emulator are upper bounds.
