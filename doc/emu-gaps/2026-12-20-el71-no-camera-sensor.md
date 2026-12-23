# The EL71 board has no camera sensor

- Phones: el71
- Status: open, seen in the board files of 631b8405c5

## What happens

The `siemens-el71` board has the CIF pins but no `[peripheral.CAMERA]`; only `siemens-e71`
attaches an OV9650 (I²C 0x30, supply `CIF_PD`, clock `CAM_CLKOUT`). Every sensor probe on the
EL71 gets no I²C answer (`camera: probe 9 failed -5`, `camera: probe 10 failed -5`).

## What should happen

The EL71's board attaches the sensor. The EL71 stock probes the OV9650 first on HWIDs 0x27, 0x28 and
0x2D ([../hw/camera-stock.md](../hw/camera-stock.md)), and its camera supply is GPIO 113, the
PMB8876's `CIF_PD`, as on the E71.

## Minimal reproducer

```sh
python3 test/emu/uidemo.py --board el71 --name camgap --walk test/emu/camera.walk --camera image:bars.png --keys-only
grep 'camera:' build/run/camgap/serial.log
```

## Effect on FW89

`tools/emu/emu.py` offers the variant `siemens-el71+ov9650`, which adds the E71's section unchanged;
the camera tests use it (`camera: sensor 9 OV9650, 12 MHz`). The variant goes once the emulator's
EL71 board attaches the sensor.
