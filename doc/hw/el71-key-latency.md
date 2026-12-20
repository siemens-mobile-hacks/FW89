# EL71 key latency

The largest reproduced delay was a Calendar arrow rebuilding the whole screen.
The emulator now redraws the selection and footer in about 5 ms. The figures below
from the owner's handset predate the fix. A follow-up on the phone is still needed.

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

## Earlier work

- The S66 menu: partial redraw, no wait for LVGL's refresh period, FIFO-fed pixels
  ([sgold-ui-speed.md](sgold-ui-speed.md); merged as fw89-ui-speed2, 9aa6a428).
- The EL71 log of 2026-12-19 (keys 150–285 ms while camped, mostly handle): commit 462e3759 took
  the app switcher's thumbnail from the last flushed frame instead of a full `lv_snapshot` with a
  division per pixel (68 → 11 ms per screen change), set the dialler's digits in place instead of
  rebuilding every screen, and stopped telephony status updates from rebuilding the idle screen
  or menu. Emulator: open the dialler from idle 102.9 → 45.6 ms, the menu 125.4 → 70.7 ms.

## What changed

- **Calendar.** Each arrow called `fw89_screen_rebuild`. Even with no events, LVGL had to
  delete, recreate and lay out seven rows of seven boxes with a label in each, plus the rest
  of the screen. The same cost on repeated moves with the app already loaded rules out module
  loading as the cause of this delay. Compact text now draws its own selection background.
  Calendar keeps the 42 date labels and changes the previous and current colours and the
  footer. Crossing a month or noticing midnight refreshes all dates in place. Returning from
  another view builds the grid again, including any changes to saved events.
- **Screen changes.** `ui_screen_build` replaces the opaque, screen-sized object. The new
  screen must cover the old one. Status bar creation already populates it, but setting up
  the softkeys populated it again. Softkey changes now leave the bar alone.
  During construction the UI defers invalidation until the first layout finishes, then
  invalidates the screen once. That layout now counts toward handle. Compare totals
  across builds. Render includes layout and drawing work, so equal pixel counts can
  have very different render times.
- **Editor.** Updating the mode and softkeys on each digit also rebuilt the status bar.
  The editor now leaves unchanged labels alone. The first digit still changes Cancel/Back
  to Done/Clear. Subsequent digits still draw the text, count and input hints.
- **Lists.** The measured Settings moves already refocused the old and new rows in place
  and updated the header counter. They did not rebuild the status bar. A scrolling list,
  changing row content or an independent status change can draw more. The original phone
  trace does not identify the list with the 144 ms render.

## EL71 emulator check

One replay per build, debug at 208 MHz on the EL71 emulator, with the simulated network.
The baseline was 429c88d6 with the siegsm licence revision corrected to match the pinned
submodule. Both runs used the same empty Calendar and the fixed date, theme, status and
animation settings at the start of [organizer.walk](../../test/emu/organizer.walk).

These are means of matching `ui-stats:` frames in milliseconds, before → after. The last
column counts pixels sent. Wait was at most 0.1 ms. The firmware truncates each phase to
tenths of a millisecond before logging.

| Action | Frames per run | Handle | Render | Flush | Total | Pixels |
|---|---:|---:|---:|---:|---:|---:|
| Home → menu | 1 | 44.3 → 47.8 | 28.5 → 14.8 | 1.7 → 1.8 | 74.7 → 64.4 | 76800 |
| Open Calendar | 1 | 199.2 → 162.2 | 163.1 → 28.7 | 1.8 → 1.8 | 364.3 → 192.8 | 76800 |
| Move within December | 8 | 202.8 → 0.6 | 162.9 → 3.7 | 1.8 → 0.2 | 367.7 → 4.6 | 76800 → 7224 |
| Previous month | 1 | 206.3 → 6.1 | 166.4 → 35.0 | 1.2 → 2.7 | 374.1 → 43.9 | 76800 |
| Back to Other | 1 | 49.0 → 41.8 | 24.7 → 18.6 | 1.0 → 1.1 | 74.8 → 61.6 | 76800 |
| First event title digit | 1 | 22.3 → 13.8 | 27.2 → 18.7 | 3.5 → 3.3 | 53.0 → 35.9 | 36472 → 30280 |
| Next title digits | 4 | 16.6 → 9.2 | 20.9 → 11.1 | 0.9 → 0.6 | 38.6 → 20.9 | 22318 → 10558 |
| Settings arrows | 6 | 1.0 → 1.0 | 8.0 → 8.0 | 1.4 → 1.4 | 10.5 → 10.4 | 24336 |

To repeat, use `test/emu/uidemo.py --board el71 --no-build --walk <file>` with a debug build.
Copy the initial `cfg` and `status` lines from the organizer walk and add one `key` line per
key below. Match the serial log's `ui-stats:` lines to the keys and `ui: shown` paths.
Neither hash nor End produced its own timing line in these runs.

1. From home press centre, star, 4. Move down, right twice, down, up, left twice, up.
2. Press star, hash, right softkey. Reopen with 4, centre, left softkey, centre.
3. Type 23456, press End, centre, hash, down three times, up three times, right softkey, End.

The organizer regression walk checks the first Down sends at most 20000 pixels on both
EL71 and S75, then compares the original screenshot after week and month round trips.

## Remaining phone checks

The phone and emulator have different display transfer costs. Repeat the sequence on HWID
408 at 208 MHz with GSM off and compare per-action totals and pixels. Calendar entry still
constructs the grid, and a month change still dirties enough cells for a full transfer.
For the slow list and picture viewer, capture the screen path and action alongside the
timings. The original aggregate cannot separate image decoding, module loading and layout
on those paths.
