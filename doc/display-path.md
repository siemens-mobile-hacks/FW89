# Display path: from pixels to the panel

How a picture gets from an app to the panel on the SGOLD2 phones, which shortcuts past LVGL exist,
how to measure each stage, and what was measured. The hardware facts (bus, DMA, bit map, colour
matrix) are in [hw/display.md](hw/display.md).

## The normal path

LVGL draws the changed areas into its draw buffer as RGB565, and `display_flush_async()` sends each
area by DMA through the display interface (DIF). A full-screen picture is copied by the CPU at least
twice: into the app's image and into the draw buffer.

## Shortcuts past LVGL

| Path | What it does | When it runs |
|---|---|---|
| ARGB frame | A MIDlet's ARGB8888 rows go to the panel; the DIF's bit map makes RGB565 of them (fact 51) | always, for an uncovered MIDlet ([java-display.md](java-display.md)) |
| Video as VUY | The engine's picture goes out as words `0x00YYUUVV`; the DIF's colour matrix makes RGB565 of them (facts 52, 53, 67) | on by default on the EL71 and E71, debug and release; off on the S75, S68 and C81 |
| Video as RGB565 | An uncovered RGB565 picture goes straight out | full-range pictures where VUY is on; Compact view on the S75 |
| *direct* | Any uncovered, unscaled RGB565 image goes straight out | debug switch, off |
| *area* | An RGB565 image redraws only its changed rectangle | debug switch, off |
| *dma2d* | LVGL's opaque image copies and fills by the DMA controller | debug switch, off |

**The cover check** (`direct_fails`, `ui/widgets/panel.c`) allows a shortcut only if the picture's
rectangle is drawn unscaled, isn't clipped by a parent and has nothing above it: no sibling, no
layer. The picture's screen must be the one in front, with no overlay or menu open and no animation
running. Anything LVGL drew over the picture without the check seeing it would be overwritten. The
console prints each change once: `gfx-java:`, `gfx-direct:`, `gfx-yuv:` or `gfx-rgb:` with `on`,
`direct` or the reason (`not in front`, `layer`, `animation`, `covered`, `covered by a layer`,
`clipped`, `flush`, …).

A shortcut runs on the UI thread, which waits for the transfer (about 15 ms for a full screen in the
emulator), so two threads never use the DIF at once.

**Video pictures** (`fw89_video_frame_direct`): the engine lends its ready picture to the transfer
and waits instead of overwriting it. When the direct path isn't possible the app calls
`fw89_video_frame`, which always gives RGB565, converting a VUY picture on the CPU. After a direct
picture the next `fw89_video_frame` copies it even if nothing new came, so the app never holds an
older picture than the panel.

**Text over a picture** (`fw89_video_over`): the engine blends a mask of grays into the lent VUY
picture before the transfer and puts the covered pixels back after it. The video player's technical
overlay goes this way while playing. Through LVGL each picture would need an RGB565 conversion, a
copy and a redraw, more than 60 ms for a full screen on the EL71.

**VUY words.** The matrix holds BT.601 video levels only, so full-range pictures stay RGB565. The
panel stays in 16-bit mode, so no panel command changes and a pixel costs the bus the same as
RGB565. The end of every transfer clears the matrix (`CSREG.GRACMD`) and restores the identity map;
if an error path left it on, everything drawn afterwards would be tinted. The matrix rounds down
where the CPU's tables round to nearest: over every video-level Y, U and V 81.9 % give the same
RGB565, and the rest differ by one step.

**Memory-to-memory DMA** (`hal/dma`, `platform/blit`) cleans the source's and the destination's
cache lines before a transfer, invalidates the destination's whole lines after it and rewrites
partial first and last lines by the CPU. A mistake there shows as broken pixels.

## Measuring

Debug images count each stage's time and pixels (`platform/include/platform/gfxstats.h`):

- `fw89 gfx-stats reset`, then `fw89 gfx-stats`: one line per stage since the reset: refresh,
  render, waits, DIF time, image copies, `video_conv` (scaling and conversion), `video_copy`,
  `direct`, `java_direct` and so on.
- `fw89 gfx-proto [dma2d|direct|area|yuv|javalvgl on|off]` shows or sets the switches until the next
  start. `javalvgl` sends MIDlets through LVGL, to compare. A build with `FW89_GFX_PROTO=<mask>` in
  its environment starts with those switches (1 dma2d, 2 direct, 4 area, 8 yuv, 16 javalvgl).
- `fw89 gfx-argb [rgb]` pauses the UI and sends one full-screen picture five times each way; `fw89
  ui-resume` ends it. It should show a hue sweep from red to magenta, darker downwards, under a
  white 8-pixel grid.
- `test/emu/gfx_stats.py` runs the scenarios in the emulator. HAL suites `dif` (cases "argb", "vuy")
  and `dma` check the transfers; `ctest video.vuy` checks the colours.

## Measurements

**Emulator**, one video picture of a 15 fps clip, CPU time in ms (conversion, copy and LVGL):

| View | Through LVGL | *direct* | *direct* and VUY |
|---|---:|---:|---:|
| EL71, 240 × 180 | 15.7 | 10.0 | 3.5 |
| EL71, 240 × 320 | 24.9 | 18.8 | 5.6 |
| S75, 132 × 99 | 6.9 | 4.1 | 1.0 |
| S75, 132 × 176 | 8.8 | 6.0 | 1.7 |

The emulator is optimistic here: memory-to-memory DMA takes no time in it and 4-byte pixels cost no
more to read than 2-byte ones (fact 57).

**EL71 handset** (RAM boot, 208 MHz, full screen, ms):

| Measurement | Time |
|---|---:|
| ARGB8888 to RGB565 by the CPU | 14.8 |
| RGB565 sent by DMA | 15.4 to 18.7 |
| ARGB8888 sent by DMA | 33 to 37 |
| Java frame, JBenchmark: conversion; copy | 17.6; 6.1 |
| Video, VUY off: scaling and conversion, mean; maximum | 144.8; 175.2 |
| Video, VUY off: copy, mean | 10.8 |
| Video sent straight to the panel, mean; maximum | 28.3; 39.6 |

The ARGB transfer takes about twice the RGB565 one, probably because of the DMA's 4-byte reads from
SDRAM (an inference). It still frees the CPU's conversion time. The bit map's and the matrix's
colours were seen to be right on the owner's EL71. The video rows come from different time windows,
so they don't give a speed-up.

## Not checked on hardware

- **VUY on the S75.** Turn it on with `fw89 gfx-proto yuv on` or the player's **Direct LCD (test)**.
  The colours and the picture's place must stay the same in the view and in full screen, with no
  stale rows while the time or overlay comes and goes, and the menus must have no tint afterwards.
- ***direct* and *area*:** watch for stale pixels while a toast, a menu or the overlay passes over a
  running game or video.
- ***dma2d*:** compare `img_dma` with `img_copy` per pixel. It is slower than the CPU copy in the
  emulator, so it stays off unless a phone shows otherwise.
