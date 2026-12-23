# The CIF stops a frame in progress although the sensor no longer clocks it

- Phones: el71 (`siemens-el71+ov9650`), e71
- Status: open, seen in the source of 631b8405c5

## What happens

In `qemu/hw/ifx/cif/cif.c`, when the sensor stops (MCLK to 0 or DVDD off), `cif_handle_source_stop`
drops the job in progress, and `cif_write_ctrl` with mode 0 (stop) and no active job clears
`is_busy` at once. CIF_STAT bit 16 (busy) reads 0 right after the stop although the frame never
ended.

## What should happen

On the owner's EL71 (MT9M111) CIF_STAT bit 16 stays set after mode 0 when the sensor's MCLK and
supply went off mid-frame, and the 500 ms drain times out
(`camera: CIF drain timed out, restart required`). The stock never reaches that state: it stops and
drains a running stream while the sensor still clocks (cancel path `A051AFC4`, still preparation
`A051AA98`) before its shutdown `A051A644` drops MCLK and power
([../hw/camera-stock.md](../hw/camera-stock.md), CIF step 4). The model should keep busy set for a
begun job until a frame end arrives, which needs the sensor running again.

## Minimal reproducer

Make `siecamera_power_down` turn MCLK and the supply off before it drains (a local edit) and run

```sh
python3 test/emu/uidemo.py --board el71 --name cif-gap --walk test/emu/camera.walk \
	--camera image:shapes --device siemens-el71+ov9650
grep -E 'camera: (stream|CIF drain)' build/run/cif-gap/*.log     # no "CIF drain timed out"
```

## Effect on FW89

The emulator can't tell the drain order from the wrong one. The host fakes catch it
(`third_party/siecamera/tests/test_siecamera.c`, `test/host/hal/fake/test_camera.c`: a begun frame
ends only while MCLK and the supply are on). The recovery from a CIF that stays busy is checked only
there and on a phone.
