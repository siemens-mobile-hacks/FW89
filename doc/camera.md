# Camera

How FW89 takes photos: the driver, the still sizes and formats, the Camera app and how to check a
phone. Video is in [video-recording.md](video-recording.md); what the stock firmware and the
hardware do is in [hw/camera-stock.md](hw/camera-stock.md), the sensors' timing in
[hw/camera-sensors.md](hw/camera-sensors.md).

| Phone | Camera |
|---|---|
| EL71, E71 | works through the SGOLD2's camera interface (CIF) |
| S75 | W2182 VIP and scaler, with the stock's sensor tables |
| S66 | none: the bridge's camera side isn't driven |
| S68 | has no camera |

## Layers

- **`third_party/siecamera`** (MIT): the CIF, the sensors, crop and scaling, reading the CIF's pixel
  layout, and raw dumps. No encoders. It reaches the hardware through a port,
  `hal/src/camera/camera_port.c`.
- **Sensor start-up tables** are never in the repository. The build extracts them from the owner's
  fullflash with `tools/re/stock_camera.py`, which accepts only verified lists and hashes for each
  phone. Without them the camera is unavailable.
- **`platform/camera`** holds the session, shared by the app and the debug commands under a mutex.
- **`services/encode`** has the JPEG, BMP and video encoders.
- **SDK** (`fw89/system/camera.h`): preview, still, abort, raw dump and recording, for FW89's own
  Camera package only. One worker thread drives a session; `fw89_camera_abort` may come from any
  thread.

The CIF writes 4:2:0 in its own row-pair layout ([hw/camera-stock.md](hw/camera-stock.md), "What the
CIF writes"), read as full-range BT.601. The MT9M111 and OV9650 send Cb first. The OV9655 is set up
to send Cr first, from the stock's tables; that needs one dump from a phone to confirm.

## S75

The [W2182](hw/s75-camera.md) shares its host pins with the panel. The camera takes the
display lock, waits for the pending transfer and switches out of bypass. A separate CLK32
request keeps the camera running between transfers. The flash LED stays off.

The sensor port probes OV9650 then MT9M111. Three 16-line SRAM banks feed the scaler.
For preview it halves VGA to 320 × 240. Larger pictures use the full sensor, cropping 32
lines at each end for the 4:3 window. One planar 4:2:0 picture fits in the bridge's 2 MiB
SDRAM. The HAL reads it into the same row pairs as the CIF, so stills use the same
encoders and metadata on both paths. The raw CIF dump is unavailable on S75.

## Stills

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

Files are `IMG_NNNN.jpg` or `.bmp` in `Pictures` on the card, `/data/Pictures` without one, or the
folder from Settings → Save location; a missing folder falls back to the default with a note.
Settings live in the namespace `app-camera`: resolution, quality, file format, video format, video
size, video preview (every, every 2nd, 4th or 8th picture while recording; default: every 2nd), save
location, and whether the viewfinder takes photos or videos.

## The app

- The worker's priority is 90, below the UI's 100, so keys stay quick. The viewfinder shows at most
  8 pictures a second and stops while Settings is open.
- Viewfinder and recording use the sensors' faster read-out; stills go back to the stock's timing
  and skip one frame when that changed it.
- Leaving aborts the frame in progress instead of waiting for it, which in the dark can take a
  quarter of a second. A photo that is being saved is finished first.
- **Closing** stops the stream and drains the CIF while the sensor still clocks it, then powers the
  sensor down. A CIF that doesn't stop may still be writing to memory: its buffer stays allocated,
  and each later open powers the sensor and drains again, returning `-EBUSY` until it stops.

## Measured

| 1280 × 1024 | Capture | Encode and write |
|---|---:|---:|
| Handset (EL71, MT9M111), JPEG | 130 ms | 2.2 s |
| Emulator (OV9650), JPEG | 200 ms | 1.0 s |
| Emulator (OV9650), BMP | 200 ms | 2.3 s |

## Tests

- `test/emu/camera_photo_test.py` (EL71, E71): every size, quality and format through the app's
  keys, against what the modelled sensor saw. On S75 the same test takes one picture per size.
- `test/emu/camera.walk` (viewfinder and photos), `camera-latency.walk` (at most 400 ms a key),
  `camera-bridge.walk` (S75). Host tests: `test/host/encode`, `test/host/hal/camera`.
- The emulator's EL71 and E71 have the OV9650, without exposure, gain or night mode. The S75 uses
  the MT9M111 model behind the W2182. Gaps: [no
  exposure](emu-gaps/2026-12-20-ov9650-no-exposure.md), [CIF
  stop](emu-gaps/2026-12-20-cif-stops-without-pixel-clock.md).

## Checking an S75

Verify a preview, take a full-size JPEG, check the
returned viewfinder, leave and reopen, then try the other resolutions. Check color, edges
and orientation on the saved images. The OV9650 module and clock tuning on real hardware
need handset confirmation. See [hardware bring-up](hardware-bringup.md) for flash LED safety.

## Checking a phone (EL71, E71)

1. [Back up the fullflash](ramboot.md) before the first write-enabled RAM boot; a RAM boot can write
   to the phone's storage. Use the debug image for the right model. Check the stock inputs with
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
5. Leave and reopen the Camera. Leaving must be prompt; GPIO 113 (the sensor's supply) must drop.
   Keep any drain or frame time-out from the log.

**Still open on hardware:** the MT9M111's frame period with the faster read-out and its behaviour in
the dark, the OV9655 at all, and the recovery from a CIF that doesn't stop.
