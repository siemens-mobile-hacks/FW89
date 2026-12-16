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
