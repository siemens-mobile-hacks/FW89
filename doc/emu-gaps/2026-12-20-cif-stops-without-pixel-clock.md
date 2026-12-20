# The CIF stops a frame in progress although the sensor no longer clocks it

- Phone(s): el71 (`siemens-el71+ov9650`), e71
- Emulator: /workspace/pmb887x-emu-latest, commit `dd0ab6e4fe`, binary
  /workspace/pmb887x-emu-latest/build/pmb887x-emu
- Found by: the handset's "Camera crashes" (2026-12-20, EL71 with the MT9M111, FW89 f1e97b12)
- Status: open

## What happens

`qemu/hw/arm/pmb887x/cif.c`: when the sensor stops (MCLK to 0 or DVDD off, `ov9650.c`
`camera_source_stop`), `cif_handle_source_stop` drops the job in progress (`is_job_active =
false`), and a write of CTRL mode 0 (stop) with no active job clears `is_busy` at once
(`cif_write_ctrl`). CIF_STAT bit 16 (busy) therefore reads 0 right after the stop, even though
the frame the CIF had begun never ended.

## What should happen

On the handset (EL71, MT9M111) the CIF keeps CIF_STAT bit 16 set after mode 0 when the sensor's
MCLK and supply were turned off mid-frame: the frame it was writing never ends without the pixel
clock, and the 500 ms drain times out (the owner's log, twice: `camera: stream 291 frames ...`,
then 0.52 s later `camera: CIF drain timed out, restart required`). The stock never reaches that
state: it stops and drains a running stream while the sensor still clocks (cancel path
`A051AFC4`, still preparation `A051AA98`) before its shutdown `A051A644` drops MCLK and power
(doc/hw/camera-stock.md, CIF step 4). The model should keep busy set for a job that has begun
until a frame end arrives, which needs the sensor running again.

## Minimal reproducer

On FW89 f1e97b12 (siecamera 9304cf1), whose `siecamera_power_down` turns MCLK and the supply
off before draining:

```sh
source tmp/env.sh
python3 test/emu/uidemo.py --board el71 --name cif-gap --walk test/emu/camera.walk \
	--camera image:shapes --device siemens-el71+ov9650
grep -E 'camera: (stream|CIF drain)' build/run/cif-gap/*.log
```

The log has `camera: stream N frames ...` when the Camera closes mid-stream, and no
`CIF drain timed out`. Without FW89:

```sh
grep -n -A6 'cif_handle_source_stop\|static void cif_write_ctrl' \
	/workspace/pmb887x-emu-latest/qemu/hw/arm/pmb887x/cif.c
```

## Effect on FW89

The camera tests passed in the emulator while every close on the handset hung the CIF and left
the camera unusable until a reboot. siecamera now drains before the clock goes (fw89-camera-drain),
which the emulator cannot tell from the old order. The regression is caught by the host fakes
instead: `third_party/siecamera/tests/test_siecamera.c` and `test/host/hal/fake/test_camera.c`
model a begun frame that ends only while MCLK and the supply are on. The recovery from a CIF
that still stays busy (drained again at the next start, with the sensor clocking) is checked only
there and on a handset.
