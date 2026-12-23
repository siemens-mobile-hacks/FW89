# EL71 key latency

How long a key press takes until the picture is on the EL71's display, on the phone and in the
emulator, and how to measure it again.

## Measurements on the phone

The owner's EL71 (HWID 408, debug image 7bcc2e0d, 208 MHz, GSM off),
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

- **Screen changes send the whole 240 × 320 screen** (76800 px): centre and the softkeys almost
  always do. Render is 40–60 ms and flush about 14 ms on top of handle.
- **Handle dominates opening and leaving screens**: 50–80 ms on average, 200–500 ms for the
  slowest (the calendar's month view: open 515 ms, a move down 762 ms with handle 505 ms and
  render 242 ms, a move right 511 ms; leaving it 379 ms; opening a picture in the viewer 391 ms).
- **Moving in a list costs 40–45 ms** for a two-row change (about 34000 px), and up to 160 ms in
  one list opened at 9 s after boot (`key down handle 0.7 render 144.3 flush 11.2`, 59040 px):
  render, not handle, there.
- **Digits in an editor cost 50–75 ms** for a few characters (about 21000–28000 px in 7 areas).

## Measurements in the emulator

One replay of the debug image at 208 MHz on the EL71 emulator with the simulated network, the
empty Calendar and the fixed date, theme, status and animation settings at the start of
[organizer.walk](../../test/emu/organizer.walk). Means of the matching `ui-stats:` frames in
milliseconds; wait was at most 0.1 ms. The firmware truncates each phase to tenths of a
millisecond. The emulator is 3–4 times faster than the phone for this code.

| Action | Frames | Handle | Render | Flush | Total | Pixels |
|---|---:|---:|---:|---:|---:|---:|
| Home → menu | 1 | 47.8 | 14.8 | 1.8 | 64.4 | 76800 |
| Open Calendar | 1 | 162.2 | 28.7 | 1.8 | 192.8 | 76800 |
| Move within December | 8 | 0.6 | 3.7 | 0.2 | 4.6 | 7224 |
| Previous month | 1 | 6.1 | 35.0 | 2.7 | 43.9 | 76800 |
| Back to Other | 1 | 41.8 | 18.6 | 1.1 | 61.6 | 76800 |
| First event title digit | 1 | 13.8 | 18.7 | 3.3 | 35.9 | 30280 |
| Next title digits | 4 | 9.2 | 11.1 | 0.6 | 20.9 | 10558 |
| Settings arrows | 6 | 1.0 | 8.0 | 1.4 | 10.4 | 24336 |

To repeat, use `test/emu/uidemo.py --board el71 --no-build --walk <file>` with a debug build.
Copy the initial `cfg` and `status` lines from the organizer walk and add one `key` line per
key below. Match the serial log's `ui-stats:` lines to the keys and `ui: shown` paths.
Neither hash nor End produced its own timing line.

1. From home press centre, star, 4. Move down, right twice, down, up, left twice, up.
2. Press star, hash, right softkey. Reopen with 4, centre, left softkey, centre.
3. Type 23456, press End, centre, hash, down three times, up three times, right softkey, End.
