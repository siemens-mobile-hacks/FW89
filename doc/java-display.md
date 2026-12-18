# Java display (D88)

The EL71 [display spike](spikes/S-display-path.md) measured 17.6 ms converting a full Java
frame to RGB565 and 6.1 ms copying it into the app. The DIF can convert the pixels as it
sends them. The longer bus transfer (33–37 ms on the EL71) occupies the UI thread, so the
cost of waiting for the display matters alongside CPU time.

## Lifetime and drawing

1. javad reserves the screen-sized frame before the VM sizes the Java heap. A flush copies
   ARGB8888 rows into the game's clipped window and expands a pending dirty rectangle. A
   scaled window ([java.md](java.md), "Scaling") is made larger as it is written: the
   destination pixels over the flushed region, from the whole window the flush passes; its
   tables and two row caches (about 3 KiB on the EL71) are allocated with the first one.
   The frame costs 307,200 bytes on EL71 or 92,928 bytes on S75 and S68. This replaces two
   half-sized buffers, one in javad and one in the app. The video admission check still
   measures the actual available heap.
2. The SDK's `fw89_java_frame_el` opens a view when a frame exists. A view pins the allocation.
   The UI takes a separate short hold to read its pixels. The writer, window changes and
   reset wait on a condition variable during that hold. Closing a view after the VM exits
   frees the allocation when the last hold ends. A new run can reuse and clear a buffer
   still pinned by the previous screen.
3. `fw89_java_frame_show` consumes the accumulated dirty area. For an unscaled foreground
   image with no animation, clipping, overlay or covering widget, the UI waits for any
   previous LVGL flush, then sends whole rows through `display_flush_argb`. A failed send
   falls back to LVGL. The hold ends after the synchronous send.
4. Otherwise LVGL draws the same memory as opaque XRGB8888. Its variable image decoder
   (`src/image/lv_bin_decoder.c`, `lv_draw_buf_from_image`) wraps the supplied pixels with
   their existing stride. The blend hook converts the visible pixels into LVGL's RGB565
   draw buffer. The hold runs from the first draw through `LV_EVENT_REFR_READY` across
   all strips. The UI loop also releases it after a snapshot, before the next poll.
   When a popup disappears, LVGL can redraw the underlying pixels without asking the
   MIDlet to repaint.

## Hardware checks for the owner

Use a debug RAM boot on each phone. Run the same JBenchmark 1.0.3 suite as in the spike
and record its score. In an animated game send `fw89 gfx-stats reset`, wait ten seconds,
then send `fw89 gfx-stats`. Repeat with `fw89 ui-alert low-battery 10`, dismiss it with
`fw89 ui-alert none`, then repeat with `fw89 gfx-proto javalvgl on`. Turn that switch off
afterwards. Compare `java_write`, `java_wait`, `java_direct`, `render` and `img_argb`.
Photograph the same colours with and without the popup on S75 and S68. On a game that
only redraws on key presses, dismiss the popup and verify the whole frame returns without
another key press. Check that stopping the game and launching it again works.

## Emulator measurements, 2026-12-13

Debug flash images on pmb887x-emu, default timing, concurrent work on the host.
The figures are single runs and vary with load. To repeat with the owner's local
2Fast2Furious jar, run this for each board after building.

```sh
.venv/bin/python test/emu/gfx_stats.py --board el71 --no-build --protos off \
  --only java,javapop,heap --jar "$JAR" --start-keys center,center,center --run-s 8
```

Three centre presses enter the race. Its timer advanced through the low-battery
alert on both phones. Both logged `gfx-java: direct`, then `layer`, then `direct`.
Frames/s counts direct sends (84 in 8.369 s and 77 in 7.677 s) or LVGL refreshes
(74 in 7.492 s and 74 in 7.337 s). The summary now counts both. The counters
measure elapsed STM time, so write and render are CPU work estimates. Send
includes the DMA wait and cannot be added as CPU time.

| Board | Race | Frames/s | Write ms/flush | LVGL render ms/frame | Direct send ms/frame |
|---|---|---:|---:|---:|---:|
| EL71 | plain | 10.0 | 0.89 | — | 15.09 |
| EL71 | popup | 9.9 | 0.90 | 23.99 | — |
| S75 | plain | 10.0 | 0.58 | — | 15.31 |
| S75 | popup | 10.1 | 0.59 | 11.69 | — |

Free heap in bytes from `fw89 free`. The MIDlet heap probe returned 6 MiB at idle,
3 MiB during the game and 6 MiB again after closing its view on each phone.
The largest remaining allocation after close was smaller than at boot.

| Board | Idle | Running | Closed | Largest free block after close |
|---|---:|---:|---:|---:|
| EL71 | 12,217,776 | 4,893,896 | 12,068,880 | 7,137,552 |
| S75 | 11,956,664 | 4,848,072 | 11,808,784 | 6,939,672 |

The full-screen `test/java/game.jar` fixture (`--protos off,javalvgl`, omit the
jar and keys) gave 14.2 frames/s direct on both phones. Writes averaged 1.37 ms
on EL71 and 0.45 ms on S75. Earlier default LVGL runs spent 5.95 + 0.81 ms and
2.75 + 0.26 ms on conversion and copying alone, at 13.6 and 14.3 frames/s.
The lock cost the VM 10.1 and 13.9 ms per wait during direct sends on this
fixture. The race logged no waits. Keep the single buffer pending phone measurements.
JBenchmark 1.0.3 scored 7,732 on EL71 and 19,120 on S75 in the emulator only.

## Changed rows in a centered game

On the EL71 debug emulator with memory timing enabled, Kawai Kart drew a
176 × 208 race inside the 240 × 320 display. After entering the race, reset
the graphics counters and sample 2,000 program counters about 5 ms apart.
The two runs below used the old full-frame default and the former `area`
prototype. Changed rows are now the default for Java.

| Transfer | Frames / elapsed | Pixels per send | Mean send | VM waits | Total VM wait |
|---|---:|---:|---:|---:|---:|
| Full frame | 165 / 11.557 s | 76,800 | 15.86 ms | 69 | 1,003 ms |
| Changed rows | 166 / 11.674 s | 49,920 | 10.47 ms | 56 | 495 ms |

Both runs sustained about 14.2 fps. The display takes contiguous data, so
each transfer still spans the panel width. A window change repaints the
borders. With the low-battery alert visible, LVGL drew the game under the
alert and direct transfers resumed on dismissal. Scaled views refresh the
whole element because frame coordinates no longer match display coordinates.
