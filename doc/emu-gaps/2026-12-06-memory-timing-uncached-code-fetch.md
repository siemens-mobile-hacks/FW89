# Memory timing: code fetched from uncached NOR costs the same as cached code

- Phones: all, with `PMB887X_MEMORY_TIMING=1`
- Status: open, seen in the source of 631b8405c5

## What happens

Instruction fetches go through one I-cache model for the whole machine. A translation block is
charged its `fetch_cycles` only when more than `fetch_cache_bytes` of other code ran since its last
lookup, at a cost that depends only on the region's fetch kind (flash or SDRAM). Whether the MMU
maps the page cacheable is never consulted, so a loop in an uncached NOR window that fits in the
I-cache costs nothing for its fetches.

The same FLAC decode took 2079.9 ms from its app area mapped cached and 2078.8 ms mapped uncached on
the EL71, and 2076.5 and 2075.8 ms on the S75 (medians of 5 boots). The SGOLD apps area cached
against uncached can't be measured for the same reason.

## What should happen

On the ARM926EJ-S a fetch from a page whose C bit is clear bypasses the I-cache (ARM926EJ-S TRM,
"Instruction cache"). Each instruction pays the NOR's first-access cost, about 35 CPU cycles at
104/104 MHz by the model's own fitted `FLASH_READ_FIRST`. Whether sequential fetches on an uncached
burst window become bursts isn't known. Either way the uncached decode should be several times
slower.

## Minimal reproducer

Decode a file in an app loaded in the apps area with the page table's cacheable bit set and cleared,
with `PMB887X_MEMORY_TIMING=1`, and compare the times.

## Effect on FW89

The emulator can't show that an executable mapping is really cached. Code left in an uncached window
by mistake would still run at full speed there, so "installed apps run at built-in speed" is a
hardware check.
