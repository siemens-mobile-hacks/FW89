# Camera

How FW89 takes photos: the driver, the still sizes and formats, zoom, exposure and flash, the Camera
app and how to check a phone. Video is in [video-recording.md](video-recording.md); what the stock firmware and the
hardware do is in [hw/camera-stock.md](hw/camera-stock.md), the sensors' timing in
[hw/camera-sensors.md](hw/camera-sensors.md).

| Phone | Camera |
|---|---|
| EL71, E71 | works through the SGOLD2's camera interface (CIF) |
| S75, C81 | W2182 VIP and scaler, with the stock's sensor tables |
| S66, S65, CX75, M75 | behind the S1D13732 with the stock's sensor tables. JPEG by the bridge or in software on the S66 |
| CX65, CX70, M65, SL65, C65, C6V, C72, C75, ME75, CF75 | behind the S1D13716, the same way |
| S68, SP65, SK65 | have no camera; the app is hidden |

## Layers

- **`third_party/siecamera`** (MIT): the CIF, the sensors, crop and scaling, reading the CIF's pixel
  layout, and raw dumps. No encoders. It reaches the hardware through a port,
  `hal/src/camera/camera_port.c`.
- **Sensor start-up tables** are never in the repository. The build extracts them from the owner's
  fullflash with `tools/re/stock_camera.py`, which accepts only verified lists and hashes for each
  phone. Without them the camera is unavailable.
- **`platform/camera`** holds the session, shared by the app and the debug commands under a mutex:
  `platform_camera.c` on SGOLD2, `platform_camera_epson.c` on SGOLD, behind the same header.
- **`services/encode`** has the JPEG, BMP and video encoders.
- **SDK** (`fw89/system/camera.h`): viewfinder, zoom, exposure, flash, still, abort, raw dump and
  recording, for FW89's own Camera package only. One worker thread drives a session; `fw89_camera_abort` may come from any
  thread.

The CIF writes 4:2:0 in its own row-pair layout ([hw/camera-stock.md](hw/camera-stock.md), "What the
CIF writes"), read as full-range BT.601. The MT9M111 and OV9650 send Cb first. The OV9655 is set up
to send Cr first, from the stock's tables; that needs one dump from a phone to confirm.

## S75 and C81

The [W2182](hw/s75-camera.md) shares its host pins with the panel. The camera takes the
display lock, waits for the pending transfer and switches out of bypass. A separate CLK32
request keeps the camera running between transfers.

The first screen of the Camera, "Saving" and each viewfinder picture are drawn whole before the
camera takes the bus (`display_drawing()`, at most half a second).

The sensor port probes OV9650 then MT9M111. In the viewfinder the bridge takes one picture at a
time, VGA halved to 320 × 240, into its own SDRAM and stops; FW89 reads it, starts the next and draws.
The memory is never read during a capture, which the stock doesn't do either. Larger pictures use the full sensor, cropping 32 lines at each end for
the 4:3 window; one planar 4:2:0 picture fits in the 2 MiB. For a still FW89 takes the capture path
down and up again as the stock does, sets the sensor to full size with the viewfinder's exposure and
waits for its first whole frame (0.55 s with the OV9650, 0.13 s with the MT9M111). The HAL reads the
picture into the same row pairs as the CIF, so stills use the same encoders and metadata on both
paths. The raw CIF dump is unavailable on S75.

A JPEG of the whole 1280 × 1024 comes from the bridge's own encoder, as the stock's: FW89 writes the
headers around its data, so neither the picture's 1.9 MB nor its encoding is the phone's work. Every other size, zoomed
pictures and BMP are read out and encoded by FW89. If the
encoder fails or its data don't decode to the whole picture, FW89 makes the photo itself, which takes
some 2.5 s longer; after two such photos in a row it does so until the next start.

A still counts only when the bridge reported it done and wrote over all eight marks that FW89 puts
into the SDRAM before, at the ends of lines down the picture. Otherwise it is taken once more, and
after that the app shows that saving failed. When the camera opens, 4 KB of the SDRAM and of the
bridge's SRAM are written and read back, word by word and in one burst (3 ms), and the SDRAM's again
after each still.

## SGOLD

What the stocks do is in [hw/sgold-camera-s1d13716.md](hw/sgold-camera-s1d13716.md),
[hw/sgold-camera-s1d13732.md](hw/sgold-camera-s1d13732.md) and
[hw/sgold-camera-sensors.md](hw/sgold-camera-sensors.md). The camera is behind the panel's bridge chip,
and one image serves all 16 phones: the board data say which chip it is, and the phone's name chooses its
sensors in the order its stock looks for them. At build time `tools/re/stock_sgold_camera.py`
checks the tables from `sgold-camera.json` or a supplied stock dump.
siecamera's `siecamera_epson` holds the chips' sequences, its
`siecamera_script` plays the sensors' tables, and `hal/src/camera/sgold_camera.c` is the transport.

- **Bus.** The chip shares its lines with the panel and the memory card. A camera transfer takes the display
  lock, waits for the panel's transfer and gives the lines back after each picture, so the screen and the card
  go on between two of them. The chip runs while the camera or the card needs it.
- **View.** The chip scales the picture (at most 160 × 120, RGB565) into its own memory. After the frame line's edge
  the CPU sleeps while the DMA controller reads it. When the camera opens, a pattern is written to the chip's memory and
  read back, by DMA first, then word by word, then word by word with the slow command: the first way that
  gives it back is used. When the frame line stays silent for 1 s on the wide bridge, FW89
  triggers one frame at a time so the sensor cannot overwrite the buffer during a read.
  It polls the frame latch for up to 150 ms and lends the bus between polls.
- **Still.** The bridge normally encodes the JPEG and FW89 adds Exif. The three qualities
  use the stock tables. If the file is too large for the chip, FW89 retries one quality lower.
  On the wide bridge FW89 masks the card event and enables the JPEG event during capture.
  If completion times out, FW89 checks the start and end markers within this capture's
  FIFO bytes, allowing up to 15 padding bytes. A missing end marker invalidates the file.
  The [S66 with a silent frame line](#checking-an-sgold-phone) takes a fresh exposure and encodes it in software.
- **RAM image.** `--ram` has no camera.

| Sensor | Stills | Zoom |
|---|---|---|
| 1280 × 960, 1280 × 1024 | the whole sensor, 640 × 480, 320 × 240, 180 × 240 (wallpaper) | 5 steps |
| 640 × 480 | 640 × 480, 320 × 240, 160 × 120, 180 × 240 | 5 steps |
| 352 × 288 | 352 × 288, 176 × 144, 216 × 288 | 3 steps |

The chips only divide by whole numbers and never enlarge. So a zoomed still of a small size can be larger
than its name, and at the largest size it has the pixels that the smaller field has.

The log has what a phone's owner has to send when something is wrong: `camera: the bridge's memory reads back`
(the pattern and which way), `camera: sensor N, WxH, bridge ID`, `camera: no edge on GPIO39`, a line for each still
(window, bytes, the file's first and last bytes, times, the error) and `camera: off` (frames, bus errors).

## Stills

This is the SGOLD2 phones' path; [SGOLD](#sgold) has its own.


| Size | How | Frame buffer | JPEG work memory |
|---|---|---:|---:|
| 1280 × 1024 (default) | the whole sensor | 1,966,080 bytes | 43,448 bytes |
| 640 × 480 | 1280 × 960 halved | 1,843,200 | 28,088 |
| 320 × 240 | scaled by the CIF | 115,200 | 14,648 |
| 240 × 320 (wallpaper) | 1280 × 960 halved, cropped at 200, 80 | 1,843,200 | 18,488 |

The buffer is allocated for the picture and freed after it, so the largest still needs about 2 MB of
heap.

- **JPEG:** FW89's own baseline encoder, 4:2:0, quality Low 60, Normal 80 (default) or High 92. It
  reads the frame 16 rows at a time, so no RGB copy is made.
- **Exif:** Make "Siemens", the model, FW89's version, orientation, size, and the date with its time
  zone. Dates are left out while the clock is before 2001. No GPS, no exposure data (unknown for
  these sensors), no thumbnail.
- **BMP:** 24-bit; 3,932,214 bytes at 1280 × 1024, without metadata.

Photos use the phone's local date and 24-hour time, for example `IMG_20261230_115849.jpg` or
`IMG_20261230_115849.bmp`. If that timestamp is taken in either format, the Camera adds the first
free suffix before the extension (`-1`, `-2`, and so on). Photos go in `Pictures` on the card,
`/data/Pictures` without one, or the folder from Settings → Save location. A missing folder falls
back to the default with a note.

Settings live in the namespace `app-camera`: resolution, quality, file format, video format, video
size, video preview (every, every 2nd, 4th or 8th picture while recording; default: every 2nd), save
location, exposure, flash, and whether the viewfinder takes photos or videos.

## Zoom, exposure and flash

**Zoom** has seven steps, 1×, 1.1×, 1.3×, 1.6×, 2×, 2.7× and 4×: the picture is a smaller part of the
sensor about its centre, 1280 to 320 pixels wide. A zoomed still is taken from the full frame and
scaled linearly in software; up to 1× a 1280 × 1024, 2× a 640 × 480 and 4× a 320 × 240 still loses
nothing. On the EL71 and E71 the viewfinder zooms by the CIF's crop, on the S75 in software. Zoom
starts at 1× every time the Camera opens. It also works while filming, in the film and in the
viewfinder ([video-recording.md](video-recording.md#zoom)), and stays where the recording left it.

**Exposure** has the stock's seven levels, +3 to −3, from its own tables
([hw/camera-stock.md](hw/camera-stock.md#brightness)). It holds for photos and videos and is kept.
Each session's sensor start-up goes back to 0, so the app sets it again.

**Flash** is the steady LED of the flashlight ([hw/torch-control.md](hw/torch-control.md)): on, 400 ms of
frames for the exposure control to settle, the picture, off before the encoding. The high-current
flash, whose trigger is GPIO 112 on the EL71 and the W2182's GPIO 17 and 18 on the S75 and C81, is never
used. *On* fires every time; *Auto* only when the last viewfinder frame's mean luma is below 40 of
255, which the exposure control lets happen only once it has run out of light. The LED stays off at a
battery of 10 % or less while not charging, as the flashlight does, and stays on when the flashlight
was on already. Phones without the LED driver (E71) show nothing of it. There is no flash for video.

**The viewfinder shows what the picture will take**, in its shape: the same field as the still or
the video at that size and zoom. One exception: on the S75 its frame is 4:3, so at 1280 × 1024
and 1× it lacks the outer 6 % that the photo has.

## The screen

The picture is as large as the space between the status bar and the softkeys allows in its own
shape (`camera_layout` in `apps/camera/view.c`):

| Picture | 240 × 320 | 132 × 176 | 130 × 130 |
|---|---|---|---|
| 1280 × 1024 | 240 × 192 | 132 × 105 | 130 × 104, under the switch |
| 640 × 480, 320 × 240 | 240 × 180 | 132 × 99 | 130 × 97 |
| Wallpaper | 205 × 274, under the switch | 109 × 146, under the switch | 85 × 114, under the switch |
| Video 176 × 144 | 240 × 196 | 132 × 108 | 130 × 106, under the switch |

- **The switch** *Photo* / *Video* is above the picture, or see-through over its top where there is
  no room for both. While recording the time takes its place, and the values' strip shows the format
  and, when it isn't 1×, the zoom. Without a strip that zoom is over the picture's lower left corner.
- **The values** and their keys are in a strip below the picture: zoom, exposure, and for photos the
  flash. One that isn't the usual (1×, 0, Auto) is in the accent colour. Where the strip has no room
  the zoom is over the picture's lower left corner, and the exposure, if it isn't 0, or else the
  flash over the right one.
- **Messages** (*Saving…*, why a recording ended, a full card) are over the picture's lower edge
  until the next key. A saved file's path is a toast.

| Key | Does |
|---|---|
| Left, Right | photo or video |
| Up, Down | zoom |
| 2, 8 | exposure up, down |
| * | flash: Auto, On, Off |
| Centre, camera key | takes the photo, starts and stops a recording |
| Left softkey | *Photo settings* or *Video settings*, by the switch |

Both settings end in *Help*, which lists these keys. While recording only Up and Down, the centre,
the camera key and *Stop* do anything. Up or Down held steps on until the last zoom.

## The app

- The worker's priority is 90, below the UI's 100, so keys stay quick. The viewfinder shows every
  picture of the sensor while the phone keeps up (up to 15 a second; the S75 every second one) and stops while Settings is
  open. When it closes, `camera: viewfinder … pictures/s` in the log says how many it showed.
- Rows of pixels are made in small buffers that stay in the CPU's cache and copied out whole,
  because a single store to a picture costs more than four words at once
  ([hardware-profiling.md](hardware-profiling.md#what-memory-costs)). The JPEG and BMP encoders
  write the file in pieces of 8 KB that start on a sector, which go straight to the card.
- Viewfinder and recording use the sensors' faster read-out; stills go back to the stock's timing
  and skip one frame when that changed it.
- Leaving aborts the frame in progress instead of waiting for it, which in the dark can take a
  quarter of a second. A photo that is being saved is finished first.
- Five minutes after the last key the app closes by itself, also from its settings, since an open
  camera drains the battery. A recording goes on, and the time counts from its end.
- **Closing** stops the stream and drains the CIF while the sensor still clocks it, then powers the
  sensor down. A CIF that doesn't stop may still be writing to memory: its buffer stays allocated,
  and each later open powers the sensor and drains again, returning `-EBUSY` until it stops.

## Measured

| 1280 × 1024 | Capture | Encode and write |
|---|---:|---:|
| Handset (EL71, MT9M111), JPEG, an older version | 130 ms | 2.2 s |
| Emulator (OV9650), JPEG | 350 ms | 0.5 s |
| Emulator (OV9650), BMP | 350 ms | 4.3 s |
| Emulator (S75, MT9M111), JPEG by the bridge | 0.4 s | 0.2 s |
| Handset (S75, OV9650), JPEG by FW89, an older version | 1.0 s | 2.4 s |

The emulator's times are for a card with clusters of 4 KB; FAT writes a cluster at a time, so the
tests' cards with 1 KB clusters take almost three times as long for a BMP. The viewfinder shows
12.3 pictures a second on the emulated EL71 and 7.1 on the S75, whose frames come through the
display's chip.

## Tests

- `test/emu/camera_photo_test.py` (EL71, E71): every size, quality and format and a zoomed photo at
  each size through the app's keys, against what the modelled sensor saw. On S75 the same test takes
  one picture per size and one zoomed.
- `test/emu/camera_flash_test.py` (EL71, S75): the flash modes in the light and in the dark, with the
  LED's switch and the high-current trigger in the emulator's trace.
- `test/emu/camera.walk` (viewfinder and photos), `camera-latency.walk` (at most 400 ms a key),
  `camera-bridge.walk` (S75).
- `test/ui/camera.walk` on the host with a camera of its own (`test/host/ui/camera_model.c`): every
  state of the screen at the three sizes, goldens `camera-*`. No phone with a 130 × 130 panel has a
  working camera, so that size is checked only there.
- Host tests: `test/host/encode`, `test/host/hal/camera`, `test/host/hal/test_w2182_capture.c` (the
  bridge's sequences and the check of a still, on a model as strict as the chip),
  `test/host/apps/test_camera_app.c` (the app's states).
- SGOLD: `test_sgold_camera` on the host (the whole path on models of both bridges, with made-up sensors: every
  size and zoom, the errors, the card between two pictures), `apps.camera_prefs`, and
  `tools/re/sgold_camera_compare.py`, which executes each stock's own camera functions next to siecamera's and
  compares every register access and wait, for every sensor of all 14 phones. `test/emu/sgold_camera.py` covers what
  the emulator has: no sensor, a sensor that gives no picture, a phone without a camera, and videos of the test pattern.
- The emulator's EL71 and E71 have the OV9650, without exposure, gain or night mode. The S75 uses
  the MT9M111 model behind the W2182. Gaps: [no
  exposure](emu-gaps/2026-12-20-ov9650-no-exposure.md), [CIF
  stop](emu-gaps/2026-12-20-cif-stops-without-pixel-clock.md), [the bridge accepts what the chip
  doesn't](emu-gaps/2026-12-27-w2182-camera-forgiving.md).

## Checking an S75

Log the serial output or copy the log from the card afterwards; every line below begins with
`camera:`.

1. Open the Camera. Its screen must appear whole, then the picture. The viewfinder must show no
   single wrong pixels. The log has:
   - `W2182 PLL …, counts H and L`: the chip's clock, tuned to 160 between the two counts.
   - three lines of registers, among them `18=3d882000`, `24=8038220`, `28=32002083`, `198=1700031`, `194=2c002a4a`, `1a0=80100`, `1b8=30001`,
     `1cc=3826a3c`, `1f4=1faf1`. Other values there mean that the chip didn't take them.
   - `W2182 memory at start: wrong 0 single 0 burst 0 SRAM`: words of 1024 that came back changed. Only
     SDRAM: its timing. SDRAM in the burst and SRAM too, but not single: the host bus reads too fast.
     `up` and `down` are the bits read as 1 and as 0 by mistake. `ready 0`: the chip never raised its
     ready bit.
   - `W2182 viewfinder: frame N ms … read-out N ms, 0 of 1024 words differ`, once. Words that differ:
     the host bus reads too fast. `no viewfinder frame`: the bridge never reported one.
   - after ten pictures `W2182 viewfinder: N words changed when read again, lone bytes Y N Cb N Cr N`
     and `lone bytes by place` with 16 numbers. A lone byte stands out from both its neighbours. Words
     that changed: the host bus. None, but some of the 16 numbers far above the others: the bridge's
     memory or its writing to it. All about the same: noise of the sensor. Hold the phone on an
     even, well-lit wall for this; fine detail has lone bytes of its own.
2. Take one JPEG at 1280 × 1024, one BMP at 1280 × 1024 and one JPEG at 640 × 480, of something
   with fine detail and even areas. The log has for each:
   - `exposure N rows gain …, still N gain …` (OV9650).
   - `W2182 still 1280x1024: N ms, lines … output … errors 0 memory 30001, marks left 0 (0)`. Marks
     left, errors other than 0, or a second such line: the bridge delivered no whole picture.
   - `W2182 memory after still`, as at the start.
   - only the JPEG at 1280 × 1024: `W2182 JPEG: N bytes in N ms, input 303 output … (0)` and `W2182
     JPEG read-out N ms, check N ms, whole: 30720 of 30720 blocks to byte N`. `damaged` there: the
     lines after it have the markers found, the length counted now, and the first and last 16 bytes;
     `read again, 0 words differ` with `damaged` a second time means that the bridge's data are bad,
     `whole` then that the first reading was. If both are damaged, FW89 takes the photo a second time
     and encodes it itself, and the data are in the log folder as `camera-jpeg.bin`.
   - otherwise `W2182 read-out N ms`, and always `picture WxH: capture N ms, use N ms (0)`: where the
     time goes.
3. One photo in the dark with the flash On, one in daylight: about as bright as the viewfinder was.
4. Leave the Camera, open it again and take another JPEG. On leaving, `viewfinder N pictures/s`:
   about 7.5 with the OV9650, every second frame of the sensor.

The photos and the log together are enough. See [hardware bring-up](hardware-bringup.md) for flash
LED safety.

## Checking an SGOLD phone

The S66 reported bridge 706a, sensor 7, a successful DMA memory test and no GPIO39
edges. The first picture was clear and subsequent ones noisy even with a completed
single capture. FW89 now reads YUYV from the scaler and converts the picture on the
CPU. Check the colours over several frames, also after taking a photo.

That was with GPIO39 on the wrong input function. Since 2026-12-29 the frame interrupt should work and
the notes below about polling apply only if the log still has `no edge on GPIO39`. Then a photo comes
from the bridge's encoder at full size; `encoder timeout` followed by `software JPEG` means that it
still stalls.

The 1280×960 JPEG stopped after 584 FIFO bytes. On this sensor with no
frame interrupt, FW89 now stays in preview mode and skips the bridge's
JPEG encoder. Look for `camera: single` and `camera: software JPEG`.
The latter reports the actual size, at most 320×240. After an incomplete
or noisy shot the driver tries a fresh smaller exposure (128×96 at 1×).
Leave the preview open for at least ten seconds and check it again
after taking a photo. The previous failure followed a light check
about three seconds after starting the preview.

1. Open the Camera. The picture must appear within 2 s, upright, in the right colours. The log has
   `the bridge's memory reads back, … by DMA`. `by the CPU` means that DMA didn't work, `DOESN'T READ BACK` that no way did.
   Then `camera: sensor N, WxH, bridge ID`; `none of the N sensors … answers` means none was found. `no edge on GPIO39`
   means the frame interrupt was silent. On S66 the driver then polls the bridge for each picture.
2. Take one photo at each size, zoom step and quality. Check `camera: software JPEG`
   for a CPU-encoded shot. For bridge JPEGs, `camera: still …` has the window,
   length and `ffd8..ffd9`. A reason after the error number says what the chip did.
3. Exposure −3, 0 and +3 against a steady scene.
4. A video of 20 s at each size, with speech, to the card if the phone takes one. `record: per picture … ms` says where the time goes.
5. While the Camera is open, take the memory card out and put it in again, then take a photo.
6. Leave the Camera, open it again, take a photo. `camera: off, N frames, 0 bus errors`.

## Checking a phone (EL71, E71)

1. [Back up the fullflash](ramboot.md) before the first write-enabled RAM boot; a RAM boot can write
   to the phone's storage. Use the image for the right model. Check the stock inputs with
   `python3 tools/re/stock_camera.py --check`, with both fullflash variables set.
2. Capture the serial output from launch and open the Camera. The log shows `camera: sensor N NAME,
   M MHz` (9 or 10 on the EL71; 8, 9 or 10 on the E71), the tables applied and the CIF's crop. A
   failed earlier sensor is normal. A CIF ID of zero is an error on a phone.
3. With the Camera open, point it at a chart with red, green, blue, white and black patches and run
   `fw89 camera-dump` (320 × 240), `fw89 camera-dump 0` (1280 × 1024) and `fw89 camera-dump 1` (1280
   × 960). Files go to `/card/fw89var/camera`, or `/data/fw89var/camera` without a card.
   `third_party/siecamera/tools/siecamera_raw.py render FILE --out DIR` writes every reading of the
   pixels. `line420-cb-*.png` must show the right colours; if `line420-cr` does, that sensor sends
   Cr first. `info FILE` lists the CIF's and the sensor's registers.
4. Take a picture at each size, and one BMP at 1280 × 1024. The log shows `camera: picture WxH:
   capture N ms, use N ms (0)`; "use" is encoding and writing, and the number in brackets an error.
   Open them on a computer.
5. Step through the exposure with 2 and 8 against a steady scene: seven levels, each visibly brighter
   than the one below, at 0 as before.
6. Take a photo with the flash On, one in the dark on Auto and one in daylight on Auto. The LED lights
   for about half a second before the first two only, and the log shows `camera: flash used, off 0`.
   A photo in the dark must not be blown out: the settling time is a guess until then.
7. Leave and reopen the Camera. Leaving must be prompt; GPIO 113 (the sensor's supply) must drop.
   Keep any drain or frame time-out from the log.

**Still open on hardware:** the MT9M111's frame period with the faster read-out and its behaviour in
the dark, the OV9655 at all, the recovery from a CIF that doesn't stop, what the exposure levels look
like, and when Auto should fire.
