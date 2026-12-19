# Memory timing: code fetched from uncached NOR costs the same as cached code

- Phone(s): el71, s75; s66 (D114: the SGOLD apps area cached against uncached, 2026-12-18, not
  measurable for this reason)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: memory-timing sources unchanged since it was filed. Filed on
  /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary `build-fresh/pmb887x-emu`,
  with `PMB887X_MEMORY_TIMING=1`
- Found by: spike S9.2
- Status: open

## What happens

With the memory timing model on, instruction fetches go through one I-cache model for the whole
machine (`include/accel/tcg/memory-timing.h`, `tcg_memory_timing_fetch`). A translation block
is charged its `fetch_cycles` only when more than `fetch_cache_bytes` of other code ran since its
last lookup. Its cost depends only on the region's fetch kind (`PMB887X_FETCH_FLASH` or
`PMB887X_FETCH_SDRAM`, `hw/arm/pmb887x/board/memory.c`). Whether the MMU maps the page
cacheable is never consulted.

So code running from an uncached NOR window is charged like cached code. A loop that fits in the
I-cache costs nothing for its fetches, though on the phone every instruction would be a separate
bus access.

Spike S9.2 ran the same FLAC decode from its app area mapped cached (`ROM_CACHED`) and mapped
uncached (`fw89 xip-map uncached`). With memory timing it took 2 079.9 ms cached and
2 078.8 ms uncached on the EL71, and 2 076.5 and 2 075.8 ms on the S75 (medians of 5 boots).

## What should happen

On the ARM926EJ-S a fetch from a page whose C bit is clear bypasses the I-cache (ARM926EJ-S TRM,
"Instruction cache", cacheable and non-cacheable accesses). Each instruction then pays the
NOR's first-access cost. By the model's own fitted figures that is about 35 CPU cycles at
104/104 MHz (`FLASH_READ_FIRST`, see
[2026-12-06-memory-timing-uncached-nor-copies.md](2026-12-06-memory-timing-uncached-nor-copies.md)).
Whether sequential fetches on an uncached burst window become bursts isn't known. Either way the
uncached decode should be several times slower, not equal.

## Minimal reproducer

```
FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin test/emu/xipspeed.py --board el71 --runs 1 \
	--memory-timing
```

On branch `fw89-xipapps`, compare the summary's `decbench test.flac xip` and
`decbench test.flac xip-uncached` lines.

## Effect on FW89

The emulator can't show that an executable mapping is really cached. If FW89 (or the S9.2
prototype) left code in an uncached window by mistake, the emulator would still run it at full
speed. S9.2 lists "installed apps run at built-in speed" as a hardware check for this reason.
