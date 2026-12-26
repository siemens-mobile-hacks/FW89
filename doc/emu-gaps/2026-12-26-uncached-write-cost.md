# Memory timing: a single store to the SDRAM costs no more than its share of a burst

- Phones: el71, with `PMB887X_MEMORY_TIMING=1`
- Status: open, not rerun on another version. The phone's costs are fitted, not measured one by one

## What happens

The ARM926's data cache takes a line in on a read miss only, so a store to memory that isn't in the
cache is a transfer of its own on the SDRAM. On the EL71 a loop that writes a picture word by word
takes several times as long as one that stores eight words at a time. In the emulator both take
about the same: preparing a 240 x 320 picture as VUY words took 21 ms on the phone and 1.7 ms in the
emulator ([2026-12-21-el71-h263-display-timing.md](2026-12-21-el71-h263-display-timing.md)).

The data TCM is modelled as memory, but not its speed: code that moves its data there is no faster.

## What should happen

These costs, in CPU cycles at 208 MHz, give the times an EL71 logged for the conversions of seven
formats, most within 20 %:

| Access that misses the cache | Cycles |
|---|---:|
| a store of 1 to 3 words, a halfword or a byte | about 115 |
| a store of 4 words with one `stm` | about 76 |
| each further word of that `stm` | about 5 |

An access to the data TCM costs one cycle and never misses.

## Minimal reproducer

On a debug image, time a loop that fills 300 KB of SDRAM with `str` against one with `stmia` of
eight registers, after cleaning the cache.

## Effect on FW89

A change that helps the phone's display path or decoder shows little or nothing in the emulator, and
one that hurts isn't seen. FW89 has no workaround for it.
