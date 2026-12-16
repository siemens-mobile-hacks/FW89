# Java runtime and game profiles on EL71

These trials use an EL71 debug image under pmb887x-emu. Each game run
checks that QEMU inherited `PMB887X_MEMORY_TIMING=1`. JAR and image
identifiers below are SHA-256 prefixes. The games remain outside the tree.

## Clock reads

Rayman 3 (`ad55d3b1cdbc`) spent appreciable time reading the clock.
In an initial 1,100 PC samples during play, 80 landed in
`__udivmoddi4`, 44 in `.divsi3_skip_div0_test` and 37 in
`nxclock_gettime`. These helpers also have other callers. The disassembly
showed divisions by constants on the Java and NuttX clock paths.

To isolate the cost, relink the same debug archives with the Java clock
source from 4082008c and the following compiler options. The control
archives predate some of that revision's graphics changes. Use a temporary
BenchMIDlet that warms up with 4,000 calls to System.currentTimeMillis(),
then times five rounds of 100,000 calls each. Check each read against the
previous value and require the clock to advance each round. Run the
java_bench.py harness with memory timing. Each entry is a separate boot,
in guest milliseconds summed across the five rounds.

| Variant | Image | Runs (ms) |
| --- | --- | --- |
| Original debug options | `1de25e836359` | 2170, 2180, 2160 |
| ARM -O2 for javacall.c | `ab3edee577b3` | 1600, 1600, 1600 |
| Also -O2 for clock_systime_timespec.c | `56641622ca58` | 1070, 1100, 1070 |
| Instead add a 32-bit fast path for short uptimes | `e3d6f506b54c` | 980, 970, 960 |

56ac4e33 keeps both compiler options. They save 51% of median time at a
cost of 256 bytes in these images. The compiler replaces constant division
with multiplication while preserving NuttX's full-width tick arithmetic.
A separate 32-bit branch with a full-width fallback saved another 100 ms
per 500,000 calls. It agreed with the original on 2,008,005 test values
including tick boundaries under UBSan, but added another case to maintain
in shared code and gained little in gameplay.

For the gameplay comparison, press centre three times two seconds apart
after startup. Reset gfx-stats, collect 2,000 PC samples from the emulator
monitor about 5 ms apart, and read the displayed frame count and window
duration. Rayman 3 ran at 11.9, 12.9 and 12.8 displayed frames/s on the
original control, 13.5 in all three runs after the Java change, and 13.7, 13.6 and 13.5
with both options. The explicit 32-bit variant measured 13.7 once.
These short windows include scheduling and display waits. Game state is
not synchronized across boots. Treat the change in frame rate as indicative.
