# EL71 board has no camera sensor

- Phone EL71
- Emulator `/workspace/pmb887x-emu-latest/build/pmb887x-emu`, commit `dd0ab6e4fe` (camera input,
  QEMU `0831352cbc`)
- Found while moving the camera tests to the emulator's new camera model
- Status open

## Reproducer

```sh
python3 test/emu/uidemo.py --board el71 --name camgap --walk test/emu/camera.walk --camera image:bars.png --keys-only
grep 'camera:' build/run/camgap/serial.log
```

```text
camera: probe 9 failed -5
camera: probe 10 failed -5
camera: capture failed -19
```

The emulator models the PMB8876 CIF and an OV9650 sensor, but only its `siemens-e71` board
attaches the sensor (`[peripheral.CAMERA]`, I²C 0x30, power `CIF_PD`, clock `CGU:CLKOUT2`). The
`siemens-el71` board has the CIF pins but no `CAMERA` peripheral, so every sensor probe gets no
I²C answer. The EL71 stock probes the OV9650 first on HWIDs 0x27, 0x28 and 0x2D
([camera-stock.md](../hw/camera-stock.md)), and its camera supply is GPIO113, the PMB8876's
`CIF_PD`, as on the E71.

## Until the board has it

`tools/emu/emu.py` offers the board variant `siemens-el71+ov9650`, which adds the E71's
`[peripheral.CAMERA]` section unchanged. With it the viewfinder shows the `--camera` picture and
a photo is saved (`camera: sensor 9 OV9650, 12 MHz`, `OV9650 tables 0 12 1 9 19 applied`).
The variant goes once the emulator's EL71 board attaches the sensor.
