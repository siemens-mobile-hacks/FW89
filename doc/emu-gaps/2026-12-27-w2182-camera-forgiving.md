# The W2182's camera path works without steps the chip needs

Emulator: pmb887x-emu 4338c1f979, `siemens-s75`, any stock or FW89 image.

The model takes a capture that skips parts of the stock's sequence ([s75-camera.md](../hw/s75-camera.md),
"Capture") and gives the right picture. A phone gave scrambled photos and a viewfinder with single
wrong bytes for the same register writes. So a driver that works here can still fail on a phone.

| What the driver left out | Model | Phone |
|---|---|---|
| Soft reset (148 = 408) between two picture sizes | the scaler takes the new size at the start (`preview_configure` copies the registers) | the first frame has the old size; the model's own comment says that a new size takes effect with the next frame |
| SDRAM type and read timing (1A0, 1CC, 1F4, 180 bit 2) | ignored, the memory is always right | single bits wrong, more often read as 1 |
| 1B8 bit 0 | set as soon as 18C and 198 are written | not measured |
| Zoom stage in the path (13EC, C28) with lines of 1280 | works | not measured; the stock never does it |
| Ready bit for memory reads | always set | never set; the data are right all the same |
| C10 bit 0 on and off after the JPEG block's soft reset (148 bit 3), before an encode | the stream is right | data refused in two photos; the only step left out, not proven to be the cause |

Reproducer: with the viewfinder of 640 x 480 (halved) running, stop it with 820 = 0, write only the
output and scaler registers for 1280 x 1024 and start again. 139C reports bank 0 as done on both. The
model's picture is whole; the phone's has 320 x 240 new pixels in the corner.

Keeping the scaler's last configuration for the first frame of a capture without a soft reset before
it gives the phone's picture in the model too, with FW89's first driver, and leaves the stock's
photos right.

**The stock doesn't find the OV9650 behind the bridge.** `qemu/hw/sensor/ov9650/ov9650.c` advances its
register index after a write and not after a read. The stock's identification sets the index once and
reads two bytes; it wants the two halves of the id (96, 52) and gets 96 twice. With the index
advancing after reads only, the stock's camera works with this sensor in the emulator.
