# BenQ-Siemens E71

The E71 and EL71 share the `sgold2-240x320` firmware image. Their board
descriptors select the pins, keys and audio resources at startup.

## Detection and storage

The BSP's `siemens-e71.toml` extends `include/siemens-sg2-elka.toml`.
Its PMB8876 board straps are 1101 in MOB_TYPE4 through MOB_TYPE1 order,
giving hardware ID 413. The EL71 uses 408. The E71 descriptor requires a
single 64 MiB ST die (0020:8819) and BC85 version 0300. No additional NOR
variants have been confirmed. E71 v45 has BC85 at file offset 0xC70 and
the version followed by LS at 0x1200.

The [EL71 flash map](../architecture.md#el71-flash-map) also applies to
E71 v45. Checking the volume labels 32 bytes before the end of each 256 KiB
block in the clean image gives the following runs. Offsets are relative
to the beginning of the backup.

| Offset | Volume | Blocks | Mount |
|---|---|---:|---|
| 0x2040000 | FFS_2 | 32 | /config |
| 0x2840000 | FFS_0 | 71 | /data |
| 0x3A00000 | FFS_1 | 20 | /cache |

## Display, keys and audio

The JBT6K71 panel is mounted at 180 degrees. The matrix includes MUSIC
for the app switcher, PLAY_PAUSE for playback and both volume keys.
There is no slider, PTT key or separate camera key in this BSP. The
EL71 slider input on DIF_HD instead detects FM hardware on E71.

E71 v45 uses the same mask 0801 DSP stream as EL71 at CPU address
0xA0C77414. Its own routing script starts at 0xA080A686. The length
entry at file offset 0x12D64FC gives 0x3343 words. The board overlay
pins the SHA-256 hashes of both resources. The BSP connects DSP AFE_EP
and the FM chip through the PMIC line input. This port does not implement FM.

## Limits of validation

The shared ELKA bus timings, card detect polarity, backlight gate
sequence, PMIC type table and battery thresholds are provisional for
physical E71 handsets. The BSP's PMIC identification byte 0xAA selects
the unknown-type defaults. The stock temperature table matches the
supported hash. That alone does not establish battery calibration.
Host tests exercise identification, the PMIC write filter and backlight
sequences. They cannot establish electrical behavior on a handset.
