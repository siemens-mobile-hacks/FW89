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
