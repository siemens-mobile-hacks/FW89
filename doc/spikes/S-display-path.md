# S-display-path: partial updates, the DMAC and colour conversion on the DIF

*2026-12-12, for the owner's advice of the same day: (1) partial update, (2) the DMAC, (3) no
colour conversion on the CPU (the DIF converts), (4) large copies on the DMAC.
See the [EL71 hardware decision](#el71-hardware-2026-12-13) for the updated YUV default. Branch `worktree-agent-a0311a7c4c93d32c5`.*

**Short answer.** The biggest gain the emulator shows is not a DMA blit but skipping LVGL for a
full-screen picture nobody covers (prototype *direct*): Java and video frames then cost the CPU
only the conversion and a wait on the DIF's DMA. The DIF can convert ARGB8888 (Java) to RGB565
with its bit map, verified in the emulator, and the stock EL71 converts YUV with the DIF's
colour matrix: both are real options for removing the CPU conversion. DMA blits inside LVGL
(*dma2d*) are slower in the emulator and need hardware timings before anything is decided.

## How it was measured

- **`fw89 gfx-stats`** (debug builds, `platform/gfxstats.h`, `os/nuttx/adapters/gfxstats.c`):
  STM-timed counters (n, total, average, max, pixels, load in ‰ of the window) for each stage:
  `refresh` (LVGL's REFR_START to REFR_READY), `render` (that minus waits for the DIF), `flush_wait`,
  `dif` (one DMA flush, start to interrupt), `img_copy`/`img_dma` (LVGL's opaque RGB565 image
  blends, by CPU or DMA), `fill_dma`, `java_conv` (javad's ARGB→RGB565), `java_copy` (javad's frame
  into the app's surface), `video_conv` (YUV→RGB565 and scaling), `video_copy` (the engine's
  picture into the player's box), `direct` (prototype *direct*'s synchronous flush). It works the
  same on the owner's phones.
- **`test/emu/gfx_stats.py --board el71|s75`**: one fresh boot per prototype setting, then idle
  (6 s), the main menu (8 × DOWN), `ui-bench` (the full-screen list), Java (`test/java/game.jar`,
  a GameCanvas redrawing the whole screen every 50 ms) and video (a 240 × 180 15 frames/s H.264
  clip, at the view's size and full screen), each with `gfx-stats reset` before and `gfx-stats`
  after; `fw89 gfx-argb` and screenshots first. Results in `build/check/gfx-stats-<board>/stats.txt`.
- **Emulator limits** (`doc/hw/display.md` facts 8, 57): no icount, so the STM follows the
  host's clock (nothing else heavy ran during the measurements); the CPU's memory accesses cost
  nothing unless `PMB887X_MEMORY_TIMING=1` (not used here), so `memcpy`, `img_copy` and the
  conversions are too cheap compared with the phone; the DIF's bus time is modelled per byte;
  memory-to-memory DMA takes no time at all
  ([../emu-gaps/2026-12-12-dmac-mem2mem-zero-time.md](../emu-gaps/2026-12-12-dmac-mem2mem-zero-time.md)).
  Only hardware gives: the real CPU cost of copies and conversions, DMA's real rate and its
  contention with the CPU and the DIF's channel, and the DIF's real bus time.

## Measurements (emulator, 2026-12-12)

Per picture (a MIDlet flush or a video frame) unless said otherwise. *Pictures/s*: Java flushes
or video frames shown in the window. *LVGL render*: LVGL's CPU time per refresh (its waits for
the DIF taken out). *DIF wait*: LVGL waiting for its last flush. *direct*: the direct path's
flush, the CPU asleep. *conv*, *copy*: javad's or the engine's. *DMA blits*: dma2d's DMA calls
including their set-up and wake-up. *CPU ‰*: the share of the window spent in render, conversion
and copies (waits not counted). Settings: `off` is today's code; each prototype alone, then
together. Idle: no frame was drawn in 6 s on either phone (the clock changes once a minute; one
such minute tick on the S75 rendered for 24 ms).

**EL71 (240 × 320)**

| Scenario | Setting | Pictures/s | LVGL render ms | DIF wait ms | direct ms | conv ms | copy ms | DMA blits ms | CPU ‰ |
|---|---|---|---|---|---|---|---|---|---|
| menu (per frame) | off | 0.9 | 32.6 | 0.4 | | | | | 30 |
| | dma2d | 0.9 | 33.9 | 0.4 | | | | 1.34 | 31 |
| list (`ui-bench`, per frame) | off | 18.7 | 26.9 | 0.7 | | | | | 502 |
| | dma2d | 18.7 | 27.5 | 0.7 | | | | 1.03 | 514 |
| Java (game.jar) | off | 14.4 | 6.1 | 8.1 | | 4.9 | 0.72 | | 168 |
| | dma2d | 14.2 | 6.9 | 7.4 | | 4.9 | 0.72 | 2.17 | 177 |
| | area | 14.2 | 6.1 | 8.1 | | 4.9 | 0.73 | | 167 |
| | direct | 16.2 | – | – | 15.0 | 4.9 | 0.71 | | 89 |
| | direct+area | 16.2 | – | – | 15.0 | 4.9 | 0.72 | | 90 |
| video, view (240 × 180 picture) | off | 15.0 | 5.4 | 6.9 | | 9.2 | 0.40 | | 224 |
| | dma2d | 15.0 | 6.0 | 6.4 | | 9.2 | 0.40 | 1.59 | 233 |
| | area | 15.0 | 3.8 | 4.6 | | 9.2 | 0.42 | | 201 |
| | direct | 15.0 | – | – | 11.5 | 9.2 | 0.40 | | 144 |
| | direct+area | 15.0 | – | – | 8.4 | 9.2 | 0.40 | | 143 |
| video, full screen | off | 15.0 | 6.1 | 8.1 | | 18.2 | 0.70 | | 375 |
| | dma2d | 15.0 | 7.0 | 7.4 | | 18.2 | 0.70 | 2.12 | 387 |
| | direct(+area) | 14.9 | – | – | 14.9 | 18.2 | 0.70 | | 280 |

**S75 (132 × 176, the shared sgold2-132x176 image)**

| Scenario | Setting | Pictures/s | LVGL render ms | DIF wait ms | direct ms | conv ms | copy ms | DMA blits ms | CPU ‰ |
|---|---|---|---|---|---|---|---|---|---|
| menu (per frame) | off | 1.0 | 25.0 | 3.6 | | | | | 26 |
| | dma2d | 0.9 | 23.4 | 3.8 | | | | 0.32 | 21 |
| list (`ui-bench`, per frame) | off | 21.4 | 18.3 | 2.5 | | | | | 392 |
| | dma2d | 21.6 | 18.6 | 2.3 | | | | 0.37 | 401 |
| Java (game.jar) | off | 16.6 | 2.8 | 9.5 | | 1.6 | 0.25 | | 71 |
| | dma2d | 16.6 | 3.1 | 9.3 | | 1.6 | 0.25 | 0.60 | 74 |
| | area | 16.6 | 2.8 | 9.4 | | 1.6 | 0.25 | | 69 |
| | direct(+area) | 16.6 | – | – | 15.3 | 1.5 | 0.25 | | 28 |
| video, view | off | 15.1 | 2.2 | 6.3 | | 3.3 | 0.14 | | 84 |
| | area | 15.0 | 2.1 | 6.4 | | 3.4 | 0.14 | | 83 |
| | direct | 15.0 | – | – | 11.1 | 3.3 | 0.14 | | 52 |
| | direct+area | 15.0 | – | – | 8.6 | 3.3 | 0.14 | | 52 |
| video, full screen | off | 15.0 | 2.8 | 9.4 | | 5.7 | 0.25 | | 131 |
| | direct(+area) | 15.0 | – | – | 15.3 | 5.7 | 0.25 | | 89 |

**`fw89 gfx-argb`** (full screen, 5 runs): EL71 RGB565 by DMA 14.94 ms, ARGB through the bit map
15.08 ms (+1 %, the DMA reading twice the bytes), CPU conversion saved; S75 15.26 and 15.30 ms.
Screenshots of the CPU's and the DIF's picture are equal on both. (The command's own CPU loop,
11.2 ms on the EL71, is not javad's; javad's conversion is the `java_conv` above, 4.9 ms.)

Raw lines: `build/check/gfx-stats-<board>/stats.txt` after a run of `test/emu/gfx_stats.py`.

**Reading them.** The DIF's 15 ms for a full EL71 screen (fact 8) bounds everything full-screen
at about 66 pictures/s and is not CPU time. Today LVGL adds 6 ms of CPU per Java or full-screen
video picture on the EL71 (background fill and the image copied area by area), about the same
as javad's conversion. With *direct* that CPU time goes: Java's CPU share halves (168 → 89 ‰
EL71, 71 → 28 ‰ S75) and the MIDlet gets 12 % more pictures out (14.4 → 16.2/s; the game is
paced by its 50 ms sleep plus its own drawing). The video engine's conversion and scaling is now
the largest cost (18 ms a full-screen EL71 frame, 27 % of the CPU at 15 frames/s).

## 1. Partial update

**What exists.** LVGL renders in partial mode into two SRAM buffers of 40 rows (EL71; 44 on
132 × 176) and flushes each by DMA while the next renders; only invalidated areas are drawn.
Java and video, though, invalidate their whole image every frame, and LVGL redraws it from the
app's pixels: per frame LVGL fills the background and blends the image area by area, then the DIF
takes it.

**Prototypes.**
- *area* (`fw89_el_refresh_area`, `fw89_java_frame_area`, SDK 0.34): javad keeps the rectangle a
  MIDlet's flushes changed since the last read and copies only that; the player passes the
  picture's rectangle when no time and no overlay were or are drawn. With the switch off both
  calls behave as before.
- *direct* (`ui/widgets/panel.c`): when the image is on the front screen, unscaled, wholly on
  the screen, and nothing is drawn after it over its rows (no popup, layer, toast, overlay or
  other element; no animation running), its rows go from the app's pixels to the panel at once
  (`ui_port_direct`: waits for LVGL's last flush, then `display_flush`); otherwise LVGL draws it
  as before. The panel facts stay right because the same `display_flush` window code is used
  (EL71's mirrored x, fact 20; the S75 behind the W2182 in bypass). The console says
  `gfx-direct: on` or why not (`covered`, `layer`, `not in front`, `scaled`, …) at each change.

**Before → after (emulator).** *direct*: Java CPU 168 → 89 ‰ (EL71), 71 → 28 ‰ (S75); video
in view 224 → 144 ‰ and 84 → 52 ‰; full screen 375 → 280 ‰ and 131 → 89 ‰. *area* alone helps
only video in view (render 5.4 → 3.8 ms, DIF 6.9 → 4.6 ms on the EL71: the picture's rows instead
of the box), and with *direct* it cuts the flush from 11.5 to 8.4 ms; the test game redraws its
whole screen, so Java gains nothing from *area*, but MIDlets that repaint a part would. The
menus and lists are already partial: nothing changes there. Caveat: the emulator's memory is
free for the CPU, so LVGL's copies cost more on the phone and *direct* saves more there.

## 2. The DMAC

**What exists.** The DIF already gets every pixel by PL080 DMA, channel 1, in packets
(facts 10–11), with LVGL rendering the next 40 rows meanwhile.

**Facts** (doc/hw/display.md facts 54–57): memory-to-memory with one LLI per row does 2D copies
and fills; channels 2–7 are free on all boards; bursts 1–256, 8/16/32-bit, unaligned addresses
work on hardware (bsp `dmac` unit); AHB2 exists; source and destination must be cleaned and the
destination invalidated (partial lines handled by the CPU). The emulator models it all but at
zero time.

**Prototype *dma2d*.** `hal/dma` (channel 2, `hal_dma_copy2d`/`hal_dma_fill2d`, HAL suite
`dma`), `platform/blit` (locking, cache maintenance), and LVGL's blend hooks
(`ui/port/blend.c`, `LV_DRAW_SW_ASM_CUSTOM`): opaque RGB565 image copies and colour fills of at
least 2048 pixels go to the DMA, the caller sleeping on the interrupt.

**Before → after (emulator).** Slower even with DMA free: each DMA blit costs about 140 µs
(cache clean and invalidate of the rows, the LLI table, the sleep and the wake-up) where the
CPU's copy of the same 40-row area takes 120 µs; Java render 6.1 → 6.9 ms, the list 26.9 →
27.5 ms on the EL71. The emulator's copies cost the CPU nothing extra, so on the phone the CPU's
copy is slower and the DMA's real rate is unknown: the comparison needs hardware numbers
(`img_copy` against `img_dma` per pixel, below). LVGL's frames are dominated by drawing text,
icons, rounded and masked shapes (menu 33 ms, list 27 ms a frame on the EL71), which are not
plain copies or fills and stay on the CPU either way.

## 3. Colour conversion on the DIF

**Facts** (doc/hw/display.md facts 50–53):
- The bit map is a full 32 × 32 crossbar, so **ARGB8888 → RGB565 can be done by the DIF**:
  BSCONF 2x8 and the map of fact 51. Verified in the emulator: the HAL suite `dif` reads the
  JBT6K71's GRAM back and gets the CPU's conversion exactly, and `fw89 gfx-argb` gives the same
  screenshot both ways. The DMA reads 4 bytes a pixel instead of 2; the DIF's bus time is the
  same.
- The stock firmware does not use the bit map for ARGB, but **the stock EL71 converts YUV on the
  DIF**: its colour matrix (BT.601 video levels) with a VUY word per pixel (fact 53, A060AEC4).
  So the assumption that YUV→RGB needs arithmetic the DIF can't do was wrong; the CPU still has
  to pack one 32-bit VUY word per pixel (from planar YUV 4:2:0, after scaling).

**Prototype *argb*, as far as it went.** `hal_dif_write_argb_async()` and
`display_flush_argb()` send an ARGB8888 buffer through the converting map; `fw89 gfx-argb`
measures it: 15.08 ms against 14.94 ms for RGB565 on the EL71, so the 4.9 ms of javad's
conversion per full-screen flush (EL71; 1.6 ms S75) would go for 1 % more DIF time. It is **not
wired to Java**: a MIDlet's pixels live in the VM's `int[]` on the VM's thread, so the flush
would have to send them from that thread while the UI thread may be flushing (the DIF has one
user today, LVGL's flush or *direct*, both on the UI thread), and whenever *direct* is not
possible (a popup over the game) the UI needs an RGB565 frame, which then has to be converted
anyway, or the MIDlet asked to repaint. Designs: (a) javad keeps converting only while *direct*
is off and the VM thread sends ARGB under a display lock while it is on, with a full conversion
when *direct* ends; or (b) javad's frame becomes ARGB (300 KB on the EL71 instead of 150 KB) and
the UI's image is drawn by LVGL from ARGB8888 when covered. Both need the hardware check of the
map first.

**On the owner's EL71 (2026-12-12, FW89 225f66e4, RAM boot):** the map is right. The photos of
`fw89 gfx-argb rgb` and `fw89 gfx-argb` show the same hue sweep (red, yellow, green, cyan, blue,
magenta, red across; darker downwards; white grid), with no swapped channels, noise, shift or
mirroring. The times are not the emulator's:

| `gfx-argb`, 240×320, 5 runs, µs | conv (CPU) | RGB565 send | ARGB send |
|---|---:|---:|---:|
| first run | 14808 | 18664 | 37399 |
| second run | 14832 | 15369 | 33138 |

- **ARGB send:** about twice the RGB565 send (+18 ms), where the emulator showed +1 %. That is
  probably the DMA's 4-byte reads from SDRAM (an inference; the emulator doesn't charge for them).
- **CPU conversion:** 14.8 ms, against 4.9 ms in the emulator. In the same session `gfx-stats`
  gave javad's `java_conv` 17.6 ms and `java_copy` 6.1 ms a frame while JBenchmark ran (score
  1330, 9.4 frames/s, conversion 38 % of the CPU).

So ARGB still frees about 15 ms of CPU a full-screen Java frame; the send runs on the DMA while
the CPU works on. The cost is a longer panel transfer, about 35 ms, which caps a full-screen flush
at about 28 frames/s: well above what MIDlets reach today.

**YUV.** The video engine's conversion plus scaling (`video_conv`, 18.2 ms a full-screen EL71
frame) was the biggest single cost left; prototyped as *yuv* in section 5.

## 4. Large copies on the DMAC

**What exists.** The large copies per picture are javad's frame into the j2me app's surface
(`java_copy`, 150 KB, 0.72 ms EL71), the engine's picture into the player's box (`video_copy`,
0.40–0.70 ms) and LVGL's image copies into its draw buffer (eight 19 KB areas per full-screen
picture, about 1 ms together). The pixels' last trip, to the panel, is already DMA.

**Result.** *direct* removes LVGL's copies altogether, which is better than giving them to the
DMA. The two remaining copies could use `platform/blit` (`blit_copy16`, tested in the HAL suite)
with no change to their callers, but in the emulator they cost under 1 ms and its DMA is free, so
there is nothing to measure here; on the phone they are SDRAM to SDRAM and worth a hardware
number first. Removing them is the other option: the j2me app could show javad's frame directly
(the frame mutex then has to cover the flush), and the direct path could send the engine's ready
picture itself when no time or overlay is drawn (the player's box is only needed for those).

## 5. YUV on the DIF (prototype *yuv*, 2026-12-12)

**Facts** (doc/hw/display.md facts 52, 53, 58–67). The stock EL71 v45 uses the DIF's colour
matrix for exactly one thing, the media player's video. Per frame it sets PERREG.INBAND,
BSCONF 3x8, the BT.601 video-level matrix and a map that sends R, G, B as three bus bytes. It
switches the JBT6K71 to 18-bit colour for the video rows only and sends 240 × 196 words of
0x8D \| Y \| U \| V by DMA channel 2, in packets of 0xFF0 words (13.6 ms a frame in the
emulator). The CPU still scales by nearest neighbour (repeat tables a column and a row) and packs
the words from I420, repeating each 2 × 2 block's chroma. The S75 v40 and the S68 v52 don't use
the matrix. The S75's video most likely goes through the W2182 (inference: ATI's AHI MPEG-4
module is in its firmware). Its stock player shows a black box in the emulator, which doesn't
model the W2182. The matrix belongs to the SGOLD2's DIF, so FW89 can use it on every board. The
bsp's hardware tests cover both enables, and pmb887x-emu's `dif_v2.c` models the matrix
(`dif_convert_color`), so there was no emulator gap.

Recipe for the stock trace (doc/hw/display.md "The stock's YUV path"). A card with `Pictures/`,
`Videos/` and `clip.3gp`, made with `ffmpeg -f lavfi -i testsrc=size=176x144:rate=15:duration=20
-c:v mpeg4 -profile:v 0 -b:v 200k -an -f 3gp clip.3gp`. Then `tools/emu/emu.py capture NAME
--device siemens-el71 --flash <stock fullflash> --sdcard <card> --trace-io DIF,DMAC,LCD0
--trace-time --script <script> --out tmp/...` with this key script (EL71 v45 and S75 v40): `sleep
20`, `key kp_enter`, `sleep 2`, `key down down kp_enter`, `sleep 3`, `key right`, `sleep 3`, `key
down down`, `key kp_enter`, `sleep 12`. That is My stuff, the card's tab, the third entry. Stock
screenshots and traces stay in tmp/.

**Design.** The original debug prototype started disabled. Since 2026-12-13 EL71
enables it in debug and release images. The debug console accepts `fw89 gfx-proto yuv on`
and `fw89 gfx-proto yuv off`. An explicit `FW89_GFX_PROTO` mask overrides the default
at build time (YUV has value 8).
- **The words:** 0x00YYUUVV, a pixel each, in the same byte order as the stock's. They go out with
  CSREG.GRACMD instead of in-band control, with BSCONF 2x8 and FW89's RGB565 map (fact 51), so the
  matrix's 0x00RRGGBB leaves as RGB565 (fact 67). The panel stays in 16-bit mode: no panel command
  changes, the bus time a pixel equals RGB565's (two bytes, where the stock sends three), and the
  same code serves the JBT6K71 (mirrored in x, through the same window set-up as RGB565) and the
  S75's SSD1286 behind the W2182. The matrix values are the stock's (fact 53).
  `hal_dif_write_vuy_async()` writes them with the bus idle, and the end of the transfer restores
  1x8 and the identity map.
- **The engine** (`services/video`): `video_set_vuy()` turns its ready pictures into VUY.
  `vscale_run_vuy()` uses the same nearest-neighbour map as `vscale_run()` (scaling and the
  full-screen turn included). It only gathers bytes: no tables, no arithmetic. Full-range
  (JPEG-level) pictures stay RGB565, because the matrix holds video levels only.
  `video_frame_vuy()` lends the ready picture to a send callback, and the decoder thread waits
  rather than overwrite a lent buffer. `video_frame()` on a VUY picture converts it on the CPU
  (`vscale_vuy_to_rgb565`, the CPU's own tables), so a fallback always has RGB565.
- **The UI and the SDK:** `fw89_video_frame_direct()` (SDK 0.35) sends the picture at x, y of
  an image element through `sdk_ui_direct_vuy()`. That runs the cover check of *direct*
  (`direct_fails`, on the picture's rectangle only) and then `display_flush_vuy()`. It returns -1
  whenever direct isn't possible, and the console prints why (`gfx-yuv: on`, `off`, `covered`,
  `layer`, `scaled`, `clipped`, …). The SDK wrapper keeps the engine in RGB565 unless the app asked
  for direct in the same tick. After a direct picture, the next `fw89_video_frame()` copies it even
  if nothing new came, so the app's box never holds an older picture than the panel.
- **The player** (`apps/video`) asks for direct only while nothing is drawn over the picture:
  no time, no overlay (`*`), no seek or pause display. Otherwise it composes as before.
  Screenshots and tests that read RGB565 get the box's pixels, which stay valid: the emulator's
  screenshot is the panel's GRAM, so it shows the DIF's result.
- **Independent of *direct*:** in the view, only the picture's rectangle goes to the panel
  (240 × 180 on the EL71, where *direct* sends the 240 × 246 box with its bars).

**Measurements** (emulator, `test/emu/gfx_stats.py --only yuvcmp,video --protos
off,direct,direct+yuv`; 240 × 180 clip at 15 frames/s; ms a frame, averages over 6 s).
`video_conv` is the engine's scaling and conversion (with *yuv*: the VUY gather), `video_copy`
the copy into the player's box, `render` LVGL's, and `DIF` the DIF's time a frame (by DMA; the
UI thread waits for it):

| Phone, view | Setting | video_conv | video_copy | render | CPU sum | DIF | frames/s |
|---|---|---|---|---|---|---|---|
| EL71 view (240 × 180) | off | 9.8 | 0.4 | 5.5 | 15.7 | 11.4 | 15.3 |
| | direct | 9.6 | 0.4 | 0 | 10.0 | 11.6 | 15 |
| | direct+yuv | **3.5** | 0 | 0 | **3.5** | 8.5 | 15 |
| EL71 full (240 × 320) | off | 18.1 | 0.7 | 6.1 | 24.9 | 15.1 | 14.8 |
| | direct | 18.1 | 0.7 | 0 | 18.8 | 14.9 | 15 |
| | direct+yuv | **5.6** | 0 | 0 | **5.6** | 15.1 | 15 |
| S75 view (132 × 99) | off | 3.7 | 0.1 | 3.1 | 6.9 | 11.1 | 15.0 |
| | direct | 3.9 | 0.1 | 0 | 4.1 | 11.1 | 15 |
| | direct+yuv | **1.0** | 0 | 0 | **1.0** | 8.6 | 15 |
| S75 full (132 × 176) | off | 5.7 | 0.3 | 2.8 | 8.8 | 15.2 | 15.1 |
| | direct | 5.8 | 0.3 | 0 | 6.0 | 15.3 | 15 |
| | direct+yuv | **1.7** | 0 | 0 | **1.7** | 15.3 | 15 |

With *direct* the player draws nothing per frame (0.3 frames/s of LVGL), so the clip's 15
frames/s show as `direct` counts of 94 in 6 s. The CPU's work a frame drops by about 70 %
against *direct* alone (EL71 full screen: 18.8 → 5.6 ms) and by 77–89 % against the baseline. The
DIF's time a pixel is the same as RGB565 (EL71: 0.197 µs both ways), as designed. In the view it
is lower only because the bars are not sent. The emulator's CPU times are not cycle-accurate. On
the phone the gather writes twice the bytes into SDRAM and the DMA reads twice as many, which the
emulator doesn't charge for (fact 57), so the hardware gain will be smaller than shown. Memory:
the engine's two picture buffers double while *yuv* is on (EL71 2 × 300 KB instead of
2 × 150 KB; S75 2 × 91 KB). The memory estimate (`memest.c`, `screen_w × screen_h × 4`) doesn't
count that yet.

**Picture comparison** (the same still picture, testsrc2 encoded at QP 16 with every frame the
same, screenshots with *yuv* off, on, and off again; `yuvcmp-*.png` in `build/check/gfx-stats-<board>/`).
The two shots with *yuv* off are identical, apart from the S75 status bar's clock between them, so
any difference comes from the conversion:

| Phone, view | Picture pixels | Differ | R: DIF − CPU (RGB565 steps) | G | B |
|---|---|---|---|---|---|
| EL71 view | 43 200 | 1 263 (2.9 %) | −1: 293 | −1: 795, +1: 20 | −1: 245 |
| EL71 full | 76 800 | 2 157 (2.8 %) | −1: 498 | −1: 1 353, +1: 32 | −1: 435 |
| S75 view | 13 068 | 381 (2.9 %) | −1: 82 | −1: 240, +1: 3 | −1: 79 |
| S75 full | 23 232 | 676 (2.9 %) | −1: 157 | −1: 406, +1: 14 | −1: 144 |

No pixel differs by more than one step in any channel, and the picture is not shifted, mirrored
or swapped in any colour (on the EL71's mirrored panel too). The cause is rounding. The matrix
shifts its Q7 sum right by 7, which rounds down (coefficients 149, 204, −104, −50 and 258 /128;
fact 66). FW89's CPU tables round to nearest. So the DIF's colours are at most half a step lower
before truncation to RGB565, and that shows as one step down in about 3 % of this picture's
pixels. The host test `video.vuy` does the same over every video-level Y, U, V: 81.9 % give the
same RGB565 (R 95.7 %, G 88.6 %, B 96.4 % equal), the rest one step apart, never more. The
handful of +1 in G comes from the matrix's Q7 coefficients against the tables' exact ones (−0.391
and −0.813 become −50/128 = −0.3906 and −104/128 = −0.8125). Nobody will see the difference. The
stock's own path has the same rounding.

## EL71 hardware, 2026-12-13

On a physical EL71 running `ce611d92` at 208 MHz, the tester reported correct colours
throughout playback and approved YUV by default ([D77](../decisions.md#d77-video-ffmpeg-whole-the-sound-through-audiod)).
The following measurements come from the phone’s debug counters.

| Counter window | Stage | Calls | Pixels | Total (µs) | Mean (µs) | Maximum (µs) |
|---|---|---:|---:|---:|---:|---:|
| YUV off, 33,272 ms after reset | `video_conv` | 103 | 7,910,400 | 14,909,618 | 144,753 | 175,168 |
| Same window | `video_copy` | 103 | 7,910,400 | 1,112,562 | 10,801 | 23,360 |
| Mixed off/on, 2,012,289 ms | `direct` | 32 | 2,457,600 | 905,092 | 28,284 | 39,645 |

Each operation covered 76,800 pixels, a full EL71 screen. With YUV off, CPU conversion
and scaling took **44.8% of elapsed time**. The 102 LVGL refreshes (3.0/s as printed)
count UI updates separately from video conversions. The earlier cumulative window
included both modes and logged `gfx-yuv: on`. Its direct transfers include the display
wait. These counters measure different stages over different intervals, so a speedup
requires separate reset windows for the same playback segment.

EL71 now enables the DIF path in debug and release images. Overlays use the RGB565
composition path and full-range frames stay RGB565. If four-byte pictures exceed the
memory budget, the engine repeats its estimate with two-byte RGB565 pictures. A failed
VUY buffer allocation also retries at two bytes per pixel. In either case that open
stays on RGB565. S75 and S68 still start with YUV off.

## Hardware steps for the owner

For the kit's NEXT notes; a debug image of this branch on the EL71 and the S75. Nothing here
changes the phone's settings; the switches are lost at reboot.

1. **Converting bit map (first use of BSCONF 2x8 with FW89's own map on hardware):**
   `fw89 gfx-argb rgb`, photograph the screen; `fw89 gfx-argb`, photograph again; then
   `fw89 ui-resume`. Both should show the same hue sweep (red, yellow, green, cyan, blue, magenta
   from the left, darker downwards) under a white 8-pixel grid; a wrong map shows as swapped or
   noisy colours. Send the two `gfx-argb:` lines (the DIF's real full-screen times).
2. **Baseline.** Set `fw89 gfx-proto yuv off`. Run `fw89 gfx-stats reset` before each
   10 s sample and `fw89 gfx-stats` afterwards. Sample a game
   (`fw89 j2me run game` with test/java/game.jar, or any game), a video in view and in full
   screen (#), the main menu while scrolling, and `fw89 ui-bench` on its own. Send the lines.
3. **direct and area:** `fw89 gfx-proto direct on`, `fw89 gfx-proto area on`, then step 2's game
   and video again. Watch for wrong or stale pixels while a toast, the END menu, the `*` overlay
   or the video's time appears and goes over a running game or video; the console prints
   `gfx-direct: on` or why not at every change. Send the lines and anything odd.
4. **dma2d:** `fw89 gfx-proto direct off`, `area off`, `dma2d on`, then `fw89 gfx-stats reset`,
   `fw89 ui-bench`, `fw89 gfx-stats`, and the game for 10 s. `img_copy` (step 2) against
   `img_dma` per pixel gives the DMA's real rate; check menus and lists for broken pixels
   (cache maintenance).
5. If the kit runs HAL suites on the phone: `dma` and `dif`. Their "argb" and "vuy" cases read
   the JBT6K71's GRAM, which fact 47 found unreliable on hardware, so a mismatch there is not
   conclusive on its own.
6. **YUV on the DIF (first use of the colour matrix with GRACMD and the 2x8 map on hardware;
   section 5).** On the EL71 and the S75, a debug image and a clip on the card (any H.264 or
   MPEG-4; the kit's test clips do).
   1. Set `fw89 gfx-proto yuv off` for the baseline. Open the clip and let it play in the view,
      with the time hidden (3 s after the last key). Run `fw89 gfx-proto yuv on` and watch
      the console. It should print `gfx-yuv: on`, and then a
      reason each time the time or `*` appears (`covered` or `layer`) and `on` again when they go.
   2. Compare the picture with what it was before the switch. The colours should be the same,
      with no tint, no swapped red and blue, no noise, no mirroring, and the picture in the same
      place. If you can, pause with `#` held still and photograph it with the switch off and then
      on. Do the same in full screen (`#`).
   3. Press `*`, wait, press `*` again, and seek with the side keys. The picture should stay
      right while the time and overlay come and go: no stale or half-drawn frames, no stripes.
   4. Measure the same 10 s segment with YUV on and off, in the view and in full screen.
      After each switch, wait for the overlay to disappear and run `fw89 gfx-stats reset`.
      Run `fw89 gfx-stats` after 10 s. Compare `video_conv` per pixel across runs and
      record `direct` separately for the display transfer.
   5. Watch for wrong colours after the video in other screens (menus, a game). That would mean
      GRACMD was left on, which the end of every transfer is meant to clear.

## Original recommendations, effort and risks (2026-12-12)

| Prototype | Recommendation | Effort to finish | Risks |
|---|---|---|---|
| *direct* (full pictures past LVGL) | **Keep**: finish it once step 3 shows no artefacts on hardware | 1–2 days: on by default, the switch and the fallback print removed or kept as a debug trace, the Java and video emulator tests run with it, a host test of the cover check (`direct_fails`) | Something LVGL draws over the image that the check doesn't see (a custom draw callback, a scrollbar, an object outside its parent's coordinates); the UI thread sleeps for the whole flush (15 ms) instead of rendering meanwhile, which only matters if other screens update at the same time; no tearing control either way (no TE line used) |
| *area* (changed rectangles) | **Keep**, cheap: video in view and MIDlets that repaint part of the screen | ½ day: tests with a part-redrawing MIDlet; the player's rectangle when the time or overlay changes size | A missed `mark()` in javad leaves stale pixels (every write and window change marks today) |
| *dma2d* (LVGL blits by DMA) | **Needs hardware data** (step 4); drop the LVGL hook if `img_dma` isn't clearly faster per pixel than `img_copy`; keep `hal/dma` and `platform/blit` either way, they are small and tested | ½ day either way | Cache maintenance on buffers shared with other threads (handled for partial lines; any mistake shows as broken pixels); DMA sharing the bus with the DIF's channel |
| *argb* (Java through the bit map) | **Needs hardware data** (step 1), then a design choice (a or b in point 3) | 2–3 days | A display lock between the VM and UI threads; the fallback frame when a popup covers the game; on the S75 the emulator can't read the W2182-side GRAM back (screenshots only) |
| *yuv* (video through the colour matrix; section 5) | **Keep**: finish it once step 6 shows the right colours on both phones. In the emulator it cuts the CPU's work on a video frame by about 70 % against *direct* alone, its colours are within one RGB565 step of the CPU's, and it changes nothing when the switch is off | 1–2 days: on by default on debug and release images; the memory estimate counting 4-byte pictures (or the gather writing into a buffer the size of the panel's rectangle only); the time and overlay could later be drawn as a small RGB565 rectangle next to the direct picture instead of falling back for the whole frame; keep `video.vuy`, HAL `dif` "vuy" and the video test with `--yuv` | GRACMD left on by an error path would tint everything after it (each transfer's end clears it, and the HAL test checks that); the S75's W2182 passes the 2x8 words through like RGB565 in the emulator, but its hardware is not modelled; double SDRAM and DMA traffic a pixel, which hardware step 6.4 measures |

Order, if accepted: *direct* and *area* now; hardware steps 1–4 and 6 at the next kit run; then
*yuv* on by default if step 6 is clean; *argb* depending on step 1.

## Tests

- HAL suites `dif` (with the new "argb" case) and `dma` pass on the EL71 and the S75
  (`tools/emu/haltest.py --suite dif --suite dma`); the GRAM read-back of "argb" runs on the
  EL71 only (the emulator's S75 panels have no read).
- Emulator tests display, uidemo (with hello.walk), terminal, java and video pass on the EL71 and
  the S75 (uidemo and terminal also on the S68) with the switches off, and again with all three
  on from boot (`FW89_GFX_PROTO=7`): there *direct* engaged in the Java and video tests and fell
  back for toasts and the overlay (`gfx-direct: layer`), and every screenshot matched its golden.
- Goldens changed only for the version and the command list: the hello app's "SDK 0.34" (six
  shots per board, emulator and host) and `fw89 help`'s list with `gfx-stats gfx-proto gfx-argb`
  (terminal-fw89-help and -power), each looked at.
- Host tests: all 145 pass (`test_sdk` expects 0.34).
- *yuv* (section 5):
  - HAL suite `dif` "vuy" passes on the EL71 (with the GRAM read back) and the S75.
  - Host tests: all 146 pass, with `video.vuy` new and `test_sdk` expecting 0.35. The video emulator test passes on the EL71 and the S75 with the
    switch off and with `--yuv` (check.sh's new `video-yuv` line). With `--yuv` the console showed
    `gfx-yuv: on` and fell back while the time or overlay was drawn (`gfx-yuv: scaled` for a
    moment while turning to full screen). The test samples most clips within 3 s of opening them,
    while the time is still shown, so it exercises *yuv* mostly in full screen. `gfx_stats.py`
    covers the view (94 of 94 frames direct). The overlay screenshots are the same with and
    without the switch.
  - One S75 run with the switch off, with four emulators at once, failed its overlay part
    because sync.mp4 (10 s) had ended before the full-screen sample was taken. The part alone
    passes. The test's time budget is tight on a loaded host, regardless of the switch.
  - Goldens changed only for "SDK 0.35" in the hello app: its last digit, host and emulator, EL71,
    S75, S68.

## Code

- `platform/include/platform/gfxstats.h`, `os/nuttx/adapters/gfxstats.c`: counters, switches.
- `hal/include/hal/dma.h`, `hal/src/dma/dma.c`, `test/hal/suites/dma.c`: PL080 2D copy/fill.
- `hal_dif_write_argb_async` (`hal/src/dif/dif.c`), `display_flush_argb[_async]`
  (`platform/display`), HAL suite `dif` "argb".
- `platform/include/platform/blit.h`, `platform/display/blit.c`; `ui/port/blend.c`,
  `ui/port/fw89_blend.h`, `ui/port/lv_conf.h`.
- `ui/widgets/panel.c` (`fw89_el_refresh_area`, *direct*), `ui_port_direct`
  (`ui/port/port_nuttx.c`); `services/java/src/frame.c` (changed rectangle), `sdk/src/java.c`,
  `apps/j2me/j2me.c`, `apps/video/video.c`.
- `services/init/src/debug_cmd.c`: `gfx-stats`, `gfx-proto`, `gfx-argb`.
- `test/emu/gfx_stats.py` (settings with `yuv`, scenario `yuvcmp`).
- *yuv*: `hal_dif_write_vuy_async` (`hal/src/dif/dif.c`), `display_flush_vuy[_async]`
  (`platform/display`), HAL suite `dif` "vuy"; `vscale_run_vuy`, `vscale_vuy_to_rgb565`
  (`services/video/src/scale.c`), `video_set_vuy`, `video_frame_vuy`, `video_view_size`
  (`services/video/src/engine.c`); `sdk_ui_direct_vuy` (`ui/widgets/panel.c`),
  `ui_port_direct_vuy`; `fw89_video_frame_direct` (`sdk/src/video.c`, SDK 0.35);
  `apps/video/video.c` (`pull`); host test `video.vuy` (`test/host/video/test_vuy.c`);
  `test/emu/video_test.py --yuv`.
