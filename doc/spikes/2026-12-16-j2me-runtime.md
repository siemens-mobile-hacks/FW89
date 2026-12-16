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

## Canvas transfers

Alonso Racing (`4a30b1804d0c`) asks to repaint the whole canvas even
when it draws into a small corner. In a preliminary trace, 536 of 2,000
play samples hit java_frame_write. During 11.27 s, the game submitted 985
full 240 × 320 writes and the panel presented 141 frames.

5c876631 tracks the furthest changed column and row in screen coordinates.
On a full canvas repaint it copies only the region from the origin through
those bounds. Text and vector draws conservatively include the clip.
Partial and interrupted paints keep their pending bounds. Handing out the
screen pixel array disables the optimization for that display. Window
changes still copy the full new window. GameCanvas uses its own explicit
flush paths. No game frame is throttled or discarded.

For the following results, relink the current EL71 debug archives with
both clock changes. Use image `d04e1044ffe7` before and `4d303fb5aa70`
after. Collect 1,400 startup samples, wait four seconds, then send F1,
centre, F1, centre, F1 (150 ms holds, two seconds between events).
Reset gfx-stats and collect 2,000 play samples. Repeat from a new boot.
Both runs reached the race.

| Run | Guest ms | Frame writes | Time in writes (‰) | Panel pixels | Displayed frames/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| Before 1 | 11280 | 927 | 299 | 10828800 | 12.5 |
| After 1 | 11182 | 1490 | 69 | 2978400 | 14.3 |
| Before 2 | 11422 | 959 | 309 | 10982400 | 12.5 |
| After 2 | 11231 | 1531 | 71 | 2998320 | 14.3 |

GT Racing (`4cf8265db3ac`, same sequence with 1 in place of F1) still
touches the full canvas. It ran at 14.2 and 14.1 frames/s respectively,
with 154 and 152 permille in writes. The host MIDP checks cover translated
clips, earlier partial writes, retained raw pixels and window changes.

### Opaque copy experiment

In a preliminary GT Racing trace 911 of 2,000 play samples landed in
copy_opaque. An isolated ARM trial loaded eight pixels with LDM, ORed
each with opaque alpha, then stored with STM. The opcodes were present
in the linked image. A temporary probe repeatedly drew a 176 × 208
opaque image at varying offsets with a 172 × 198 clip, in three groups
of 250 draws. It measured 800/790/790 ms in the control
(`7ce1c07bbd5e`) and 800/800/800 ms in the trial (`3399a62ba4ad`).
Pixel hashes agreed after every group. GT Racing measured 14.2 versus
14.3 displayed frames/s and Alonso 12.5 in both. These trials used
earlier system archives and full-frame sends. There was no repeatable
reason to keep target-specific assembly.

## Tile maps

The compiler trace in Alonso Racing put 70 of 379 samples outside the
linked image in TiledLayer.paint. A further 68 of the 2,000 play samples
were in the blit native entry. 055b5c75 draws the visible map in one KNI
call. The same gfx_blit handles the clipped tiles, including masked and
translucent pixels. Sheets drawn into themselves still snapshot each
tile in order in Java. A bad index stops the native draw without retrying
the partially drawn map. ASan and UBSan checks in test_blend.c compare
all three blit modes to individual pixel draws and exercise malformed
cells, animated references and truncated maps.

The temporary scroll test uses a 32 × 32 ARGB sheet with 8 × 8 tiles.
Pixel i has RGB `i * 314537 & 0xffffff` and alpha 0 for multiples of 17,
113 for other multiples of 13 and 255 elsewhere. Set a 64 × 32 map to
`(7*x + 71*y) % 17`, except for `(x + 2*y) % 13 == 1`, which gets an
animated tile initially pointing to tile 4. Warm up with four paints to
a 176 × 208 mutable image clipped to (3, 7, 172, 198). In round j, move
the map for i = 0..99 to `(7 - (i % 53)*5 - j, i % 46 - 33)`, select
animation frame `i % 17` and paint. Outside each timed round fold each
ARGB pixel into the running 32-bit hash with `h = 31*h + pixel`.
All runs gave -868013922, -839318614 and 806659312 after rounds 0..2.

| Image | 100 paints per round (ms) | Total (ms) | Alonso writes / guest ms | Frames/s |
| --- | --- | ---: | --- | ---: |
| Before, `4d303fb5aa70` | 890, 870, 890 | 2650 | 1490 / 11182 | 14.3 |
| Batch trial, `d1debaf9592f` | 590, 500, 510 | 1600 | 1829 / 11022 | 14.2 |
| Batch with sheet division only on fallback, `5ce58f46c086` | 560, 510, 500 | 1570 | 1879 / 11377 | 14.3 |
| Plus compact map trial, `49cb65b7a14c` | 560, 510, 510 | 1580 | 1933 / 11221 | 14.2 |

The same Alonso replay submitted more writes at essentially the same
display rate. The standard bench.jar took 2020 ms before and 2100 ms
with the batch path in one run each, with scene hash 3781214b and all
intermediate hashes identical. The stock benchmark does not use tile
maps. The gain is specific to the workloads above.

29ebea76 validates fill rectangles once and keeps animation slots only
for animated tiles. Previously a 1,024-tile sheet allocated 1,024
unneeded integers per map and replacement constructed an entire second
grid. In three rounds of 500 pairs of 56 × 26 and 6 × 6 rectangular
fills on the same 64 × 32 map, the guest measured 420/410/380 ms before
and 110/110/110 ms after. Another 50 same-size replacements per round
(64 × 64 sheet, 2 × 2 tiles) took 100/10/10 ms before and less than a
10 ms timer tick in each round after. The initial test using an animated
cell exposed a stale index exception in the second round on the old
build. Static cells were used for the comparable timings. The revised
code also completes the animated test, preserves associations on equal
or larger sheets and clears cells when the sheet has fewer static tiles.
The Java host checks cover sheet mutation, animation, self-drawing and
invalid references. The final change uses a direct loop to clear the map
on a shrinking sheet, outside these timed cases.

## Single-precision arithmetic

AMF Xtreme Bowling (`0f406e3c15c5`) put 161 of 2,000 play samples in
jvm_fmul during one window. Another run landed far fewer there as game
state changed. The following tests separate the arithmetic cost from
game pacing. Both EL71 images use the same application archives and
MIDP library from the canvas comparison. Only the VM library changes.

Patch 0019 in 233046c9 switches phoneME's ARM generator to its existing
C++ alternatives for float multiplication and division. These use the
compiler's software helpers, already linked in the image. The two
generated routines share an underflow label emitted by the multiplier.
Disabling just the multiplier leaves the generated divider with an
undefined symbol. The exploratory multiplication-only link retained
the whole old interpreter under a renamed multiplier symbol and linked
the C++ multiplier for compiled callers. The final build uses both
supported switches and removes the unused generated code.

For each operator, a temporary BenchMIDlet starts at 1.2f and applies
that operator with operands 0.99999f, 1.00001f, 1.00001f and 0.99999f
in order on every iteration. Warm up for 10,000 iterations. Each timed
round resets to 1.2f and runs 200,000 iterations. All rounds ended at
Float.floatToIntBits value 1067030938, also the host JDK result.

| Image | Multiply (guest ms) | Divide (guest ms) | Bytes |
| --- | --- | --- | ---: |
| Generated, `4d303fb5aa70` | 330, 320, 330 | 810, 810, 800 | 8526228 |
| Toolchain, `40d4c59455d5` | 240, 230, 240 | 660, 650, 660 | 8524276 |

Total time for 2.4 million operations fell 28% for multiplication and
19% for division. To check more than the timed loop, fold the results
of Float.floatToIntBits into a 32-bit hash starting at 1, multiplying by
31 and adding the next result. First try all pairs from these input bit
patterns, then 25,000 pairs from successive 32-bit values of
`r = 1664525*r + 1013904223`, starting with r = 1993.

```
00000000 80000000 00000001 80000001 007fffff
00800000 80800000 3f800000 bf800000 7f7fffff
ff7fffff 7f800000 ff800000 7fc00000 ffffffff
```

Both images and the host agreed on 920329748 for products and 1068300150
for quotients. With memory timing enabled, java_math.py passed in both
compiled and interpreted modes (1,235 values and 83 strings with zero
differences in each mode). java_m3g.py passed all checks, including frame
hashes ccb7a4c1, 4ea6e31a, ebe8a792 and 6a1e617b.

For the game replay, follow the same sampling protocol as Alonso but
send centre three times after startup. The two control windows saw
319 and 334 writes in 11.30 and 11.29 seconds at 7.2 and 6.4 displayed
frames/s. The preliminary multiplier-only image (`e617e53e18e9`) saw
414 writes in 11.24 seconds at 8.0 frames/s. The final image saw 389
writes in 11.34 seconds at 7.1 frames/s. The arithmetic improvement is
clear in the isolated tests. These game samples do not establish a
displayed frame rate gain. In the final run 528 samples still landed
in game_pixels copying the two independently mutable screen snapshots.
