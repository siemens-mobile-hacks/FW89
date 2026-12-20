# EL71 CIF ID reads zero

- Phone EL71
- Emulator `/workspace/pmb887x-emu-latest/build/pmb887x-emu`, commit `902ba35e62`
- Found during camera bring-up
- Status closed 2026-12-20: emulator `dd0ab6e4fe` models the CIF and an OV9650 (`--camera`);
  the EL71 board still lacks the sensor, [2026-12-20-el71-no-camera-sensor.md](2026-12-20-el71-no-camera-sensor.md)

## Reproducer

With the normal build environment and verified EL71 and E71 v45 fullflash inputs, run

```sh
python3 tools/fw89.py build --debug --board el71
python3 test/emu/uidemo.py --board el71 --packages --name FW89-camera-gap --walk test/emu/camera.walk --no-build
grep 'camera:' build/run/FW89-camera-gap/serial.log
```

Each open logs

```text
camera: unexpected CIF ID 00000000
camera: capture failed -19
```

After enabling CIF_CLC the driver expects PMB8876 CIF_ID 0xF052C012 at
0xF7000008. It restores the pins and returns ENODEV before applying sensor power.
The emulator walk checks entry, exit and reopening. It cannot exercise the sensor,
frame DMA or completion events. The emulator register definitions alone provide
no capture model. See [stock sequences](../hw/camera-stock.md).

## Also blocks (2026-12-19, video recording, D140)

The Camera's video mode cannot record in the emulator either: the viewfinder fails before a
recording can start. `fw89 camera-record SECONDS SIZE test` exercises the same pipeline (encoder,
microphone, MP4 on the card) from a test pattern instead (`test/emu/camera_record_test.py`); the
camera's part of a recording (`camera_video_frame`, the preview while recording, the capture time
per frame) is covered only by the host's fake CIF (`test/host/hal/fake/test_camera.c`) until the
emulator models the CIF.

**Unblocked 2026-12-20** with the emulator's CIF and OV9650: `test/emu/camera_record_cam_test.py`
records from the camera seeing a generated clip (EL71 with `siemens-el71+ov9650`, E71), checks
the pictures against the clip, the field of view of both sizes and the frame rate;
`test/emu/camera_photo_test.py` checks the photos at every size, quality and format;
`test/emu/camera.walk` shows the real viewfinder. What still needs the handset:
[2026-12-20-no-mt9m111.md](2026-12-20-no-mt9m111.md).
