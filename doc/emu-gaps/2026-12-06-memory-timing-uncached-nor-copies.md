# Memory timing: copies from uncached NOR cost as much as cached SDRAM

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: memory-timing sources unchanged since it was filed. Filed on
  /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary `build-fresh/pmb887x-emu`,
  with `PMB887X_MEMORY_TIMING=1`
- Found by: spike S9.1
- Status: open

## What happens

With the memory timing model on, a copy loop that streams through memory is charged as cache
line fills at the SDRAM's cost (`target/arm/tcg/arm9e-memory.c`, `arm9e_loop_memory_cycles`:
`timing->read_first_mcycles`, set from `SDRAM_READ_FIRST` in
`hw/arm/pmb887x/board/timings/memory.c`). That holds whatever the source is and whether it is
cacheable. The per-region data cost (`data_first_mcycles`, `FLASH_READ_FIRST` for flash) exists
but doesn't apply to such loops.

FW89 maps its NOR data banks uncached (`doc/architecture.md`, memory map), and the file system
(littlefs when this was measured, sieffs since D68) reads `/data` with copies from them (`platform/flashmap`). Reading a 637 KB file from `/data` takes
117 ms of guest time with the model and 116 ms without it (`fw89 read-bench`, EL71). Loading
the same file as a module reads 1.67 MB from NOR and the model adds almost nothing for it.

The model also uses the EL71's flash costs on the S75, whose burst flash runs at EBU/2
(`doc/hw/ebu-sdram.md` fact 16). That part is the flash-timing item of
[2026-12-06-ebu-sdram-timing-not-modelled.md](2026-12-06-ebu-sdram-timing-not-modelled.md).

## What should happen

An uncached load can't fill a cache line. Each load is its own bus access and pays the full
first-access latency. The model's own fitted cost for a data read from flash is
`FLASH_READ_FIRST` = 6.16 CPU + 26.88 EBU + 2.24 sync cycles, about 35 CPU cycles at
104/104 MHz. That is roughly 85 ns a byte for word loads. Whether `ldm` from an uncached
burst-flash window is one burst on the bus is not known; no hardware measurement exists yet.

## Minimal reproducer

```
FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin test/emu/loadspeed.py --board el71 --runs 1
FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin test/emu/loadspeed.py --board el71 --runs 1 \
	--memory-timing
```

Compare the `read /data/hdec.elf` line of the two summaries.

## Effect on FW89

Anything that reads `/data` (settings, the media index, loaded apps) looks faster in memory
timing mode than it may be. Spike S9.1 adds the worst case (35 cycles a word) as an upper
bound by hand, and lists the NOR read speed as a hardware measurement.
