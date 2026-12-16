# Java game startup and partial arcs, 16 December 2026

Follow-up to [the first memory-timed trials](2026-12-16-j2me-memory.md).
EL71 debug, PMB887x emulator, `PMB887X_MEMORY_TIMING=1` checked in the QEMU
process environment. All times are guest times. No measurements on hardware.

## Method

The control is the EL71 build at `9237f312`, relinked from the same archive
snapshot as the candidates. Only the affected Java objects, decoder objects
and MIDP ROM were replaced for an experiment. SHA-256 prefixes below refer
to whole image files including headers, which carry the revision at link
time. Intermediate trials used temporary diagnostic builds. The PC sampler,
test MIDlets and timing probes were kept out of the firmware.

| Additional local suite | JAR SHA-256 prefix | Use |
|---|---|---|
| Tetris demo | c545cbfd2138 | Startup and play |
| Worms Forts K700 | e869598fa290 | Startup to language screen |
| 2Fast2Furious | e8a7e87a91c8 | Startup and play |
| KawaiKart | 3d839f421144 | Startup to language screen |
| FatalForce | 3d8afb7f8c41 | Startup and animation |
| Shaft K700 | 4b7e5827e9d8 | Startup only |

With the UI held and animations disabled, launch each suite with
`fw89 j2me run`. Read R15 from QEMU's monitor 1,400 times at about 5 ms
wall intervals, mapping PCs through the linked ELF. For play, press centre
three times about two seconds apart, reset graphics counters and sample
2,000 PCs. Read `gfx-stats` for elapsed guest time and displayed frames.
These samples locate work. They include interrupt and idle time, and
generated JIT code has no ELF symbols. Input timing and scene progression
vary slightly. Small differences between single runs are inconclusive.

## PNG startup

`HuffmanTree_makeFromLengths2` alone took 557/1,400 launch samples in Tetris
and 141/1,400 in Worms. For a comparison with matching content, start
the suite without key presses and collect counters after 20 seconds.
A temporary probe used an otherwise idle graphics counter around native
PNG decoding, including inflation, filtering, conversion and freeing the
buffer. Each row covers the same number of images and pixels in each build.

| Suite | Images | Pixels | LodePNG -O2 (µs) | miniz -Og (µs) | miniz -O2 (µs) |
|---|---:|---:|---:|---:|---:|
| Tetris | 56 | 285,986 | 5,689,605 | 3,146,300 | 2,603,276 |
| Worms | 7 | 266,142 | 3,066,287 | 1,775,075 | 1,495,391 |

Images `7bb7d949ccf7`, `e2502b0eccba` and `fd774328d70e` respectively.
Tetris displayed 154 frames in 20.748 s with LodePNG, 203 in 20.804 s
with optimized miniz. This includes startup. Tetris runs near 14 frames/s
during play. The optimized miniz path uses an exact-size destination and
keeps the decompressor state off the VM stack. Host sanitizer tests cover
truncated input at every prefix of a small test stream, invalid headers
and block types, bad checksums and wrong output sizes.

## Manifest and automatic key selection

Temporary `System.currentTimeMillis()` readings bracketed manifest
processing and the class scan. Compare the total of both stages because
the JAD override moved into the manifest helper. The clock ticks in 10 ms
steps. The new reader first requests the manifest through phoneME's open
suite archive. It retains a direct JAR reader for missing or unsuitable
resources. Automatic key selection inflates ZIP class entries into the
declared size, bounded at 256 KiB, using the same miniz helper.

| Suite | Before (ms) | After (ms) | Detected in both |
|---|---:|---:|---|
| Tetris | 260 + 240 | 40 + 140 | Nokia |
| 2Fast2Furious | 240 + 110 | 40 + 70 | Nokia |
| KawaiKart | 180 + 50 | 50 + 50 | Siemens |
| FatalForce | 280 + 140 | 60 + 100 | Siemens |

Images `3b32cbc928f9` and `dba7099f9118`. A separate -O2 build of the
class scanner cost 992 bytes and changed scan times by at most one tick
in these four games. Kept the regular compiler settings.

## Copying image data

With the graphics changes through `05b22431` included, a small MIDlet
loaded the 64-pixel-wide bench tile five times to warm up and then
three groups of 40 times. Each row reports total ms over 120 decodes.
The test accumulated widths to check all loads completed.

| Source | Previous | Single IDAT slice | Also direct stream reads |
|---|---:|---:|---:|
| Byte array | 1,010 | 800 | 790 |
| JAR resource | 1,730 | 1,600 | 1,250 |

Images `d5775c41ef90`, `32ee68553f09`, `2817cb69476d`. The native
decoder borrows a single IDAT payload for the duration of a call. Split
payloads still need joining. The Java fallback gets an exact copy so it
cannot read subsequent chunks. Stream reads use the JAR's remaining byte
count as a bounded hint and can grow for unknown lengths. The host suite
also decodes embedded PNGs, split and empty chunks, and short reads.

## Partial arcs

2Fast2Furious spent 120/2,000 active samples in `gfx_arc` and 52 in
`__divdf3`. After bounded integer sweep tests with a double-precision
fallback near the boundary, the counts fell to 58 and 9. Display rates
were 10.9 and 10.0 frames/s respectively, so no demonstrated FPS gain.
The isolated test on a 64×64 image drew 150 filled 19×15 and 150 outlined
21×18 arcs at varying angles in each round.

| Image | Round 1 (ms) | Round 2 | Round 3 | Total |
|---|---:|---:|---:|---:|
| f3ca019c4a66 | 1,350 | 1,330 | 1,320 | 4,000 |
| fe11a30b509a | 190 | 160 | 170 | 520 |

Both cumulative pixel hash sequences were `-1043845180`, `-1560947411`,
`194965563`. The host ellipse test compares sweeps and clipping against
the floating-point reference.

## VM tick interval

Changed only the VM's `TickInterval` value in the control. Alternated runs
of bench.jar with memory timing and a ten-second settling period. All
twelve runs passed scene `3781214b` and the PNG checks.

| Interval (ms) | Run 1 (ms) | Run 2 | Run 3 | Median |
|---|---:|---:|---:|---:|
| 30 (default) | 2,610 | 2,460 | 2,480 | 2,480 |
| 10 | 2,230 | 2,330 | 2,490 | 2,330 |
| 20 | 2,430 | 2,430 | 3,210 | 2,430 |
| 50 | 2,620 | 2,760 | 2,570 | 2,620 |

The 10 ms setting had the best median. In play, Tetris went from 14.3
to 14.2 frames/s, 2Fast2Furious from 10.9 to 10.8 and FatalForce stayed
at 14.0. Strings took 190–410 ms at 10 ms. Retained the default given
the extra timer wakeups and absence of a clear game benefit.

## Decoder follow-up

A new series started with the IDAT and resource-read changes. Each column
below is the same native PNG counter in microseconds. Intermediate
experiments omitted Adler calculation while still requiring the four-byte
trailer. The final build retains miniz's zlib processing, including checksum
calculation and the existing policy of accepting an otherwise complete
image with a bad checksum. Counts matched across the builds.

| Image and incremental change | Tetris | Worms | KawaiKart | FatalForce | 2Fast2Furious |
|---|---:|---:|---:|---:|---:|
| fbd9e2dee9dd control | 2,699,854 | 1,473,554 | 135,008 | 50,870 | 34,040 |
| 6b833bb9c9b7 palette | 2,678,478 | 1,368,386 | 90,441 | 35,556 | 29,336 |
| c7152e338c21 skip Adler | 2,673,436 | 1,323,369 | 81,991 | 33,397 | 43,866 |
| e0abb6518d8d ARM | 1,869,812 | 987,930 | 75,142 | 29,268 | 26,224 |
| 37718a106151 reuse fixed tables | 295,616 | 117,167 | 79,569 | 30,041 | 26,615 |
| 895f1e8ef018 restore Adler, retained | 304,123 | 127,569 | 85,077 | 29,667 | 29,063 |
| 0fb217c47e0f alternate 9-bit lookup | 305,968 | 125,852 | 87,141 | 27,815 | 29,366 |
| 492ec0c07a91 alternate 8-bit lookup | 278,294 | 119,007 | 87,283 | 29,135 | 26,505 |
| 1260b8581d85 alternate reversed-byte table | 288,157 | 125,536 | 81,479 | 31,461 | 28,463 |
| Images | 56 | 7 | 17 | 30 | 9 |
| Pixels | 285,986 | 266,142 | 195,551 | 40,870 | 22,848 |

The palette version combines PLTE and tRNS once per pass and extracts
packed indices by bit position. It still reports transparency only for
entries used by the image. On Tetris, 313/1,400 startup samples remained
in tinfl, 16 in row conversion. The most frequent tinfl PCs were in
Huffman code reversal and table filling. The ARM build added 1,920 bytes
to the Thumb image in this pair. In Tetris and Worms most time was spent
rebuilding identical fixed DEFLATE tables within a single stream. The local
miniz change retains those tables across fixed and stored blocks. Starting
a new stream resets the state and any dynamic block replaces the tables.
There is no shared cache. The host suite exercises all truncated prefixes
of a stream with all three block types and checks the streaming decoder
in Pictures as well.

Of the later experiments, reducing the lookup table width saved setup
work and memory but changed the lookup and tree balance for every PNG in
Pictures. KawaiKart consistently took longer in these runs and the small
gains elsewhere remain uncertain. The reversed-byte table also had mixed
results. Kept the default ten-bit lookup and the upstream code reversal.
Skipping the checksum only saved about 9–10 ms in the final Tetris and
Worms comparisons and needed duplicate zlib validation.

## Packed draws and lines

A temporary VM run with `PrintCompilation` enabled associated active
samples with the addresses of compiled methods. In 2Fast2Furious 83 of
2,000 samples fell in the short-array overload of Nokia drawPixels and
60 in toArgb. In Tetris 905 samples fell in the suite's sound thread.
The latter is game code. FatalForce showed 72 samples in Font.draw and
15 in Font.drawString before the separate native text optimization.

A matched pair based on `844baf05` included the new image and font code
in both builds. The second build added opaque solid line fills and direct
Nokia draws. A test MIDlet used a 64×64 image. Each round drew 1,500
horizontal and 1,500 vertical lines with clipping, then 240 packed 30×25
draws using five formats, transparency on and off, both stride directions,
flips and rotations. Times include first-use compilation.

| Image | Lines, three rounds (ms) | Packed draws, three rounds (ms) | Total (ms) |
|---|---:|---:|---:|
| abada51bf7cd | 210, 140, 60 | 510, 210, 220 | 1,350 |
| 8885c533076d | 140, 70, 80 | 140, 30, 30 | 490 |

Both runs produced cumulative pixel hashes 1518380561, -1900065758
and -1665404365. The C test compares all 65,536 input values per format.
The Java tests exercise the transform and clip against drawRegion, including
negative stride. The second image also passed bench.jar in 2,230 ms,
including 50 ms for PNG and 790 ms for frames (scene `3781214b`).

In 2Fast2Furious samples outside linked code fell from 296 to 163, line
drawing from 47 to 17. Native packed conversion took 9. Idle samples
rose from 980 to 1,173. Display rates of 10.1 and 10.0 frames/s are
effectively unchanged. The useful gain is less CPU time per game frame.

## StringBuffer and the VM

A temporary MIDlet repeated the stock benchmark's `strings(2000)` exactly
51 times. Each iteration builds a string from a constant, two decimal
integers and a separator, then reads it character by character. One call
was timed separately, then ten batches of five calls. All four runs
reported the same sum, 91741962.

| VM | Original (ms) | ARM append(String) (ms) |
|---|---:|---:|
| Default JIT | 4,450 | 1,180 |
| Interpreter only, /data/java/nojit | 46,740 | 18,030 |

Image SHA-256 prefixes `8885c533076d` and `a42a94219c71`. The JIT's
first call took 180 and 70 ms respectively. In separate complete bench.jar
runs the strings section took 200 and 110 ms, total 2,230 and 2,080 ms.
Both passed the scene hash and PNG checks. These are single paired trials
with 10 ms guest clock resolution.

The compilation trace showed the JIT compiling the benchmark loop,
StringBuffer constructors, append(int) and toString. In the measured
phase, 146 of 261 samples outside linked code mapped to the compiled
benchmark loop and 39 to String.getChars. The VM already has optimized
entries for Integer.toString and append(char). The synchronized
append(String) was falling back to the interpreter. Compiling general
methods with monitors has known correctness problems in this port.
The optional compiled-code optimizer is absent from this VM build and
changing its runtime flag would have no effect. The earlier tick sweep
did not justify changing the scheduling interval.

Patch 0018 adds a short ARM entry for append(String). It checks the same
lock bit as append(char) and runs without allocating, blocking or switching
Java threads. Null input, a held lock, more than 128 UTF-16 units, an
aliased backing array or insufficient capacity take the original Java
path. It handles substring offsets and copies UTF-16 units unchanged.
General JIT monitor handling, heap sizing and CSE settings are unchanged.

A temporary stress MIDlet checked a contended lock, reentrant owner,
empty and null inputs, substring offsets including a zero code unit and
a surrogate pair, growth, aliased snapshots, long strings and explicit
collections in 8,000 iterations. It passed on the original VM and on the
new VM with and without JIT. HelloCLDC now exercises contention, reentry,
null, empty input, growth and snapshot preservation across a collection.
A clean VM build produced byte-identical ARM interpreter, native table
and ROM objects to the tested candidate.

The string measurements isolate library work. 2Fast2Furious still
displayed about 10 frames/s after the VM change. No game-specific timing
loops were altered. Hardware measurements, including on Jazelle-capable
devices, remain outstanding.
