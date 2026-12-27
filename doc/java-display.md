# Java display

How a MIDlet's frame gets from the VM to the panel, and what that costs. Placing and scaling the
game's window is in [java.md](java.md#screen-size), the panel's other paths in
[display-path.md](display-path.md).

There is **one screen-sized ARGB8888 frame** ([D88](decisions.md)). The VM writes into it, and the
DIF converts the pixels as it sends them, or LVGL draws the same memory. Converting a full frame to
RGB565 on the CPU and copying it took 17.6 and 6.1 ms on the owner's EL71
([measurements](display-path.md#measurements)). The longer bus transfer (33-37 ms there) occupies
the UI thread, so waiting for the display matters as well as CPU time.

## Lifetime and drawing

1. **javad makes the frame before the VM sizes the Java heap:** 307,200 bytes on the EL71, 92,928 on
   the S75 and S68. A flush copies rows into the game's window and grows the dirty rectangle. A
   scaled window is enlarged as it is written; its tables and two cached rows (about 3 KiB on the
   EL71) are allocated with the first one.
2. **A view pins the frame.** `fw89_java_frame_el` opens one when a frame exists. To read pixels the
   UI takes a separate, short hold. Pixel changes, window changes and a reset wait for its end
   on a condition variable, so no refresh shows half of two frames. The frame is freed when the VM has
   ended and the last view is closed. A new run can reuse and clear a buffer that the previous
   screen still pins.
3. **Direct:** `fw89_java_frame_show` takes the dirty area. When the frame is in front, unscaled by
   the UI, with no animation, clipping, overlay or widget over it, the UI waits for LVGL's last
   flush and sends the changed rows, over the whole panel width, through `display_flush_argb`. The
   hold ends after that synchronous send. A send that fails falls back to LVGL.
4. **Composited:** otherwise LVGL draws the same memory as opaque XRGB8888, and FW89's blend hook
   converts the visible pixels into its RGB565 draw buffer. The hold lasts from the first draw to
   `LV_EVENT_REFR_READY`; the UI loop also releases it after a snapshot. When a popup goes away,
   LVGL redraws the pixels under it without asking the MIDlet to repaint.

A window change repaints the borders. An element that the UI scales is refreshed whole, because
frame coordinates aren't display coordinates there.

A second buffer would cost 300 KiB on the EL71. Waits depend on the game. The 2 Fast 2 Furious
race rarely waits. Other games repaint an identical screen many times during one transfer.

## Repeated frames and pacing

During a hold, a full-width, contiguous write to an unscaled full screen can compare the incoming
rows with the held pixels while the panel reads them. This is limited to 132×176 words per write.
If every word matches, including alpha, the flush advances the frame number without waiting or
adding damage. Earlier damage stays pending. Any difference takes the ordinary wait and copy path.
The first frame, scaled windows, partial-width writes and the two-destination GameCanvas path
always use the ordinary path. The graphics counters charge comparison time to `java_write`,
including a zero-pixel write for an identical flush. Only the subsequent wait is in `java_wait`.

The UI keeps one notification pending and presents the newest frame. On a compact screen after a
gap of 30 ms or more it can take the next frame after 20 ms. A shorter gap restores the 30 ms
interval for the next send, leaving the VM time to draw. Other screens keep the 30 ms interval.
The actual period depends on the timer tick and time spent in the UI. More transfers can increase
panel load and time spent waiting when every frame differs. Skipping duplicates can reduce the
transfer count without losing a change. Check the controls and scene alongside the counters with
[the gameplay scripts](java.md#playing-a-game-on-the-s75).

## Measurements

Emulator, debug flash images, default timing, single runs. 2 Fast 2 Furious in its race; "popup" has
the low-battery alert over it, so LVGL draws. Times are elapsed and the send includes waiting for
the DMA.

| Board | Race | Frames/s | Write, ms/flush | LVGL render, ms/frame | Direct send, ms/frame |
|---|---|---:|---:|---:|---:|
| EL71 | plain | 10.0 | 0.89 | — | 15.09 |
| EL71 | popup | 9.9 | 0.90 | 23.99 | — |
| S75 | plain | 10.0 | 0.58 | — | 15.31 |
| S75 | popup | 10.1 | 0.59 | 11.69 | — |

Sending only the changed rows, with memory timing on the EL71 (Kawai Kart, a 176x208 race in the
240x320 screen, about 14.2 frames/s either way):

| Rows sent | Pixels per send | Mean send | VM waits in 11.6 s | Total wait |
|---|---:|---:|---:|---:|
| all | 76,800 | 15.86 ms | 69 | 1,003 ms |
| changed | 49,920 | 10.47 ms | 56 | 495 ms |

To repeat the race with a local jar:

```sh
.venv/bin/python test/emu/gfx_stats.py --board el71 --no-build --protos off \
  --only java,javapop,heap --jar "$JAR" --start-keys center,center,center --run-s 8
```

The console says `gfx-java: direct` or why not, at each change.

### S75 gameplay

S75 debug emulator, default timing. Each side uses the same jar and keys on a fresh phone.
The reference has a fixed 30 ms minimum and waits before copying every held frame. Both sides
have the same VM, blitter and MIDP startup behaviour. The table gives medians of three reviewed
play windows per build. Transfers are direct sends per second. Wait is the fraction of the
window spent waiting to write to the frame.

| Game | Reference transfers/s | Current transfers/s | Reference wait | Current wait |
|---|---:|---:|---:|---:|
| Tower Bloxx | 25.0 | 33.4 | 35% | 32% |
| Zuma | 25.2 | 33.3 | 34% | 14% |
| Collapse! | 25.3 | 33.3 | 36% | 1.4% |
| Air Strike 1944 | 25.4 | 33.4 | 35% | 47% |

Across 79 titles the median per-game change in direct sends is +0.8%. Among the 26 titles
already reaching 23 sends/s or more on the reference the median change is +31%. Games with a
fixed tick often stay at their own rate. For Air Strike the extra sends reduce the number of
flushes the VM finishes, from 268/s to 215/s. Worms 2006 drops from 20.5 to 16.6 sends/s.
The games can vary their maps, opponents and timing between runs. The figures include repeated
frames and say nothing about how many game logic steps ran.

## Checking on a phone

Not measured on a phone with this path. With a debug RAM boot:

1. Run JBenchmark 1.0.3 and note its score.
2. In an animated game send `fw89 gfx-stats reset`, wait ten seconds, send `fw89 gfx-stats`. Repeat
   under `fw89 ui-alert low-battery 10` (dismissed with `fw89 ui-alert none`) and with
   `fw89 gfx-proto javalvgl on`, which forces composition; turn it off again. Compare `java_write`,
   `java_wait`, `java_direct`, `render` and `img_argb`.
3. On the S75 and S68, photograph the same colours with and without the popup.
4. In a game that redraws only on keys, dismiss the popup: the whole frame must return without a
   key.
5. Stop the game and start it again.
