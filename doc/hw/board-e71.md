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

## Backlight

The E71 doesn't have the EL71's external LM2733 boost or its EXTBOOST_EN gate.

| # | Fact | Source |
|---|---|---|
| 1 | VBOOST comes from the D1094's own DC-DC step-up: BOOST_OUT (H12) drives FET V1376 (FDFMA3N109) from BATT_DCDC through L1302, with feedback on BOOST_FB and BOOST_IFB_P/N. LED1 (M7) is SLI_LED. LED2 (J2) is unconnected. LIGHT_PWM1 (H14) is LCD_BCKLT_PWM and LIGHT_PWM2 (G13) is KPD_BCKLT_PWM. | `TD_Repair_E71 Diagram Set_R1.0.pdf` p10 (sheet13), schematic |
| 2 | The stock E71v45 switches the step-up with SUPPLY_ENABLE_2 bit 2 (VBOOST_EN). On: 0C = 07, 07 = 0D, 0C = 05, then 12 and 13 = 40, later 50. Off: PWM1 and PWM2 fade to 00, then 07 = 09. LIGHT_CONTROL (14) is written once at start (BA with the emulator's PMIC) and never during on or off. | stock E71v45, `emu.py start --device siemens-e71 --trace-io PMIC --trace-time`, 30 s of boot and fade (2026-12-14), from stock code (trace) |
| 3 | FW89 up to 19c27d3d drove the EL71 sequence (LIGHT_CONTROL LED2) on the E71, which lights nothing. The first hardware run (flash install with V_Klay) logged `screen on level=...` with no PMIC error and a dark screen. FW89 now uses the stock sequence from fact 2 on the E71. Its keypad light (PWM2) stays off. | E71 hardware run 1 (2026-12-14) |
| 4 | Not every E71 has the BC85 model tag at 0x3E000: a tester's E71 (BC85 v0300, stock firmware model record `E71` / `BENQ-SIEMENS` at 0x8FC70) has 0xFF there; the clean E71v45 backup has `E71`. fw89img accepts such a base by its model record. | tester's backup `E71_(Password_Boot)_2026-12-14_23-55-17_From_00.bin` (not committed) |
| 5 | On the tester's E71 a 16-byte buffered program (0xE9) over an A half that already held data timed out: closing a sieffs journal (`3333 0400 4c450000` at 0x393C2E0, `3333` to `0000`) logged `data: program at 0x213c2f0: timeout` twice. The two writes lost in the session before were the same kind (a directory entry next to one already in its A half, and a journal close). Whether the setup or the program timed out wasn't logged. FW89 now changes such words with single-word programs, as the stock does (nor-flash.md fact 37). | E71 hardware run 2 (2026-12-14) |

## Limits of validation

The shared ELKA bus timings, card detect polarity, backlight gate
sequence, PMIC type table and battery thresholds are provisional for
physical E71 handsets. The BSP's PMIC identification byte 0xAA selects
the unknown-type defaults. The stock temperature table matches the
supported hash. That alone does not establish battery calibration.
Host tests exercise identification, the PMIC write filter and backlight
sequences. They cannot establish electrical behavior on a handset.
