# Memory timing: code after `ldr pc`, `ldm …{pc}` or `mov pc, rN` counts as fetched

- Phone(s): el71, s75, s68 (any phone in `PMB887X_MEMORY_TIMING=1` mode)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: `arm9e_is_jump` unchanged. Filed on /workspace/pmb887x-emu, commit ef7555cf
  (QEMU submodule 96ef1208), binary /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: Java speed, round 2 (doc/java.md "Speed")
- Status: open

## What happens

In memory-timing mode a translation block's instruction-fetch cost and its share of the I-cache
(`arm9e_set_fetch_cycles`, qemu/target/arm/tcg/translate.c) are the lines from the block's
first instruction "up to the first jump or the end of the page". `arm9e_is_jump` knows only
`b`, `bx rN`, `mov pc, lr` and `ldmfd sp!, {…, pc}`. Every other instruction that leaves the
straight line is not a jump to it: `ldr pc, [rN, rM, lsl #2]`, `ldr pc, [rN, #x]`,
`ldm rN, {…, pc}` with another base, `mov pc, rN` (N ≠ lr), `add pc, …`, `bl` and `bxj`. A block
that ends in one of them is charged, and counted against the 16 KiB I-cache, for the code that
follows it in memory up to the next `b` or the 1 KiB page's end, code it never runs.

An interpreter is the worst case: phoneME's bytecode templates each end in the dispatch
`ldr pc, [r5, rX, lsl #2]` and lie one after another. In FW89's S75 image (2026-12-11, main
9c47179b) a template entry is charged **11.3 lines on average for the 2.1 it runs to its
dispatch** (fast_invokevirtual 25 for 5, iadd 21 for 2, fast_invokestatic 18 for 3, iinc 15
for 2; `spans.py` below). Every dispatch is a TB lookup, so the "lines since" counter of the
I-cache model advances five times too fast: 16 KiB of lines are "passed" after a few dozen
bytecodes, the templates count as evicted and pay a whole run of flash lines again.

Measured (FW89 S75 debug image, a CPU microbenchmark MIDlet, ms by the phone's clock, default
mode / memory timing): a loop 1290 / 1680, static calls 330 / 380, interface calls 420 / 520,
but **virtual calls 430 / 4410** and **StringBuffer appends 400 / 5690**: whether a loop slows
1.2× or 14× depends on where its templates fall in a 1 KiB page relative to the next `b`, not on
how much code it runs. The stock VM is affected too (its handlers end in `bxj r12`, which isn't a
jump to the model either, doc/hw/stock-java.md fact 1), but its handler layout differs, so the
two firmwares' memory-timing figures can't be compared fairly.

## What should happen

The ARM926EJ-S fills an I-cache line on a miss of a fetch the pipeline makes, and its pipeline
fetches at most a couple of words past a branch: an indirect branch, a load to PC or BXJ leaves
the line just as `b` does (ARM926EJ-S Technical Reference Manual, DDI 0198, "Caches and write
buffer"; the model's own comment says straight-line code fills lines "up to the first jump").
The span should end at any instruction that writes PC unconditionally: in ARM state `ldr pc`,
`ldm … {pc}` (any base), data processing with Rd = 15, `bl`/`blx`, `bx`/`bxj`; in Thumb state
`pop {pc}`, `bx`, `blx`, `b`, `bl` pairs, `mov pc`/`add pc` (high registers).

## Minimal reproducer

1. Build an S75 debug image (`python3 tools/fw89.py build --board s75 --debug`).
2. `python3 doc/emu-gaps/2026-12-11-fetch-span-indirect-jumps.assets/spans.py
   build/s75-debug/fw89-s75.elf 30` prints, per template, the lines the model charges and the
   lines to the template's own dispatch.
3. Timing: run a MIDlet whose loop is virtual calls (`a.get()` and `b.get()` on two classes,
   300 000 times) with `test/emu/java_bench.py --board s75 --jar J` and again with
   `--timing memory`: 10× slower, against 1.2× for a loop of static calls.

## Effect on FW89

Java speed work judges the interpreter in the default mode and reads memory-timing figures as
"I-cache pressure, overstated": FW89 does not reorder its code or add branches to suit the
model. The stock's memory-timing JBenchmark score (2223, doc/hw/stock-java.md fact 11) carries
the same error for its own layout.
