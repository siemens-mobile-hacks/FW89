# EL71 key latency (open)

Keys on the owner's EL71 answer slowly: often 100–150 ms, at worst 0.4–0.8 s, from a key to the
last pixel sent. This page records the measurements; the
cause isn't traced yet.

## Measurements on the phone

The owner's EL71 (HWID 408, debug image 7bcc2e0d, 208 MHz, two boots on 2026-12-20 with GSM off),
from the image's own `ui-stats:` lines (one per frame drawn after a key; fields as in
[sgold-ui-speed.md](sgold-ui-speed.md)). 739 frames: median 68 ms, 90th percentile 155 ms,
largest 762 ms. Averages by key:

| Key | Frames | handle | render | flush | total | largest | pixels sent |
|---|---|---|---|---|---|---|---|
| centre | 115 | 77.0 | 50.1 | 14.4 | 141.7 | 514.9 | 76668 |
| right softkey | 154 | 52.1 | 46.4 | 13.1 | 111.8 | 378.9 | 61143 |
| left softkey | 16 | 44.5 | 46.9 | 14.5 | 106.0 | 158.7 | 76800 |
| right | 17 | 39.5 | 46.9 | 10.8 | 97.5 | 511.1 | 43236 |
| left | 8 | 43.4 | 35.4 | 11.3 | 90.3 | 157.7 | 53706 |
| 0 | 9 | 43.6 | 59.3 | 10.8 | 114.0 | 124.8 | 39646 |
| 2–9 | 101 | 20–28 | 33–39 | 9–11 | 65–75 | 156.3 | 23000–30000 |
| down | 122 | 12.2 | 24.1 | 7.2 | 43.8 | 761.6 | 33894 |
| up | 164 | 10.0 | 23.1 | 7.9 | 41.2 | 155.8 | 37705 |

What stands out:

- **Every screen change redraws and sends the whole 240 × 320 screen** (76800 px): centre and the
  softkeys almost always do. Render is then 40–60 ms and flush about 14 ms on top of handle.
- **Handle dominates opening and leaving screens**: 50–80 ms on average, 200–500 ms for the
  slowest (the calendar's month view: open 515 ms, a move down 762 ms with handle 505 ms and
  render 242 ms, a move right 511 ms; leaving it 379 ms; opening a picture in the viewer 391 ms).
- **Moving in a list costs 40–45 ms** for a two-row change (about 34000 px), and up to 160 ms in
  one list opened at 9 s after boot (`key down handle 0.7 render 144.3 flush 11.2`, 59040 px):
  render, not handle, there.
- **Digits in an editor cost 50–75 ms** for a few characters (about 21000–28000 px in 7 areas).

The emulator is 3–4 times faster than the phone for this code (the owner's figure), so a path
that takes 30 ms in the emulator takes about 100 ms here.

## Earlier work

- The S66 menu: partial redraw, no wait for LVGL's refresh period, FIFO-fed pixels
  ([sgold-ui-speed.md](sgold-ui-speed.md); merged as fw89-ui-speed2, 9aa6a428).
- The EL71 log of 2026-12-19 (keys 150–285 ms while camped, mostly handle): commit 462e3759 took
  the app switcher's thumbnail from the last flushed frame instead of a full `lv_snapshot` with a
  division per pixel (68 → 11 ms per screen change), set the dialler's digits in place instead of
  rebuilding every screen, and stopped telephony status updates from rebuilding the idle screen
  or menu. Emulator: open the dialler from idle 102.9 → 45.6 ms, the menu 125.4 → 70.7 ms.

## Open questions

- What the handle phase spends 50–500 ms on when a screen opens or closes (screen builds, app
  module loading from the apps area, font or image decoding, the switcher thumbnail).
- Why screen changes still send all 76800 px, and why a list move invalidates about two rows'
  worth plus the status bar rather than only the rows that changed.
- Why the calendar month view's moves rebuild (handle 250–505 ms).
- Whether render time follows pixel count alone (about 0.65 ms per 1000 px here) or depends on
  what is drawn (gradients, transparency, rotated or scaled images).
