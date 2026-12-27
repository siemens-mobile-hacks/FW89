# The SGOLD phones' bridges have no camera side

- Phones: s66, s65, cx75, m75 (S1D13732); cx65, cx70, m65, sl65, c65, c6v, c72, c75, me75, cf75 (S1D13716)
- Status: open, seen in the source of 4338c1f979

## What happens

`qemu/hw/gpu/s1d13732/s1d13732.c` and `s1d13716/s1d13716.c` keep the camera's registers as plain storage: no sensor
on the bus of registers 0180 to 0188 (0080 to 0088 on the S1D13716), no view, no JPEG encoder, no frame signal and no
interrupt line. The S1D13716 has no memory behind register 0028 either, and its registers read back the last
value written, so a sensor that is recognised by a zero is "found".

## What should happen

What the stocks need is in [../hw/sgold-camera-s1d13732.md](../hw/sgold-camera-s1d13732.md),
[../hw/sgold-camera-s1d13716.md](../hw/sgold-camera-s1d13716.md) and
[../hw/sgold-camera-sensors.md](../hw/sgold-camera-sensors.md), from the stocks' code. With it the stocks' camera
application would show a picture.

## Minimal reproducer

`python3 test/emu/sgold_camera.py --board s66 --name gap`: the S66 logs `camera: none of the 2 sensors of this phone
answers`, the CX65 `camera: the bridge's memory DOESN'T READ BACK`.

## Effect on FW89

No picture can be tested in the emulator. Covered instead by the host test `test_sgold_camera`, on models of both chips,
and by `tools/re/sgold_camera_compare.py`, which runs the stocks' own functions next to FW89's.
