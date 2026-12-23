# Memory timing: copies from uncached NOR cost as much as cached SDRAM

- Phones: all, with `PMB887X_MEMORY_TIMING=1`
- Status: open, seen in the source of 631b8405c5

## What happens

A copy loop that streams through memory is charged as cache line fills at the SDRAM's cost
(`target/arm/tcg/arm9e-memory.c`, `read_first_mcycles` from `SDRAM_READ_FIRST` in
`hw/ifx/soc/pmb887x/timings/memory.c`), whatever the source is and whether it is cacheable. The
per-region data cost (`FLASH_READ_FIRST` for flash) exists but doesn't apply to such loops. FW89
maps its NOR data banks uncached and the file system copies from them (`platform/flashmap`): reading
a 637 KB file from `/data` takes 117 ms of guest time with the model and 116 ms without.

The model also uses the EL71's flash costs on the S75, whose burst flash runs at EBU/2
([../hw/ebu-sdram.md](../hw/ebu-sdram.md) fact 16).

## What should happen

An uncached load can't fill a cache line: each is its own bus access and pays the full first-access
latency. The model's own fitted cost for a data read from flash is 6.16 CPU + 26.88 EBU + 2.24 sync
cycles, about 35 CPU cycles at 104/104 MHz or 85 ns a byte for word loads. Whether `ldm` from an
uncached burst window is one burst on the bus isn't known; there is no hardware measurement.

## Minimal reproducer

Time the read of a large file from `/data` in a debug image, with and without
`PMB887X_MEMORY_TIMING=1`.

## Effect on FW89

Anything that reads `/data` (settings, the media index, loaded apps) looks faster in memory-timing
mode than it may be. Take 35 cycles a word as the upper bound by hand.
