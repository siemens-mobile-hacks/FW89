# EL71 Java rendering and VM follow-up

## Controls

Start from 240f558d and build an EL71 debug image. These tests relink
the same archives, replacing only the named source or VM library.
Image and game identifiers are SHA-256 prefixes. All emulator runs use
memory timing. The launch script checks for `PMB887X_MEMORY_TIMING=1`
in QEMU's environment. Program counter samples come from R15 through
the emulator monitor at about 5 ms intervals. These are emulator results,
with guest times and no physical handset measurements.

## M3G spans

Use the stock test/java/m3g.jar. Sample the immediate scene from
`M3G: check pick-miss ok` to the immediate fps message, then the world
scene to the world fps message. Each scene runs for six guest seconds.
In a preliminary profile on the previous system archives, 636 immediate
and 463 world samples landed in triangle(), which included the span
loop. A temporary counter at the start of each row showed the immediate
scene using a modulated texture with bilinear filtering, fog and depth
testing, plus a blended untextured quad. The world scene used a
modulated texture with nearest filtering and depth testing as well as
untextured spans.

c49567ea handles the single modulated texture independently when the
destination only needs RGB, the fragment alpha cannot affect visibility,
shading is smooth, and both depth test and write are on. Each segment
starts with the same perspective endpoints and uses the same texture
sampling, multiplication and fog formulas. fa4c0e74 passes zero texture
units as a compile-time constant for untextured rows. It reuses the
general drawing code, letting the compiler remove unused coordinate
handling.

| Variant | Image | Immediate fps | World fps | Bytes |
| --- | --- | --- | --- | ---: |
| Merged baseline | `13d5a0200eb9` | 4.7, 4.7 | 6.4, 6.4 | 8552916 |
| Single modulated texture | `c69e4bb50270` | 7.2, 7.3 | 10.3, 10.2 | 8553972 |
| Also specialize untextured rows | `5b3f644fcb72` | 9.6, 9.6 | 10.9, 10.9 | 8554420 |

A separate trial selecting zero, one and general texture counts without
the modulated loop reached 6.5 and 8.5 fps and added 3,200 bytes. The
modulated loop with incremental color and depth variables reached 6.7
and 9.7 fps. Forcing it inline reached 6.9 and 9.4. Neither improved the
single-texture result.

All four scene hashes stayed at ccb7a4c1, 4ea6e31a, ebe8a792 and
6a1e617b. The host renderer and Java JNI tests passed. The added host
case draws the same opaque geometry with and without an alpha threshold
of one to exercise both paths, checking every color and depth value.
A separate temporary differential test ran 50,000 scanlines with varying
depth, textures, coordinates, blend, filter, fog and alpha settings.
All variants retained the same SHA-256 for the concatenated color and
depth buffers, `08137e2a0baf17568667b9834561679882939f1117a9bd00524d1f63002c9133`,
under address and undefined-behavior sanitizers.

## Color clear and arithmetic

The clear trial rendered to a 240 × 320 image with varying background
color. Two passes each timed 120 clears per case (full color, full depth,
both and clipped both at 7,3 with extent 129 × 159). On the original VM
the total fell from 3,600 ms to 2,960 ms, final pixel hash 321530783.
The inline version (`5621865966ce`) reached 9.9, 10.0 immediate and
10.9, 10.9 world fps including both span improvements. A helper kept
out of line reached 2,840 ms but dropped the scenes to 8.2, 8.1 and
10.5, 10.2 fps, so was discarded. The host clear test checks clipping,
padding, independent planes and the preserved alpha byte.

The standalone VM trial (`0f5ecb77fe23`) used the baseline renderer
(`13d5a0200eb9`). Patch 0021 selects the ARM compiler's single-precision
add/subtract routines. It reduced the image by 1,792 bytes. On the
same four-operation kernels as the
[arithmetic spike](2026-12-16-j2me-runtime.md#single-precision-arithmetic),
after 10,000 warmup iterations, each round comprised 200,000 iterations.

| Operation | Baseline ms | Patch ms | 25,225-pair Java reference hash |
| --- | --- | --- | --- |
| Add | 390, 380, 390 | 290, 280, 290 | -219093688 |
| Subtract | 380, 370, 380 | 290, 290, 290 | 1599399166 |

A second fixture checked both operations by Float.floatToIntBits
against the host JDK on 6,184 directed pairs. Cases included signed
zero, infinities, NaNs (canonicalized), subnormal boundaries, equal
and opposite values, adjacent floats and half-ulp ties. Both interpreted
and compiled runs passed, as did java_math (1,235 values and 83 strings).
The VM-only scene reached 6.0 immediate and 6.3 world fps. Combined with
the span and clear changes (`7d3446f10d48`) it reached 9.6 and 11.3 fps
with all scene hashes unchanged. Frame rates vary with code layout.

## AMF Xtreme Bowling and small MIDP arcs

In an instrumented lane replay of AMF Xtreme Bowling (`0f406e3c15c5`),
241 of 2,000 samples hit m3g_background, 188 gfx_arc and 100 sin.
The game drew thousands of 4 × 4 and 6 × 6 quarter circles and used
a full 240 × 320 image at exactly viewport size. On an even-sized
ellipse no pixel center is on either axis. For axis-aligned quarters
and halves, clipping against these axes removes the trigonometry.
The unchanged ellipse test still decides shape and outline.

Starting at `7d3446f10d48`, three rounds of 1,800 clipped quarter-circle
pairs fell from 1,290/1,260/1,250 ms to 180/40/30 ms (`2f4f9add56d9`).
The pixel hashes after each round matched (-1480099199, 857878933 and
1317676348). The sanitized ellipse test includes positive and negative
sweeps and clipped outlines against the original pixel-center reference.
All 435 MIDP checks passed.

To reach the lane, after 1,400 startup samples wait 10 s, press center
five times for 150 ms each, leaving 2 s after each key, then wait 8 s.
Inspect the lane and sample for 2,000 more polls. Three control windows
showed 11.6/11.6/11.5 displayed fps. With the arc change alone three
completed windows showed 14.2/14.1/14.2 fps. In the first arc trial,
before a timed lane window, the VM had a data abort during GC marking
(JVMOopDesc::klass, address 0x77f). The same firmware subsequently
completed repeated launches. The cause remains unresolved. Results
above count only completed lane runs.

## Unscaled backgrounds

For an exact-size in-bounds crop, copy the clipped rows while preserving
the destination alpha byte when required. In-place, scaled, wrapped and
out-of-bounds cases retain the general sampler. Sanitized host tests check
the two alpha modes, padding, clipping, fallback and source feedback.
An additional differential run compared 50,000 randomized backgrounds
with the original using both alpha modes and mixed crop, clip and repeat.

Each pass cleared a 240 × 320 target from an RGB image 60 times at
native size, 60 times with a 176 × 178 crop at (20,32) and viewport at
(5,17), then 60 times with a partly outside 58 × 52 crop scaled to
212 × 240. Two passes took 3,050 ms in the control and 2,330 ms in
`675fcec3c11c`, preserving final hash -251849712. Native size fell
from 730/720 to 480/470 ms. Clipped fell from 310/320 to 200/210 ms.
Scaled stayed at 480/490 and 490/480 ms. A simple scalar loop took
2,410 ms. Unrolling four pixels took 2,320 ms. Vector operations via
memcpy took 16,100 ms with calls to memcpy inside the loop and 3,030
with explicit word alignment. Both vector variants were discarded.

Tracking dirty GameCanvas bounds had little promise in the observed
cases. Marble Madness and AMF Xtreme Bowling submitted whole images
and the latter exposed the raw screen array. Retained aliases can write
outside any tracked clip. Likewise Image.px is public, so an opaque
blit cannot safely assume the top byte is already 255.

## Matrix operations

In a separate compiler trace during a bowling transition, the hottest
generated methods were Mat.fromQuat (489 samples), Mat.invert (469)
and Mat.mul (219). The inverse now walks signed minors while keeping
the original floating-point evaluation order. A saved input row suffices
when multiplying into the left operand, except when the right operand
is also the same array. A separate column loop to optimize right aliasing
took 2,880 ms and was discarded. Splitting quaternion rotation into
another method took 3,160 ms.

The probe had three rounds, each with 1,200 translated identity
orientations, 1,600 translated nontrivial orientations, 1,000 matrix
post-multiplies, 400 inversions and 240 object-to-camera transforms
through a four-node hierarchy. The totals sum guest timer deltas.
All rounds retained their Float.floatToIntBits hashes 1087349479,
446556049 and -1586710372.

| Variant | Image | Probe ms | Immediate fps | World fps |
| --- | --- | --- | --- | --- |
| Before matrices, arcs and background | `7d3446f10d48` | 5,290 / 5,500 | 9.6 / 9.6 | 11.3 / 11.5 |
| Matrices alone | `554f5150df51` | 2,470 / 2,320 | 9.8 / 9.7 | 12.9 / 13.2 |
| All three | `10e10c4fa044` | 2,130 | 10.3 | 12.7 |

The four scene hashes matched. Host tests cover an exact non-symmetric
inverse, aliased squaring and retaining singular inputs. A separate
JDK differential compared 100,000 sets of original and optimized
matrices, with signed zero, subnormal and non-finite values, random
bit patterns, singular inputs, quaternion conversion and every alias
combination of multiplication. No Float.floatToIntBits differences.

A combined lane replay displayed 162 frames in 11,276 ms (14.3 fps)
while Java submitted 241 writes. Displayed rate and application render
rate diverge once the display consumes fewer frames than submitted.

## Follow-up lane runs and interpolation

Four further control/quarter-arc pairs completed the lane sequence.
The controls showed 11.5, 11.6, 11.6 and 9.9 displayed fps. The arc
trial showed 14.2, 14.0, 14.2 and 14.3. None of these eight launches
reproduced the marking fault. A second combined run displayed 162
frames and submitted 243 writes in 11,381 ms.

R15 samples in the combined immediate scene put 199 in triangle and
308 in modulated_span. The world scene put 214 in triangle, 132 in
m3g_background and 102 in modulated_span. Triangle setup rebuilt
values for unused and constant channels on each row. Keep a list of
varying channels per triangle, resetting depth even if constant because
the depth offset modifies it. A second specialization passes a constant
texture count through the perspective subdivision code for the
single-modulate case. The last segment needs no endpoint division
when only one pixel remains.

| Experiment | Image | Immediate fps | World fps |
| --- | --- | --- | --- |
| Combined through matrices | `10e10c4fa044` | 10.3 | 12.7 |
| Active and constant channels | `29777ce94fa3` | 11.0 | 13.5 |
| Also specialize single modulated segments | `14cce03e5570` | 12.7 | 13.9 |
| Reuse scaled rows alone | `f1cc2300769e` | 10.2 | 12.9 |
| All three, including one-pixel shortcut | `83c0ede27945` | 11.9 | 14.2 |

An equivalent active-list probe got 11.0/13.8. Active-list only
gave 10.8/13.1, constant channels only 10.9/13.3. A short-segment
reciprocal table with exact remainder correction gave 11.4/13.9
with the active list. After specializing segments it gave 12.1/13.9,
below the simpler version. Keeping the segment specialization in a
separate function gave 12.4/14.1 and grew the image by 128 bytes.
These are single emulator trials and small differences may reflect
code placement. All scene hashes matched. The final image also passed
java_m3g and displayed 155 bowling frames with 256 Java writes over
11,327 ms.

For a scaled background, reuse the preceding row only when it samples
the same source row and the source is distinct. The world scene uses
an 8 × 8 repeating image with a 16 × 16 crop at 128 × 128. The separate
background probe fell from 2,330 to 2,000 ms. Scaled rows took 370/370
ms vs 490/480. Leaving the helper inline gave 2,040 ms and forcing it
inline gave 2,090 ms. The pixel hash stayed -251849712. The sanitized
random background comparison and the new destination-alpha test passed.

Besides the 50,000 scanline comparisons, a temporary C differential
test seeded with 0x5fee3b ran 50,000 randomized projected triangles
against the combined control. Cases include zero, one and two textures,
perspective, flat and varying colors, degenerate and clipped triangles,
fog, depth, alpha and blending. Address and undefined-behavior sanitizers
passed. Color and depth buffers on 36 × 23 targets retained SHA-256
`c82df75a0b24807b09c869e14bad97f84d60acb5e54e70b19b927b1f303da120`.

## NuttX rebuild discovery

Real Football 2007 (`bbdfa5013063`) at team selection put 348 of 2,000
samples in __udivmoddi4 and 182 in JVMScheduler::wake_up_timed_out_sleepers.
The incremental EL71 export underlying the controls in this note had
retained a scheduler object built with -Os before the Make.defs change
in 56ac4e33. Changing the flags refreshed the export but left the old
object in its build tree. The module's DW_AT_producer and a call to
__aeabi_ldivmod confirmed this. The above comparisons all reused the
same object, including the variants labelled as combined.

76481750 hashes Make.defs with NuttX configuration inputs. Building
the existing tree without forcing a clean rebuild selected a fresh tree
and the regenerated clock_systime_timespec object recorded -Os -O2.
Its ARM code uses UMULL at offsets 0x44 and 0x78, with no division call.

The fresh export passed its integrity check and a second call reused
it. To isolate timing, relink the same EL71 archives, replacing only
clock_systime_timespec.o in libsched.a. On the [clock probe](2026-12-16-j2me-runtime.md#clock-reads)
the old object (`9b6222b9ca8c`) took 320/300/300/290/300 ms and the
rebuilt object (`f349ae58d0b6`) took 190/200/190/200/190 ms. In team
selection __udivmoddi4 fell from 329 samples out of 2,000 to outside
the top 14. Both runs showed 8.3 fps on this paced menu.

## Skeletal animation

The game identified as Dragon_3D (`f9dd0ce7c25e`, Dragon & Dracula 3D)
reached the moving platforms and rings over a winter landscape. After
1,400 startup samples, wait five seconds and press center five times
at two-second intervals. All tests below used the same underlying
scheduler object as the earlier rendering comparisons. Check screenshots
because loading time and how far the character progresses can vary.
One compiler trace mapped 392 samples to Mat.fromQuat, 303 to
Mat.invert, 208 to Mat.mul and 126 to Transformable.composite. This was
after the Java matrix changes. A separate counter showed 204 bone ranges
per geometry call with only 22 distinct node/rest pairs. None of the
182 repeated pairs were adjacent. The deepest hierarchy had 11 nodes.

| Trial | Displayed frames | Window ms | Displayed fps |
| --- | --- | --- | --- |
| Through matrices | 15 / 16 | 11,278 / 11,314 | 1.3 / 1.4 |
| Through specialized perspective segments | 17 / 14 | 11,324 / 11,170 | 1.5 / 1.2 |
| Also share one inverse per mesh | 23 / 19 | 11,516 / 11,163 | 1.9 / 1.7 |
| Share inverse and cache ancestors | 36 / 36 | 11,767 / 11,195 | 3.0 / 3.2 |
| Only reuse repeated bindings | 39 | 11,399 | 3.4 |
| Reuse bindings and share inverse | 43 | 11,282 | 3.8 |
| Combine all three | 49 | 11,242 | 4.3 |
| Also share immutable rest data (`0c9fd55be7d7`) | 50 | 11,314 | 4.4 |

The bounded search happens on addTransform. A match requires the same
node and the same rest matrix (including zero signs). Ranges and weights
remain separate. The pose holds one local transform per ancestor depth,
only until this geometry call returns. Multiplication still goes from
the bone upwards. Custom subclasses can override getTransformTo, so
the optimized dispatch only applies to plain Group bones.

The new host check compares geometry to an overriding subclass across
several poses and a detached bone. It covers deeper-than-initial paths,
shared and distinct rest poses on the same node, duplicate(), singular
meshes and custom method dispatch. The four M3G scene hashes matched
at 11.9 immediate and 14.3 world fps. With the corrected scheduler object
and a longer lead-in (12 s wait, seven center presses and 5 s wait),
the unoptimized skinning build (`f349ae58d0b6`) displayed 17 frames
in 11,248 ms versus 49 in 11,342 ms (`60281ad3d1c2`), 1.5 to 4.3 fps.
Other games and menus do not necessarily have this bone distribution.

## Per-render M3G state

From this point the EL71 trials use the corrected scheduler object.
The control image was `60281ad3d1c2` with the skinning changes. A private
MIDlet lit a mesh with ambient and directional light. Its 256 triangles
were split across eight submeshes with different materials. The camera
had a 52-degree field of view and the mesh rotated by four degrees per
draw. The table gives phone milliseconds for three groups of ten world
renders into a 240 by 320 image. All trials had 13,142 nonblack pixels
and a rolling pixel hash of 1284352096 (multiply by 31 and add ARGB).

| Variant | Total ms |
| --- | ---: |
| Control | 2390 |
| Affine normal inverse only | 2390 |
| Reset only enabled fields | 2230 |
| Also share one clip rectangle | 2340 |
| Clear all integer fields with arraycopy | 2250 |
| Also use affine normal inverse | 2210 |
| Also reuse light packing and omit unused light arithmetic | 2100 |
| Full clear, reuse packed projection, normals and lights, omit unused light arithmetic | 2070 |

f1597361 uses the last combination (`048324901991`). The three groups took
770, 650 and 650 ms versus 870, 760 and 760. It preserves the complete
reset of the integer state. The camera projection lasts one render call.
The inverse transpose can be reused between submeshes sharing the same
modelview and packed lights between meshes sharing a scope. Each public
render path invalidates all three in prepareLights. A new JNI host check
compares grouped and independent renders at two projections, poses and
light colors with two scopes. No affine inverse shortcut was needed.

The winter scene in Dragon & Dracula 3D displayed 47 frames in 11,337 ms
with the control and 57 in 11,343 ms and 56 in 11,309 ms with the selected
variant. The stock M3G MIDlet gave 11.9/14.1 versus 11.8/14.3 immediate
and world fps with the same four hashes. The win depends on how many
meshes and submeshes are submitted per frame.

## Exact integer reciprocals and normal lengths

Independent C trials kept the pre-f1597361 MIDP library so that draw-state
changes would not mask the differences. The control had 83 samples in
`__udivmoddi4` and 44 in `norm14` among 2,000 samples in the winter scene.
The three-step reciprocal reduced division samples to 35. The square root
then reduced normalization from 52 to 16 samples in those two builds.

| EL71 image SHA-256 prefix | Variant | Immediate/world fps | Lit scene ms | Winter frames/ms |
| --- | --- | --- | ---: | --- |
| `60281ad3d1c2` | Control | 11.9 / 14.1 | 2390 | 47/11337 |
| `581652a57c3a` | Four reciprocal iterations | 12.9 / 14.4 | 2340 | 57/11515 |
| `9fb0cb10e164` | Separate 16-bit reciprocal in spans | 12.7 / 14.4 | 2400 | 47/11321 |
| `5db8d72f7bbf` | Three iterations, shared helper | 12.6 / 14.3 | 2420 | 48/11471 |
| `48890d94e94f` | Also correct an estimated normal length | 12.7 / 14.4 | 2330 | 53/11275 |

7b34e4a1 uses one helper with a scaled linear estimate. The different
reciprocal variants clustered around the same stock scene rates. The
moving winter view has larger variation. The implementation compares
the final product with the full numerator. A standalone host run checked
the defining quotient inequalities for every normalized divisor, all
1,073,741,824 values. The checked-in test covers all possible 16-bit
span divisors and probes both boundaries and the interior of each
normalized bin.

eac18198 uses the restricted range of squared normal lengths. The
initial estimate and four refinements depend only on the high bits
and the normalization shift. A standalone test covered every normalized
input bin for both shifts, checking the two endpoints against the exact
floor inequalities, including intermediate product bounds. The estimate
needed at most two unit corrections in either direction. The committed
tests also check exact squares and their neighbors. ASan and UBSan
passed, with identical hashes for 50,000 randomized triangles and 50,000
scanlines, the four stock frame hashes and the separate lit scene.
Narrower edge division, avoiding a modulo in winding calculation and
early rejection of narrow triangles did not yield consistent gains
across scenes. Those trials were dropped.

## Vector searches and scene traversal

Another working game, 3D Golden Warrior (`6d73c0fac775`), spent much of
its dungeon time in the interpreter. In a private profiling build, 42
sampled interpreted methods were the synchronized Vector.indexOf loop.
A separate counter showed repeated Object3D.find calls that visited 95,
118 and sometimes over 150 nodes each. The counters were removed for
timing.

8a54af51 keeps the synchronized public entry in the interpreter and
moves the unchanged loop to a private Java helper eligible for JIT
compilation. The caller holds the same monitor across every equals call.
The helper still reads the current element count and array after callbacks.
A custom MIDlet searched a vector of 128 distinct objects 2,400 times
per cell, first pass and warm pass, with memory timing on.

| EL71 image | Last element ms | Absent null ms | First element ms | Total ms |
| --- | --- | --- | --- | ---: |
| `60281ad3d1c2` | 450 / 400 | 270 / 270 | 10 / 10 | 1410 |
| `3d4df9363372` | 160 / 100 | 60 / 60 | 10 / 10 | 400 |

The same probe required a worker adding an element to block during
equals and finish after the search. Other callbacks threw an exception,
cleared the vector and waited on its monitor, or forced GC and performed
nested lookups. Negative starting indexes still threw. Both runs passed.
The two images were the same size.

A second MIDlet searched for the last of 128 groups with two cameras
each, three searches per pass. It also animated this tree ten times.
bd4f744f removes the temporary Vector from counting and filling direct
references. It still checks array capacity before writing, and keeps
public getReferences overrides in the path for both animate and find.
A JNI host check exercises a cyclic subclass reference and a short
destination. Values below are warm passes in phone milliseconds.

| Variant | Search ms | Animate ms |
| --- | ---: | ---: |
| Control | 350 | 50 |
| VM helper | 80 | 50 |
| Direct references and a Hashtable in find, without VM helper | 180 | 10 |
| Direct references and a private visited array, without VM helper | 70 | 10 |
| Direct references with VM helper and ordinary Vector | 80 | 10 |

The extra visited structures provided little over the VM fix. Keeping
the original Vector also preserves its comparison order and equals
dispatch for custom subclasses. The trials with direct references
included a binary loader experiment. The measured tree was constructed
in Java without the loader. All runs produced the same checksum.

## Large M3G binary graphs

The small loader benchmark had 128 interleaved material and appearance
pairs. With the faster Vector it gave similar load times either way, so
a second run used 768 pairs, three whole loads per pass. Each appearance
referred to its material and was itself an output root. Both EL71 images
had the synchronized search helper. The second also included the C math,
draw-state and direct-reference changes. This workload did no rendering.

| Image | Cold load ms | Warm load ms | Warm 80 animations ms |
| --- | ---: | ---: | ---: |
| `3d4df9363372` | 2330 | 1700 | 160 |
| `692172bf7e06` | 960 | 420 | 100 |

36f2341a marks references by file index as records are read. One final
pass collects unmarked objects in file order. Every parsed record
creates a fresh object, including external resources loaded through
their own Loader. The previous vectors searched a growing list of
references and then a growing list of roots for each record. Tracks
are allocated only if present, after checking the remaining record
length. The host fixture shares one material across 40 appearances
in another section. It checks identity, order, null, bad indexes,
wrong types and a truncated track list. The benchmark checksum stayed
526932.

## Golden Warrior after the first search optimization

A new compilation trace after the VM, reference enumeration and flat
shading changes mapped 445 of 2,000 gameplay samples to
`Vector.indexOfLocked` and 80 to `Object.equals`. The faster scan still
searched every object already visited. In the large-file harness's
separate three searches through a 385-node tree, a small open-addressed
set brought cold/warm time from 160/80 to 70/10 ms. Identity hashing
gave 90/10 but visited distinct objects that an application subclass
considered equal. b5af6fca uses the ordinary hashCode/equals contract.
It keeps the table local to one search so a getReferences callback can
perform a nested search. The host test includes 64 deliberately colliding
keys, cycles and equal objects.

The dungeon sequence in 3D Golden Warrior used 1,400 startup samples,
a 60-second wait, five center presses, two 5 presses and two more
center presses. Keys were held for 150 ms with two seconds between
commands. After another 12 seconds the script held Up for 3.2 seconds,
then waited until 13 seconds after key-down before resetting gfx-stats.
There was no input during the sample. All included before and after pairs
showed the same dungeon and door. The exact character position varied
slightly. These are uninstrumented game builds.

| Image prefix | Java and M3G changes beyond the skinning control | Frames | Window ms | Frames/s |
| --- | --- | ---: | ---: | ---: |
| `60281ad3d1c2` | Skinning control | 6 | 11380 | 0.53 |
| `3d4df9363372` | VM helper | 9 | 11263 | 0.80 |
| `74fa2fe30d2b` | Also packed state, corrected arithmetic, flat shading, direct references and indexed loading | 16 | 11523 | 1.39 |
| `14bacc7337bb` | Also search-local visited set | 24 | 11437 | 2.10 |

In a separate moving capture, holding Up during sampling instead, the
pre-helper control displayed 6 frames in 11,438 ms and the helper alone
displayed 9 in 11,530 ms. A longer approach sometimes triggered the
tutorial scroll and two trials stopped on a loading bar without a logged
fault. Those samples were excluded. Golf Pro 3D also stopped at menus in
both captures, so those results were excluded.

## Flat shading and texture sampling

A temporary sample of the span state in Golden Warrior showed flat
shading, one repeating nearest-filtered modulated texture, depth test
and write, no fog and no alpha test in 55 of 60 samples. The smooth
shading condition had kept that combination in the general loop.
aa40f4e3 uses the provoking vertex's colour and zero colour gradients,
including on clipped triangles. In a separate texture probe, flat
shading went from 1,210 to 250 ms and the full suite went from 7,370
to 6,490 ms (`5db8d72f7bbf` and `a0251dba4647`). The second build
included experimental scene traversal and loading code. This probe
uses neither.

The private probe rendered a quad to a 240 by 320 mutable image. A
64 by 64 RGBA texture repeats over the quad with alternating transparent
and opaque eight-pixel bands. The camera has a 55-degree field of view.
The quad is rotated 15 degrees about Y and translated to Z = -4.
Perspective correction is enabled. Each timed mode calls render five
times on a cleared target. Readback and hashing happen after the timer.
The first row includes startup cost. Times below are guest milliseconds.
All three builds use the same Java classes. Each column gives two runs.

| Mode | 46e30d25 control | Inline bilinear trial | 111da9ad |
| --- | ---: | ---: | ---: |
| Modulate | 530 / 510 | 500 / 510 | 480 / 450 |
| Replace | 1180 / 1190 | 230 / 230 | 200 / 250 |
| Alpha threshold 0.5 | 1180 / 1180 | 530 / 520 | 530 / 530 |
| Alpha blend | 1350 / 1350 | 810 / 810 | 800 / 810 |
| Flat modulate | 250 / 240 | 220 / 220 | 190 / 200 |
| Flat alpha blend | 1310 / 1310 | 810 / 810 | 810 / 810 |
| Bilinear modulate | 420 / 420 | 410 / 410 | 400 / 400 |
| Total | 6220 / 6200 | 3510 / 3510 | 3410 / 3450 |

| Image prefix | Stock immediate fps | Stock world fps |
| --- | ---: | ---: |
| `25cb13d1cea9` control | 13.0 / 12.7 | 14.6 / 14.4 |
| `6b066e52d80a` initial trial | 12.9 / 12.8 | 16.1 / 17.3 |
| `c16c4971e4df` final | 13.1 | 16.2 |

The final build factors the nearest/repeat condition into a shared
helper, changing ARM branch placement. It adds 4,032 bytes over the
control. Small differences between the initial and final trials are
within the scope of run and code layout variation. Immediate fps is
essentially unchanged. All four stock hashes matched (`ccb7a4c1`,
`4ea6e31a`, `ebe8a792`, `6a1e617b`). The seven texture hash lines had
the same SHA-256 prefix `0ea7b262a1fd` throughout.

111da9ad gives the compiler a constant number of active texture units
inside each span loop. For a single texture with nearest filtering,
repeat wrapping, depth test and write, no fog and no dependence on
fragment alpha, the code handles constant tint or replacement separately.
Transparent and opaque alpha blends skip colour arithmetic while still
honouring depth and write masks. Packed unsigned bilinear interpolation
uses two fewer multiplications per pair of pixels. All 16,777,216 input
byte and weight combinations matched the old interpolation in a host
probe. Host regression checks compare colour and depth in eight modes
and cover transparent and opaque blending. Two temporary sanitizer
harnesses matched earlier output across 50,000 randomized spans and
50,000 triangles.

Reusing a reciprocal across a row slowed the probe from 6,180 to
6,450 ms. Splitting only the one- and two-unit paths took 4,160 ms
but immediate rendering fell to 10.4 fps. Further variants selecting a
span type once per row or separating the most common inner loop reached
17.4 to 17.6 world fps but 10.5 to 11.2 immediate fps. Keeping bilinear
sampling out of line throughout took only 2,970 ms in the texture probe
but reached 11.0 immediate fps. Inlining it only in the modulated loop
kept the stock bilinear scene near its control rate.

The standard EL71 java_m3g acceptance run also passed all checks and
four hashes in both JIT (12.9 immediate, 15.8 world fps) and interpreter
mode (10.9 immediate, 9.1 world fps), with memory timing verified in
both QEMU processes.

Dragon & Dracula 3D reached the winter level using the longer lead-in
above. The control displayed 50 frames in 11,398 ms and 55 in 12,872 ms
(4.39 and 4.27 fps). The initial trial displayed 59 in 12,003 ms
(4.92 fps) and the final image displayed 63 in 11,569 ms (5.45 fps).
The camera moves, so the exact view differed between captures.

At the Golden Warrior door the control displayed 26 frames in 12,304 ms
(2.11 fps) and the initial trial displayed 25 in 11,225 ms (2.23 fps).
The final image stopped on the loading bar in the first run, with
1,903 of 2,000 samples in hal_clock_wait and no logged fault. The cause
remains unknown. Two further paired runs with the same inputs on
these unchanged binaries each reached the dungeon door. Intermediate
screenshots showed the title menu and level transition on both builds.

| Image prefix | Frames / window ms | Frames/s |
| --- | --- | --- |
| `25cb13d1cea9` control | 24 / 11317 and 24 / 11483 | 2.12 and 2.09 |
| `c16c4971e4df` final | 25 / 11327 and 26 / 11509 | 2.21 and 2.26 |

The two extra pairs show a small difference in this view. They do
not establish that the loading issue is fixed.

## Removing unused ARM multiplies

The two Golden Warrior retries above had 154 and 153 samples out of
2,000 in tinted_span. The object dump for `c16c4971e4df` showed three
colour multiplies at offsets 0x98, 0xac and 0xcc before the first
test for replacement at 0xec. ARM GCC emitted the arithmetic even when
only the unmodified texel was needed. 3eeb898f chooses a constant
boolean once per perspective segment and inlines the same pixel loop
for both cases. The untinted loop has no multiply instructions.

Three runs used images `443a1aaa58ab` and `6fe40a1b9b27`. The ARM object
disassembly and image bytes after the 132-byte header matched. The
new image grew by 128 bytes relative to `c16c4971e4df`. The third
run paired that control with the second split-loop image. Median
total time fell from 3,420 to 3,050 ms (10.8%).

| Mode | Before, ms | Split loop, ms |
| --- | ---: | ---: |
| Modulate | 480 / 450 / 470 | 430 / 380 / 410 |
| Replace | 200 / 250 / 210 | 170 / 170 / 190 |
| Alpha threshold 0.5 | 530 / 530 / 530 | 490 / 490 / 480 |
| Alpha blend | 800 / 810 / 800 | 720 / 730 / 710 |
| Flat modulate | 190 / 200 / 200 | 150 / 160 / 150 |
| Flat alpha blend | 810 / 810 / 810 | 720 / 720 / 720 |
| Bilinear modulate | 400 / 400 / 400 | 390 / 390 / 390 |
| Total | 3410 / 3450 / 3420 | 3070 / 3040 / 3050 |

Only nearest-filtered replacement and constant tint cases select
the new loop when the output does not depend on fragment alpha. Other timings can vary with code placement. Stock
immediate rendering held at 13.1 / 13.2 fps and world rendering reached
17.6 fps in both runs. All seven texture hashes and all four stock
hashes matched. The same randomized sanitizer probes matched on both
colour and depth. Host M3G and all 435 MIDP checks passed.

Golden Warrior reached the same door and displayed 25 frames in
11,133 ms (2.25 fps). Only 94 of 2,000 samples hit tinted_span.
The lower sampling count did not produce a clear gain in displayed
frame rate on this scene.

The interpreter-only acceptance test also matched all stock hashes
at 11.0 immediate and 9.3 world fps. Dragon & Dracula 3D displayed
51 frames in 11,119 ms (4.59 fps) in the winter level. Its camera
position was closer to the earlier 4.39 fps control than to the 5.45
fps capture. No consistent gain in either game's displayed frame rate
can be attributed to this last change.
