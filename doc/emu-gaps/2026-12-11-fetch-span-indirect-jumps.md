# Memory timing: code after `ldr pc`, `ldm …{pc}` or `mov pc, rN` counts as fetched

- Phones: all, with `PMB887X_MEMORY_TIMING=1`
- Status: open, seen in the source of 631b8405c5

## What happens

A translation block's fetch cost and its share of the I-cache (`arm9e_set_fetch_cycles`,
`qemu/target/arm/tcg/translate.c`) are the lines from its first instruction up to the first jump or
the end of the page. `arm9e_is_jump` knows only `b`, `bx rN`, `mov pc, lr` and `ldmfd sp!, {…, pc}`.
A block that ends in `ldr pc, […]`, `ldm rN, {…, pc}` with another base, `mov pc, rN`, `add pc, …`,
`bl` or `bxj` is charged, and counted against the 16 KiB I-cache, for the code that follows it up to
the next `b` or the end of the 1 KiB page, code it never runs.

An interpreter is the worst case: phoneME's bytecode templates each end in
`ldr pc, [r5, rX, lsl #2]` and lie one after another. In an S75 image a template entry is charged
**11.3 lines on average for the 2.1 it runs** (fast_invokevirtual 25 for 5, iadd 21 for 2,
fast_invokestatic 18 for 3, iinc 15 for 2). The I-cache model's "lines since" counter advances five
times too fast, so templates count as evicted after a few dozen bytecodes and pay their flash lines
again.

Measured on the S75 (a microbenchmark MIDlet, ms, default mode / memory timing): a loop 1290 / 1680,
static calls 330 / 380, interface calls 420 / 520, but **virtual calls 430 / 4410** and
**StringBuffer appends 400 / 5690**. Whether a loop slows 1.2× or 14× depends on where its templates
fall in a page. The stock VM is affected too (its handlers end in `bxj r12`,
[../hw/stock-java.md](../hw/stock-java.md) fact 1) but with another layout, so the two firmwares'
memory-timing figures can't be compared fairly.

Ordinary C code pays too, through its calls. `bl` doesn't end a span, and the code after each `bl` is a
block of its own whose span runs to the same next `b`. In a cold function with several calls every return
charges the rest of the function again, with lines that the entry has just paid for. FW89 on the EL71, 40 s of
an MP3 sent to an AAC headset, one build against one of the day before (million cycles; "true misses" from a
16 KiB 4-way cache with 32-byte lines put into a private copy of the emulator):

| | By the model | By true misses |
|---|---:|---:|
| `output_main` | +26 | +1.8 |
| The whole phone | +148 (1.9 %) | about +32 (0.4 %) |

The number of instructions was the same. The decoder has the lowest priority, so its elapsed time grew by 10 %
in the model and not at all with the cache.

## What should happen

The ARM926EJ-S fetches at most a couple of words past a branch (ARM926EJ-S TRM, DDI 0198, "Caches
and write buffer"). The span should end at any instruction that writes PC unconditionally: in ARM
state `ldr pc`, `ldm … {pc}` with any base, data processing with Rd = 15, `bl`/`blx`, `bx`/`bxj`; in
Thumb state `pop {pc}`, `bx`, `blx`, `b`, `bl` pairs, `mov pc`/`add pc`.

A line that the calling block has just paid for shouldn't be charged again after the return.

## Minimal reproducer

1. `python3 tools/fw89.py build --board s75 --debug`
2. `python3 doc/emu-gaps/2026-12-11-fetch-span-indirect-jumps.assets/spans.py <the build's fw89 ELF> 30`
   prints, per template, the lines the model charges and the lines to the template's own dispatch.
3. Run a MIDlet whose loop is virtual calls (`a.get()` and `b.get()` on two classes, 300,000 times)
   with `test/emu/java_bench.py --board s75 --jar J` and again with `--timing memory`: 10× slower,
   against 1.2× for a loop of static calls.

## Effect on FW89

Java speed is judged in the default mode; memory-timing figures are read as "I-cache pressure,
overstated". Code isn't reordered to suit the model. `playback-aac` can run dry under its
`hold` load (a thread of higher priority keeps the CPU) for this reason. The stock's memory-timing JBenchmark score
(2223, stock-java.md fact 11) carries the same error for its own layout.
