# Camera sensors: frame timing for video

## Summary

The stock's startup tables run every EL71/E71 sensor below its datasheet's SXGA frame rate: the
OmniVision OV9650 and OV9655 with 320 dummy pixels a line (12.4 frames/s), the Micron MT9M111 with
blanking that makes a frame 69 ms (14.5 frames/s). For video and the viewfinder FW89 switches to the
datasheets' own SXGA timing (`siecamera_video_timing`, D140): at least 15 frames/s with the same
1280 x 1024 read-out, so the CIF's geometry, the field of view and the conversion stay as they are.
Stills and raw dumps go back to the stock's timing first. The exposure and the flicker filter's step
are counted in rows, so both are rescaled at each switch to keep their time.

## Sources

- [OV9650] OmniVision, *OV9650 Color CMOS SXGA (1.3 MegaPixel) CameraChip Implementation Guide*,
  version 1.1, 2004-12-07 (cdn.hackaday.io/files/274271173436768/OV9650impguide.pdf).
- [OV9650-DS] OmniVision, *OV9650 Color CMOS SXGA CameraChip* datasheet, version 1.91,
  2005-01-28 (cdn.hackaday.io/files/274271173436768/OV9650-1.pdf), register table.
- [OV9655-DS] OmniVision, *OV9655 Color CMOS SXGA (1.3 MegaPixel) OmniPixel CameraChip* datasheet,
  version 1.3, 2005-12-15 (kolegite.com/EE_library/datasheets_and_manuals/ov9655_full.pdf).
- [MT9M111-DG] Micron, *MT9M111 Developer Guide*, Rev. A 9/07
  (files.niemo.de/aptina_pdfs/MT9M111_DG_A.book.pdf).
- [MT9M111-DS] Micron, *MT9M111 SOC Megapixel Digital Image Sensor* datasheet, Rev. C 10/04,
  register descriptions.
- The stock's table values: FW89's build extracts them from the fullflash
  (`tools/re/stock_camera.py`, `gen/fw89_camera.h`); the numbers below are register values only.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | OV9650 SXGA YUV: a line is 1520 pixel times plus the dummy pixels, a frame 1050 lines; 2 PCLK a pixel; 15 frames/s at 48 MHz PCLK (12 MHz input, CLKRC 0x80, the 4x PLL). | el71 | [OV9650] 3.3.1, Table 2-2, Table 3-1, 3.4 (tROW = 2 x 1520 x tINT) | datasheet |
| 2 | OV9650 dummy pixels: EXHCH (0x2A) bits 6:4 are the MSBs, EXHCL (0x2B) the LSBs; ADVFL/ADVFH (0x2D/0x2E) add dummy lines. | el71 | [OV9650-DS] register table | datasheet |
| 3 | The stock's OV9650 tables write CLKRC 0x80, EXHCH 0x10, EXHCL 0x40: 320 dummy pixels, so a frame is 1050 x 2 x 1840 / 48 MHz = 80.5 ms (12.4 frames/s). Without them it is 66.5 ms (15.04 frames/s). | el71 | stock tables 0 and 12 (`gen/fw89_camera.h`); fact 1 | from stock code; the emulator's model gives 80.5 and 66.5 ms (verified) |
| 4 | OV9650 banding: with COM11[0] (0x3B) set the step is MBD (0x6A) rows; dummy pixels change the row time, so the step's rows must change with them to keep its time. The stock writes COM11 0x01, MBD 0x3E (62 rows of 76.7 us). FW89's video timing writes 75 (0x4B) rows of 63.3 us. | el71 | [OV9650] 3.4 "Banding Filter Value Calculation" note 3, Table 3-4; stock table 0 | datasheet; values computed |
| 5 | OV9650 exposure is AEC[15:0] rows = AECHM[5:0] (0xA1), AECH (0x10), COM1[1:0] (0x04), each row tROW. | el71 | [OV9650] 3.4 | datasheet |
| 6 | OV9650 night mode: COM11[7] = 1 lets the frame rate drop when the AGC gain passes 2x, down to COM11[6:5] (01: 1/2, 10: 1/4, 11: 1/8), adding dummy lines through ADVFH/ADVFL itself. The stock's COM11 0x01 leaves it off. | el71 | [OV9650-DS] COM11 | datasheet |
| 7 | OV9655: the same SXGA timing (tLINE = 1520 tP, 1050 lines, 15 frames/s); EXHCH (0x2A) bits 7:4 are the dummy pixel MSBs; COM11[7] and [6:5] are night mode as on the OV9650. The stock writes EXHCH 0x10, EXHCL 0x40 (320 dummy pixels) and COM11 0x0C, no manual banding; the auto banding steps BD50/BD60 (0xA2/0xA3) are left at their defaults. | e71 | [OV9655-DS] Figure 6, register table; stock E71 tables | datasheet; from stock code |
| 8 | MT9M111: no PLL, the sensor clock is CLKIN/2 at full power; a full-power row is (1288 + horizontal blanking) sensor clocks, a frame (1032 + vertical blanking) rows. The least full-power horizontal blanking is 202; the least vertical blanking R34:0[2:0]+1. | el71 | [MT9M111-DG] "Clocks and Blanking", Table 8, Table 9 | datasheet |
| 9 | MT9M111 contexts: R0xC8 (GCCR) bit 3 picks the read mode (context A R0x21, default 0x040C, skips 2x: 640 x 512; context B R0x20, full resolution), bit 1 the vertical blanking (A R0x08, B R0x06), bit 0 the horizontal (A R0x07, B R0x05). Reset selects A for everything. | el71 | [MT9M111-DG] "Preview and Snapshot Modes", Table 5; [MT9M111-DS] R200:2 | datasheet |
| 10 | The stock's MT9M111 tables write HBLANK B 0x00EC (236), VBLANK B 0x0036 (54), HBLANK A 0x0072, VBLANK A 0x0236 (566), read modes B 0x0300 and A 0x040C, CLKIN 48 MHz. With B: 1524 clocks of 41.7 ns, 63.5 us a row, 1086 rows: 69.0 ms (14.5 frames/s). A at low power has the same row time and frame time. | el71 | stock tables 0 and 13; fact 8 | from stock code; times computed |
| 11 | The stock's flicker zone-4 shutter widths (page 2 R0x57..R0x5A: 524, 629, 524, 629 rows) are 33.3 ms (4/120 s) and 40.0 ms (4/100 s) at a 63.5 us row, so the stock's row is context B's full-power one: FW89 reads 1280-wide frames, so the read mode is B. Which GCCR bits the stock sets is not known: it starts a camera-control sequencer program (page 2 R0xCC = 4, R0xCB = 1, R0xD2 = 0x7F) that the public documents do not describe. | el71 | [MT9M111-DG] "AE Zones"; stock table 1; FW89 stills on the owner's handset ([../camera.md](../camera.md)) | inference |
| 12 | MT9M111 low light: AE zones 1-24 lengthen the shutter in steps of 1/100 or 1/120 s; the zone limit R55:2 (R0x237) sets the lowest frame rate. The stock writes R0x237 0x0200 and R0x282 0x03FC, the guide's "alternate night mode": the frame rate may halve in the dark. | el71 | [MT9M111-DG] "Frame Rate and Day/Night Mode Exposure"; stock table 8 | datasheet; from stock code |
| 13 | MT9M111 exposure (R9:0 shutter width) and the zone-4 widths are in rows: a new row time changes their time unless they are rescaled. | el71 | [MT9M111-DG] "Exposure and Sensor Context Switching" | datasheet |

## FW89's video timing

| Sensor | Video (viewfinder, recording) | Frame | Stills, dumps |
|---|---|---|---|
| OV9650 | EXHCH, EXHCL 0 (EXHCH[3:0] kept); MBD x 1840/1520 (75); COM11 = (COM11 & 0x1F) \| 0xA0 (night mode, at most half the rate); AEC x 1840/1520 | 66.5 ms, 15.04 frames/s; 133 ms in the dark | the stock's values back, ADVFL/ADVFH 0, AEC x 1520/1840; the next frame skipped |
| OV9655 | EXHCH[7:4], EXHCL 0; COM11 = (COM11 & 0x1F) \| 0xA0; AEC rescaled | 66.5 ms | as the OV9650 |
| MT9M111 | HBLANK B 202, VBLANK B and A 22; zone-4 widths and R9:0 x 1524/1490 | 2 x 1490 x 1054 / 48 MHz = 65.4 ms, 15.3 frames/s; in the dark down to about half (the stock's AE limit) | the stock's values back, R9:0 x 1490/1524; the next frame skipped |

**Exposure.** A shorter frame leaves a shorter longest exposure at full frame rate: OV9650 66.5
instead of 80.5 ms (-17 %), MT9M111 65.4 instead of 69.0 ms (-5 %). In dim light the gain rises
sooner (more noise) until the sensor lowers its frame rate: night mode on the OmniVision sensors
(chosen by FW89; the stock leaves it off but runs slower), the stock's own AE zone limit on the
MT9M111. A recording's pictures carry their times, so a lower rate in the dark plays correctly.

**What is verified where.** In the emulator (OV9650 model, `siemens-el71+ov9650` and `siemens-e71`):
the dummy pixel change and the frame period (`fw89 camera-bench cif`: 66.3 ms measured, 66.5 by the
registers; `camera: stream N frames, X ms apart` at each stop), stills at the stock's timing,
recordings at 14.3-14.7 frames/s at 176 x 144. The model has no exposure, gain, night mode or
banding
([../emu-gaps/2026-12-20-ov9650-no-exposure.md](../emu-gaps/2026-12-20-ov9650-no-exposure.md)), so
the rescaled values are checked only as register values (siecamera's and FW89's host tests). The
OV9655 and the MT9M111 are not modelled: only a handset shows their frame period, the exposure after
a switch and the behaviour in the dark.

## Open questions

- Which GCCR (R0xC8) bits the stock's sequencer program 4 leaves set on the MT9M111; the video
  timing logs `context XXXX` read back at each switch.
- Whether the MT9M111 needs a restart (GCCR bit 15) for new blanking to apply cleanly; FW89 skips
  one frame after each switch instead.
