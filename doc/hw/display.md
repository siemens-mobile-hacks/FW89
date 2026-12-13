# Display: DIF, DMA, panels and backlight

## Summary

Both phones drive their panel over the SGOLD2's DIF v2 as an 8-bit parallel bus on chip select
CS1: command bytes with CSREG.CD set (the CD pin low), data bytes without. Registers are written
as index then value, high byte first. Pixels are RGB565, two bytes per pixel, high byte first.
The stock firmware sends them by DMA (PL080 channel 1) in DIF-counted packets, four bytes per
word with a bit map that swaps the bytes of each 16-bit half, so it can DMA plain little-endian
RGB565 buffers. FW89 does the same (`hal/src/dif/dif.c`).

- **EL71:** JBT6K71, 240x320, mounted rotated by 180°. With the stock register values the
  upright screen is the GRAM mirrored in x only: screen (x, y) = GRAM (239 − x, y).
- **S75:** SSD1286, 132x176, upright: screen (x, y) = GRAM (x, y). On the real phone the panel
  sits behind the W2182 multimedia chip, which has to be powered, taken out of reset and put in
  bypass first ([board-s75.md](board-s75.md) facts 23–31). The emulator has no W2182.
- **Backlight (both):** the D1094 PMIC's light block. LIGHT_PWM1 sinks the display backlight,
  LIGHT_PWM2 the keypad light. LIGHT_CONTROL's LED2 output is `EXTBOOST_EN`, which enables the
  boost converter for every LED anode. The boost also needs not both VSIM1CTRL and `LED_FL_OFF`
  (GPIO 43) high.

Stock traces, unless a row says otherwise:

```sh
E="python3 tools/emu/emu.py"
$E start display-stock-el71-dif --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" \
    --trace-io 'LCD0,DIF,DMAC,GPIO' --trace-time      # 3.2 s; likewise s75
$E start display-stock-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" \
    --trace-io 'PMIC,GPIO,I2C' --trace-time           # 6 s; likewise s75
$E start display-light-el71 --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" \
    --trace-io PMIC --trace-time                      # 28 s, the backlight time-out
```

Times are emulated seconds since reset. PCs are in the EL71v45 and S75v40 fullflashes.

## Facts

### DIF set-up and bus timing

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | DIF pins in ALT0: CD (25), CS1 (26), WR (97), RD (98) with DATA high; D0 (24) plain; D1 (30), D2 (23), D3–D7 (91–95) with pull-down. DIF_VD (100) manual input. DIF_RESET1 (27) is a manual GPIO output, low = panel in reset. | el71, s75 | bsp `unit/dif-v2/lcd-transport.c` (`lcd_transport_init`); stock EL71 PC A04D1884 at 0.8366 s (same pin values) | verified (emulator) |
| 2 | Set-up: CLC RMC = 1, RUNCTRL 0, CON 0, PERREG parallel, PBCCON 0, then the timing and RUN. CSREG = CS1 \| 1x8BIT, CD added per command byte. | el71, s75 | stock EL71 PC A0609CB4 (CLC), A0609E5C (PERREG), A0609EE8 (PBCCON) at 0.968 s; S75 PC A02ACCD0, A02ACE7C, A02ACF08 at 0.922 s; bsp `lcd-transport.c` | verified (emulator) |
| 3 | TXFIFO_CFG: EL71 0x00010203 (TXBS 8 words, TXFA 4, TXFC); S75 0x00010200 (TXBS 1 word). | el71 / s75 | stock EL71 PC A0609E44; S75 PC A02ACE64 | verified (emulator) |
| 4 | Set-up timing (before the panel reset) on both: LCDTIM1 0x00030500, LCDTIM2 0x04020501. | el71, s75 | stock EL71 PC A0609F5C at 0.968 s; S75 PC A02ACF2C..A02ACF7C at 0.922 s | from stock code |
| 5 | Frame (write) timing: EL71 LCDTIM1 0x00000400, LCDTIM2 0x02000400 (also the bsp's validated write timing); S75 LCDTIM1 0x00001000, LCDTIM2 0x08010900, set right after the panel reset. FW89 uses these from the start. | el71 / s75 | stock EL71 PC A060A254, A060A294 at 1.268 s; S75 PC A02AD2C8, A02AD318 at 0.9917 s; bsp `lcd-transport.c` `LCD_WRITE_TIM*` | verified (emulator) |
| 6 | Reads (panel id, GRAM): bsp read timing LCDTIM1 0x00030F00, LCDTIM2 0x05020601; STARTLCDRD = STARTREAD \| (n − 1) << 1, one RXD read per byte when RXFFS_STAT is non-zero. The stock firmware never reads the panel on either phone (no RXD or STARTLCDRD access in the traces). | el71, s75 | bsp `lcd-transport.c` (`lcd_transport_read_data`); stock traces | verified (emulator, EL71) |
| 7 | A command or data byte: wait until STAT.BSY is clear, RUNCTRL 0, CSREG, RUNCTRL RUN, TXD = byte. The stock firmware toggles RUNCTRL around every CSREG change the same way. | el71, s75 | stock EL71 PC A060A60C..A060A628; bsp `lcd_transport_write_byte` | verified (emulator) |
| 8 | Emulator bus time: a parallel bus word takes ((ACCESSCYCLE − 1) mod 32) + 2 module clocks; FW89's full-screen update takes 15.05 ms on the EL71 (240x320) and 15.28 ms on the S75 (132x176, slower timing). Not measured on hardware. | el71, s75 | pmb887x-emu `qemu/hw/arm/pmb887x/dif_v2.c:246-254`; `test/emu/display_test.py` | verified (emulator) |

### Pixel DMA

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 9 | Pixels go out with CSREG = CS1 \| 4x8BIT (0x72) and the bit map BMREG0..5 = 358B2928, 0C4101EE, 670718A4, 7FDD737A, 56934A30, 000002F6, which maps output bits 0–7 to input bits 8–15 and 8–15 to 0–7 (and likewise in the upper half): each little-endian 16-bit pixel leaves high byte first. Commands use the identity map 14830820, 2D4920E6, 460F39AC, 5ED55272, 779B6B38, 000003FE. BMREG is written with RUNCTRL 0. | el71, s75 | stock EL71 PC A060AE30 (CSREG), A060AE44.. (BMREG) at 2.028 s; identity at PC A0608B74..A0608B9C; S75 PC A02AE2C4 | verified (emulator) |
| 10 | DMA: channel 1, source the buffer, destination DIF_TXD (0xF7108000) with destination increment; CONTROL EL71 0x9F491000 (SB 4, DB 8, 32-bit both sides, AHB2 both, SI, DI, protection 1, TC interrupt), S75 0x9F481000 (DB 1); CONFIG 0xE900 (DST_PERIPH 4 = DIF TX request, flow control MEM2PER by the peripheral, both interrupt masks), enabled after TPS_CTRL. SCU_DMARS bit 4 = 0 selects the DIF for request 4. | el71 / s75 | stock EL71 PC A04D1020..A04D1040, A04D1484; S75 PC A01CB3A8; bsp `unit/dif-v2/bus-timing.c` (`blit`), `lib/dmac.c`, `lib/gen/pmb8876_regs.h:251-254` | verified (emulator) |
| 11 | The DIF counts each packet: TPS_CTRL = words. EL71 packets are 0xFF0 words (a multiple of the 8-word burst), the last 0x690 (38400 words a frame); S75 0xFFF, 0xFFF, 0xD62 (11616 words). The next packet is started from the channel's terminal-count interrupt (VIC 37, DMAC CH1). | el71 / s75 | stock EL71 PC A060B3EC at 2.028 s; S75 PC A02AE670 at 1.8025 s; 20 TPS writes for two EL71 frames in the trace | verified (emulator) |
| 12 | With TXBS 1 word (S75) a destination burst of 4 stalls the transfer after 20 words in the emulator; DB 1, as the stock firmware uses, works. | s75 | FW89 debug run, 2026-12-06 | verified (emulator) |
| 13 | An odd last pixel can be written by the CPU: CSREG = CS1 \| 2x8BIT with the same swapping bit map, TXD = the pixel. | el71, s75 | pmb887x-emu `dif_v2.c` (BSCONF lanes); HAL suite `dif` (17321 pixels, GRAM read back) | verified (emulator) |
| 14 | DIF_ICR, DMAE and IMSC: the stock firmware writes 0xFF to each before a frame; the bsp's packet blit sets the four TX requests in both DMAE and IMSC (0xF0) and clears ERRIRQSS. FW89 did only DMAE until the first hardware run; since then it sets IMSC and clears the errors like the bsp (fact 44). The DIF's own VIC line stays disabled. | el71, s75 | stock EL71 PC A05486A0, A060A748, A0548678; bsp `unit/dif-v2/bus-timing.c` (`configure_dif`, lines 117-125) | verified (emulator) |
| 15 | After every S75 frame the stock firmware writes one word, 0x00000001, with CSREG = CD \| CS2 \| 4x8BIT (0x75), then goes back to CS1. CS2 is the W2182's chip select ([board-s75.md](board-s75.md) fact 26), so this is a W2182 command. FW89 doesn't send it. | s75 | stock S75 PC A02AE600, A02AE610 at 1.8407 s | from stock code |

### Converting on the DIF, memory-to-memory DMA (spike S-display-path)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 50 | The bit map is a full crossbar: each of the 32 output bits has its own 5-bit selector of any input bit, six to a register at shifts 0, 5, 10, 16, 21, 26 (BMREG5 holds outputs 30–31). With TXFA 4 (one 32-bit word per TXD write), BSCONF n×8 sends the low n bytes of the mapped word, output bits 0–7 first. CD (command level) bypasses the map. | el71, s75 | bsp hardware tests `unit/dif-v2/dif-v2.c` "BMREG full 32x32 matrix" and "BSCONF loopback"; pmb887x-emu `dif_v2.c` `dif_update_mux`/`dif_mux` (lines 558–573, 1287–1332) and the TX pass (964–1050) | verified (bsp hardware test; emulator) |
| 51 | So ARGB8888 (0xAARRGGBB, one word a pixel) goes out as RGB565, high byte first, with CSREG = CS1 \| 2x8BIT and BMREG0..5 = 56933DCD, 18A40EF6, 460C2D47, 5ED55272, 779B6B38, 000003FE: output bits 0–7 take input bits 13, 14, 15, 19, 20, 21, 22, 23 (G2–G0, R7–R3) and 8–15 take 3–7, 10–12 (B7–B3, G5–G3). The result equals the CPU's truncating conversion (javad's). FW89's own use of documented hardware: `hal_dif_write_argb_async()`; the DMA reads 4 bytes a pixel instead of 2. | el71, s75 | HAL suite `dif` "argb" (GRAM read back on the EL71 equals the CPU's), `fw89 gfx-argb` screenshots equal (`test/emu/gfx_stats.py`); the map's table `bm_argb565` in `hal/src/dif/dif.c` | verified (emulator) |
| 52 | The DIF also has a colour matrix: COEFF_REG1..3 (DIF + 0x3C, 0x40, 0x44) and OFFSET (+0x48), signed 10-bit fields in Q7; per output byte out = Σ coeff × (in_byte − offset) >> 7, clamped to 0..255. It is enabled per word by GRACMD (CSREG bit 7, or TXD bit 24 when PERREG.INBAND) and runs before the bit map. | el71, s75 | bsp `lib/gen/pmb8876_regs.h` (DIF COEFF/OFFSET), hardware test `unit/dif-v2/lcd.c` "firmware BT.601 VUY red" (gives FE 00 00 in GRAM); pmb887x-emu `dif_v2.c` | verified (bsp hardware test) |
| 53 | **The stock EL71 converts YUV on the DIF.** The routine at A060AEC4 (v45; called from the JBT6K71 and L5F30539 rectangle writers at A077E77C and A0780FAC when the source is YUV, and from A0780550) writes COEFF_REG3 = 095000CC, COEFF_REG2 = 095F3B98, COEFF_REG1 = 09540800, OFFSET = 01020080 (literals at A060B254..A060B260): 1.164, 1.596, −0.813 / −0.391, 2.018 with offsets 16 and 128, BT.601 video levels for V, U, Y bytes. It sets PERREG.INBAND, CSREG BSCONF 3x8 and a bit map (A060B374: 56934A30, 2D4922F6, 040F39AC, 1CC51062, 779B6B38, 3FE) and sizes rows at 4 bytes a pixel: the CPU packs one VUY word per pixel. The whole path, traced: facts 58–66. | el71 | stock EL71 v45 (Ghidra /es89/EL71), the addresses named | from stock code; trace (facts 58–66) |
| 54 | PL080 memory-to-memory: flow control 0 (MEM2MEM) needs no request line; transfer size is 12 bits (4095 items an LLI); an LLI is {source, destination, next, control}, and a 2D copy is one LLI a row. Bursts 1–256 and 8/16/32-bit widths work on both sides, unaligned addresses too; fill = source increment off. The second AHB master exists (PERIPH_ID3 bit 3; the stock DIF DMA uses AHB2 on both sides, fact 10). | el71, s75 | bsp hardware test unit `dmac` (`unit/dmac/test.c`, channel 7); bsp `lib/dmac.c` | verified (bsp hardware test) |
| 55 | Channels: FW89 uses 0 (MMCI) and 1 (DIF); 2–7 are free on every board. `hal/dma` takes channel 2 (VIC 38) with AHB1 on both sides, bursts of 4, 32-bit when rows and strides allow, else 16-bit. The boot stops all eight channels. | el71, s75 | `hal/src/dma/dma.c`, `hal/src/boot/boot.c`; HAL suite `dma` | verified (emulator) |
| 56 | Caches: SDRAM and SRAM are write-back cached (MMU section WB). Before a DMA the source and the destination are cleaned (a dirty destination line evicted later would overwrite the DMA's data); after it the destination's whole lines are invalidated and its partial first and last lines are rewritten by the CPU (`platform/display/blit.c`). | el71, s75 | `os/nuttx` MMU set-up; ARM926EJ-S TRM (write-back D-cache) | from code |
| 57 | The emulator runs a memory-to-memory transfer (and its LLIs) to completion at once, at the current virtual time: no bus time, no contention with the CPU or the DIF's channel. It refuses AHB2-to-AHB2 memory transfers without the second master. DIF time is per byte (fact 8), so a 4-byte ARGB pixel sent as 2x8 costs the same bus time as RGB565. DMA's gains measured in the emulator are upper bounds. | el71, s75 | pmb887x-emu `dmac.c` (lines 308–377, 855–954), `dif_v2.c` (`dif_occupy_tx_bus`) | verified (emulator) |

### The stock's YUV path (task YUV on the DIF)

Trace T-YUV-EL71: the stock EL71 v45 playing a 176 × 144, 15 frames/s MPEG-4 Simple Profile 3GP
(no sound) from the card in its media player (My stuff, card tab, the file), `--trace-io
DIF,DMAC,LCD0 --trace-time`, 2026-12-12; playback from 32.3 s to 44.4 s. T-YUV-S75: the same with
the stock S75 v40. The key script is in the spike report (doc/spikes/S-display-path.md, "YUV on
the DIF").

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 58 | **The feature is the media player's video.** During playback A060AEC4 runs 182 times (32.33–44.43 s), once a frame, always from the JBT6K71 rectangle writer (LR A077E780), and PERREG.INBAND is set exactly those 182 times; outside playback neither happens. All three callers of A060AEC4 pass 1 to the bit-map routine A060B374 (A077E778, A0780548, A0780FA8). The camera's viewfinder was not traced. | el71 | T-YUV-EL71; Ghidra /es89/EL71 at the addresses named | verified (trace) |
| 59 | Per frame, with the bus idle: RUNCTRL 0; CSREG 0x52 (CS1, BSCONF 3x8); PERREG 0x03 (INBAND); COEFF_REG3, 2, 1 and OFFSET as in fact 53; BMREG0..5 = 56934A30, 2D4922F6, 040F39AC, 1CC51062, 779B6B38, 000003FE; RUNCTRL RUN; ICR, DMAE, IMSC = FF; the pixel DMA. Afterwards PERREG goes back to 0x01 (A060A218, A0608B40). A060B374 with argument 0 would write 5ED55272, 358B2A30, 0C4921EE, 040718A4, 56934A30, 000002F6 instead (each colour byte rotated by two bits); the YUV path never does. | el71 | T-YUV-EL71 at 32.3268 s (PCs A060AED0..A060AF30, A060B38C..A060B3E0); literals A060B43C..A060B45C, A060B24C, A060B250 | verified (trace) |
| 60 | The map of fact 59 sends output byte 0 from input bits 16–23, byte 1 from 8–15, byte 2 from 0–7. The matrix's rows are its output bytes (COEFF_REG1 → byte 0, REG2 → byte 1, REG3 → byte 2) and its columns the input bytes; with V, U, Y in input bytes 0, 1, 2, the stock's values give B in byte 0, G in byte 1 and R in byte 2 (0x00RRGGBB). So the panel gets R, G, B as three 8-bit bus words a pixel. | el71 | fact 53's values decoded; pmb887x-emu `dif_v2.c` `dif_convert_color` (lines 575–601) | from stock code |
| 61 | **Each pixel is one 32-bit word with its own control byte** (PERREG.INBAND: bits 24–31 are GRACMD, the format and the chip selects, fact 52): 0x8D = CS1, 3x8, GRACMD for video pixels; 0x8C = CS1, 3x8 without the matrix, plain RGB in bytes 2..0. The first two frames after the player opened were 240 × 320 words of 0x8C (black); every video frame after them was 240 × 196 words of 0x8D. In-band control lets one buffer mix converted and plain pixels. | el71 | T-YUV-EL71: TXD words written by the DMA (182 frames: 2 211 840 traced words 0x8D…, 38 912 0x8C…) | verified (trace) |
| 62 | **The CPU's part: scaling and packing.** A0618C74 takes a planar I420 picture in one buffer (base, width, height: U at base + w·h, V at base + 5/4·w·h) and calls one of the packers A060C6C4, A060C944, A060CDFC (chosen by two flags of the descriptor, at +0x38 and +0x39; rotation or mirroring variants, not followed). A060C6C4 writes per pixel 0x8D000000 \| Y << 16 \| U << 8 \| V, the chroma of a 2 × 2 block repeated (no interpolation), and scales by nearest neighbour with a repeat count per source column and per source row (0 drops it, 1–4 repeat it; tables at the pointers A060CDF8, A060CDF0); repeated rows are copied as packed words (A07FB8C4..A07FBB1C). The EL71 v45 has 81 `ORR #0x8D000000` instructions, all in such packers (A060C6C4..A06194D0, A0806B48). A0618C74 also keeps the minimum, maximum and average time of each conversion (A8EA92A0..A8EA92AC). | el71 | Ghidra /es89/EL71, the addresses named; scan of EL71v45.bin | from stock code |
| 63 | **The panel switches to 18-bit colour for it.** The JBT6K71 writer (A077E438) dispatches on a pixel type per display client: 4 = RGB565 (0x1E0 bytes a row), 5 = 4-byte RGB (A060AE78), 9 = YUV (0x3C0 bytes a row, A060AEC4). For 5 and 9 it writes ENTRY_MODE (0003) = E120 (DFM 3 and TRI: three transfers a pixel) and DISPLAY_MODE_1 (0007) = 0004 (COL off); for RGB565 it writes 0120 and 4004 again. Rectangles are whole rows (HSA 0, HEA EF, start x EF); the video's were VSA 0x38 to VEA 0xFB (rows 56–251), the status bar and title above and the soft keys below sent separately as RGB565. | el71 | T-YUV-EL71 LCD0 writes at 32.3718 s and 32.4327 s; Ghidra A077E438 | verified (trace) |
| 64 | DMA: channel **2** (CH_CONFIG2 E900, CONTROL 9F491000 as fact 10), packets of 0xFF0 words and a last of 0x870: 47 040 words a 240 × 196 frame. Emulated DIF time 1.177 ms a packet, 0.29 µs a pixel at three bus bytes: 13.6 ms a frame, where RGB565 for the same rows takes two bytes a pixel (about 9 ms). | el71 | T-YUV-EL71 32.4340–32.4479 s (TPS writes at PC A060B3EC, sources at PC A0547834) | verified (emulator) |
| 65 | **The S75 and the S68 don't use the matrix.** Neither S75 v40 nor S68 v52 contains the four matrix words, and each has one stray `ORR #0x8D000000` against the EL71's 81. In the emulator the stock S75 opens the same clip and shows a black picture box: no COEFF or PERREG.INBAND write, only RGB565 (CS1, 4x8) and W2182 (CS2) DIF traffic. S75 v40 carries ATI's AHI library with an MPEG-4 module (`…/ahibase/src/ahipm4.cpp`, string near A03875A0), so its video most likely goes through the W2182, which the emulator doesn't model ([../emu-gaps/2026-12-06-s75-w2182-missing.md](../emu-gaps/2026-12-06-s75-w2182-missing.md)) (inference). The DIF and its matrix are the SGOLD2's own (fact 52), so FW89 can use them on every board. | s75, s68 | scan of S75v40lg1.bin and S68v52.bin; T-YUV-S75; Ghidra /fw89-w2182b/S75v40 | verified (scan, trace); W2182 video: inference |
| 66 | Both enables of the matrix are covered by the bsp's hardware tests: CSREG.GRACMD for every word sent in that mode (`unit/dif-v2/dif-v2.c` "GRACMD and CD color matrix gating", "YUV to RGB matrix") and the in-band GRACMD per word (`dif-v2.c` "3x8 converted", `lcd.c` "firmware BT.601 VUY red"). The emulator models both: per output byte Σ coeff × (in − offset), an arithmetic shift right by 7 (so rounded down), clamped to 0..255, on each 32-bit lane before the bit map. | el71, s75 | bsp tests named; pmb887x-emu `dif_v2.c` (lines 575–601, 964–1050) | verified (bsp hardware test; emulator) |
| 67 | **FW89's use (prototype *yuv*):** one word a pixel, 0x00YYUUVV (V, U, Y in bytes 0–2 as the stock's), sent with CSREG = CS1 \| BSCONF 2x8 \| GRACMD (no INBAND), the stock's COEFF_REG1..3 and OFFSET (fact 53) and FW89's RGB565 map (fact 51): the matrix's 0x00RRGGBB leaves as RGB565, high byte first. The panel stays in its 16-bit mode, so no panel command changes and the bus time a pixel is RGB565's (2 bytes, against the stock's 3 at 18 bits), on every board's panel path. The bus is idle when the registers are written (RUNCTRL 0 first, as the stock); the end of the transfer restores CS1 \| 1x8 and the identity map, which clears GRACMD. The matrix rounds down (fact 66) where FW89's CPU tables round to nearest: over every video-level Y, U, V, 81.9 % give the same RGB565, the rest differ by one step in one or more channels, never more. | el71, s75 | `hal_dif_write_vuy_async` (`hal/src/dif/dif.c`); HAL suite `dif` "vuy" (the JBT6K71's GRAM read back equals the model of the matrix, black 108080 → 0000, white EB8080 → FFFF); host test `video.vuy` | verified (emulator) |

### EL71: JBT6K71

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 16 | Reset: the stock firmware holds DIF_RESET1 low 68 ms (1.2683–1.3363 s) and sends the first command 124 ms after release; the bsp uses 10 ms low and 110 ms settle (`reset_settle_ms`). FW89 uses the bsp's. | el71 | stock PC A04D1B98; bsp `lcd-transport.c` (`lcd_transport_reset_controller`), `unit/lcd/jbt6k71.c` | verified (emulator) |
| 17 | Init (register = value, 16-bit index and value): three 2-byte commands 0x0000 about 1 ms (stock 4.6 ms) apart; 05FF = 0000; interface sync (4 zero data bytes with CD held at command level, RD high, by GPIO); 001D = 0005; 1 ms; 0000 = 0001, 0001 = 0027, 0002 = 0200, 0003 = 0120, 0007 = 4004, 000D = 0011, 0012 = 0303, 0013 = 0102, 001C = 0000, 0102 = 00F6, 0103 = 0007, 0105 = 0111, 0300 = 0200, 0301 = 0002, 0302 = 0000, 0303 = 0300, 0304 = 0700, 0305 = 0070, 0402 = 0000, 0403 = 013F, 0406 = 0000, 0407 = 00EF, 0408 = 0000, 0409 = 013F, 0200 = 00EF, 0201 = 0000; 0100 = C010; 30 ms (stock 88 ms); 0101 = 0001; 0100 = F7FE. | el71 | bsp `unit/lcd/jbt6k71.c` (`jbt_initialize`); stock writes at 1.4747–1.5670 s (table and C010, 0101) and 2.0659–2.0702 s (second pass ending in F7FE) | verified (emulator) |
| 18 | Device code: after the command 0x0000 the panel reads back 71 14, repeated (8 bytes read). | el71 | bsp `jbt6k71.c` (`jbt_probe`); pmb887x-emu `qemu/hw/lcd/jbt6k71/jbt6k71.c` (`jbt6k71_on_read`) | verified (emulator) |
| 19 | GRAM: window HSA 0406, HEA 0407, VSA 0408, VEA 0409; address counter 0200 (x), 0201 (y); data 0202. ENTRY_MODE 0003: HWM bit 8, ID0 bit 4 (x counter runs up), ID1 bit 5 (y up), AM bit 3. A GRAM read returns one dummy pixel first. | el71 | bsp `lib/gen/peripheral/lcd/JBT6K71.h`; pmb887x-emu `jbt6k71.c` | verified (emulator) |
| 20 | Orientation: the stock firmware writes ENTRY_MODE 0120 (x counter down, y up), window 0..EF x 0..13F and starts every frame at x = EF, y = 0, with DISPLAY_CONTROL UD (bit 11) = 0 (C010, F7FE). The emulator board has rotation 180 and turns UD = 0 into a vertical flip, so the result is upright: screen (x, y) = GRAM (239 − x, y). FW89 maps a window x1..x2 to HSA = 239 − x2, HEA = 239 − x1, start x = 239 − x1, ID0 = 0. | el71 | stock writes at 2.028 s; pmb887x-emu `jbt6k71.c` (`lcd_set_transform(lcd, ss, !ud)`), bsp `siemens-el71.toml` (rotation = 180); display-test golden | verified (emulator) |
| 21 | Colour order: RGB, no BGR bit (ENTRY_MODE bit 12 = 0): pure red, green and blue bars show as such. | el71 | `test/emu/el71/goldens/display-test.png` | verified (emulator) |

### S75: SSD1286

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 22 | Reset: the stock firmware drives DIF_RESET1 low at 0.978 s and high at 0.9917 s (13.8 ms) and sends the first command at 1.105 s. On the real board DIF_RESET1 goes only to a test pad; the panel's reset comes from the W2182 ([board-s75.md](board-s75.md) facts 24, 28). | s75 | stock writes to GPIO 27; board-s75.md | from stock code |
| 23 | Init (8-bit index, 16-bit value): 00 = 0001, 10 = 1F92, 11 = 0014, 00 = 0001, 10 = 1F92, 11 = 0014, 28 = 0006, 02 = 0000, 12 = 040B, 03 = 6830, 01 = 31AF; then the stock firmware writes 69696 bytes of 0xFF into the GRAM (41 ms); then 07 = 0033, 44 = 8300, 45 = AF00, 2C = 3000, 2D = 310F. FW89 waits 40 ms instead of the white fill and clears to black afterwards. | s75 | stock writes at 1.105–1.1465 s; bsp `unit/lcd/ssd1286.c` (`ssd1286_initialize`) | verified (emulator) |
| 24 | ENTRY_MODE 03 = 6830: DFM = 3 (65k colours, two transfers a pixel), bit 11, ID = 3 (both counters up), AM = 0. Window: 44 = (end << 8) \| start in x, 45 likewise in y; address 21 = (y << 8) \| x; data 22. Per frame the stock firmware writes 03, 44, 45, 21 and 22. | s75 | stock writes at 1.80 s; bsp `lib/gen/peripheral/lcd/SSD1286.h` | verified (emulator) |
| 25 | Orientation and colour order: with the stock values the picture is upright and RGB (pure bars as such). The emulator ignores DRIVER_OUTPUT's RL and TB bits (`lcd_set_transform(false, false)`), so only the stock values are known to be right. | s75 | pmb887x-emu `qemu/hw/lcd/ssd1286/ssd1286.c`; `test/emu/s75/goldens/display-test.png` | verified (emulator) |
| 26 | The bsp reads R00 for the device code 12 86 (validated on the CX75 through an S1D13732). The emulator's SSD1286 has no read: R00 reads 0. On the owner's S75 FW89's read also gave 0x0000 (first hardware run, fact 43). The stock S75 never reads the panel (fact 6), so FW89 no longer reads it on the S75. | s75 | bsp `ssd1286.c` (`ssd1286_probe`); [../emu-gaps/2026-12-06-ssd1286-no-id-read.md](../emu-gaps/2026-12-06-ssd1286-no-id-read.md); [s75-hardware-run-1.md](s75-hardware-run-1.md) | verified (emulator and hardware: reads 0) |
| 27 | The bsp's `ssd1286.c` puts RL at bit 7 and TB at bit 8 of register 01; the generated `SSD1286.h` has RL at bit 8 and TB at bit 9. One of them is wrong; FW89 writes the stock value 31AF and uses neither. | s75 | bsp `unit/lcd/ssd1286.c`, `lib/gen/peripheral/lcd/SSD1286.h` | from code |

### S75: panel detection

Static reading of the S75 v40 and v47 fullflashes (the owner's phone runs v47) and emulator
traces of both (`--trace-io GPIO`). v47 addresses unless marked.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 39 | The stock S75 has a table of four panel drivers, 0x60 bytes each: index, a code byte, a name and function pointers (init at +0x30, reset at +0x28): 0 = "ALPS_SOLOMON_SSD1286" (code 0x31), 1 = "SHARP_SHARP_LR38826A" (0x30), 2 = "PHILIPS_PHILIPS_PCF8882" (0x32), 3 = "EPSON_L2F50333T" (0x3B). A second group of four (A041CA90) has "SHARP_DIALOG_DA8934A" (0x3A) at 0–2 and the Epson at 3; when it is used isn't traced. The display functions dispatch on the panel index byte (state A8D4AF2C + 3). | s75 | v47 table A041C910, dispatchers A02B0600–A02B0864; v40 table A041D158 | from stock code |
| 40 | **Detection**, after the W2182 bypass and the DIF set-up, before the panel reset: DIF_CS1 (26) becomes a manual input without pull, DIF_CD (25) and DIF_D0 (24) manual outputs, both low; about 18 ms later CS1 is read (a); CD high, wait, read (b); CD low and D0 high, wait, read (c); then CS1 and CD back to ALT0 and D0 to ALT0 with a pull-up. Decision: a = 0 and b = 1 → LR38826A; a = 0, b = 0, c = 1 → PCF8882; a = b = c = 1 → SSD1286; anything else logs "Unknown display detected" and uses the SSD1286. The routine also drives GPIO 58 (MMC_VCC_EN) low. Reading: on an SSD1286 module CS1 stays high, on the other two it follows CD or D0 (inference). | s75 | v47 A020B8DC–A020B9F4 (sets the index at A020B898), pin helpers A02AF270 (mode), A02AF7BC (write), A02AF8D8 (read), delay A00996D8(4); v40 A0209AA8; emulator traces v47 0.948–1.001 s, v40 from 0.925 s | from stock code |
| 41 | Detection runs only for PCB types 0x20 and 0x25; type 0x2E gets the Epson (index 3) without it; other types log "PCB type unknown" and get index 0. The PCB type is 0x20 + (the halfword at A8E91FC0 & 0xF), stored at A8D19870 + 0x28. The S75 with hardware ID 400 (FW89's board, and the owner's phone) is type 0x20. | s75 | v47 A0245E2C–A0245E70, A0245ECC; v40 A0244030 | from stock code |
| 42 | The other panels' stock code: LR38826A reset = logical pin 0x0D low, 3 ticks, high (as the SSD1286), init calls A02AEB20(0), A02B0248, A031ACE4, A031AB74(0), not decoded further; PCF8882 reset = pin 0x0D low, 1 tick, high, init = A02B0248, command 0x29, command 0x3A, data 0x05. FW89 has drivers for neither. | s75 | v47 table entries of fact 39 | from stock code (partial) |
| 43 | **First hardware run** (owner's S75 v47, RAM boot): `display: ssd1286 id 0x0000, expected 0x1286` then `fw89_main: ui -110`, nothing on the screen, no backlight. −110 is −ETIMEDOUT from `hal_dif_write_pixels()` (DMA completion not seen within 1 s) in `display_init()`'s first clear. The panel init before it went out by CPU, each byte waiting for the bus to go idle, and none failed, so the DIF itself ran; the DMA request, flow control or interrupt side didn't finish. The backlight stays off because `display_init()` stops before the UI switches it on. | s75 | owner's log 2026-12-06 ([s75-hardware-run-1.md](s75-hardware-run-1.md)); `hal/src/dif/dif.c` | verified (hardware: log); gone with IMSC set (fact 45) |
| 44 | FW89 after the first run: on the S75 the strap of fact 40 is read (`hal_dif_panel_strap()`, 20 ms per step) and logged as `display: panel strap abc: <panel>`; LR38826A and PCF8882 are refused with −ENODEV; unknown takes the SSD1286 as in stock. The panel id isn't read on the S75. hal/dif sets IMSC (fact 14) and, on a DMA timeout, logs the DMA channel, DMAC and DIF status registers (`dif: DMA timeout: …`). The emulator reads the strap as 000 ([../emu-gaps/2026-12-06-s75-panel-strap.md](../emu-gaps/2026-12-06-s75-panel-strap.md)). | s75 | `platform/display/display.c`, `panel_detect.c`, `hal/src/dif/dif.c`; `test/emu/display_test.py`; HAL suite `dif` | verified (emulator) |
| 45 | **Run 6** (owner's S75 v47, FW89 6b60ab3): `display: panel strap 000: unknown, ssd1286 as in stock`, `display: ssd1286 132x176`, `fw89_main: ui 0`, no `dif: DMA timeout`. So with IMSC set (fact 44) the pixel DMA finishes on hardware: the −110 of fact 43 is gone. The screen was **plain white** with the backlight on, and the camera flash LED came on with the backlight ([board-s75.md](board-s75.md) facts 45–47). White is what an LCD shows with its backlight on and no image, which fits pixel data that doesn't reach the panel or a panel that was never reset and set up. On the S75 every panel line, including its reset `DISP_RESET1`, is a W2182 output ([board-s75.md](board-s75.md) fact 28), and FW89 doesn't do the stock's W2182 register set-up (facts 30, 31). The strap's 000 is read through the same W2182 and says nothing about the panel yet (inference). Since then the S75's RAM boot leaves the W2182 unpowered and the display off ([../ramboot.md](../ramboot.md)). | s75 | owner's report via the coordinator ([s75-hardware-run-1.md](s75-hardware-run-1.md)) | verified (hardware: log, DMA); white screen cause: inference |

### S75: W2182

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 28 | Early pin set-up (0.133 s): CIF_HSYNC (87, `DIF_BYPASS`) output high, CLKOUT2 (89, `DIF_RESET`) output low, MM_INT0 (90) input, MM_EN (112) output low. | s75 | stock S75 PC A01CBADC | from stock code |
| 29 | Power-up (0.8377 s): 89, 112 and 87 low; then 112 (MM_EN) high; 15.5 ms later 89 high (W2182 out of reset, 0.8533 s). | s75 | stock S75 PC A01CBF00 | from stock code |
| 30 | Then (0.8718 s) MM_INT0 (90) ALT1 input, MM_INT1 (63) ALT2 input, 87 low; the CIF and DIF data pins switch to ALT2 (the W2182 host bus) and the firmware accesses the W2182 through the MMICIF/EBU CS6 window (0xFA000000, 0xFA0F0000, about 0.890 s). At 0.9245 s 87 goes high and the DIF pins return to ALT0. So DIF_BYPASS high most likely selects bypass (an open question in board-s75.md). | s75 | stock S75 PC A01CBBEC, A01CBF00; earlier trace with EBU and MMICIF | from stock code |
| 31 | FW89's S75 step (`hal/src/dif/w2182.c`): 89, 112, 87 low; 112 high; 16 ms; 89 high; 70 ms; 87 high. The W2182 register writes of fact 30 and the per-frame CS2 command (fact 15) are not reproduced. On hardware this is **not enough**: the screen stayed white and the W2182 lit the flash LED (fact 45, [board-s75.md](board-s75.md) fact 47). RAM-boot builds skip the step and return −ENODEV until the register set-up is reproduced. Replaced by the W2182 GPIO set-up and the boost gate (D46, [w2182.md](w2182.md) "Sequence"); the stock's display path through the chip is [w2182.md](w2182.md) facts 18-23. | s75 | this file; [../emu-gaps/2026-12-06-s75-w2182-missing.md](../emu-gaps/2026-12-06-s75-w2182-missing.md) | verified (hardware: not enough) |
| 46 | The register set-up can't be traced in the emulator: there the stock S75 firmware (v40) sets up the MMICIF (0xF8000000, CLC 0x00010102, CONFIG 1, TRANSFER_CONFIG 0x0400090A, …; PC A02AEAA4–A02AEB34 at 0.8378 s), writes 0x0000 to 0xFA0F0000 and 0x00010000 to 0xFA000000, then reads 0xFA0F0000 18557 times (PC A02AF1F4), gets 0 and stops talking to the W2182. The writes that follow on a real phone have to come from the stock code. | s75 | stock S75 v40 in the emulator, `--trace-io GPIO,EBU,MMICIF`, 2026-12-06 | from stock code (trace) |
| 47 | **EL71 hardware run 1** (owner's EL71, RAM boot): `display: jbt6k71 id 0x0000, expected 0x7114`, then the UI on a working display. The panel works; FW89's id read (bsp timing of fact 6, the probe of fact 18) returns 0 on hardware. The stock never reads the panel, so the read path is unproven on hardware; why it gives 0 is open. | el71 | owner's report via the coordinator ([el71-hardware-run-1.md](el71-hardware-run-1.md)) | verified (hardware: log, display works) |
| 48 | **With the W2182 answering, the S75's panel path is the chip's** ([w2182.md](w2182.md) facts 37-43): the strap of fact 40 is read through the chip's register 0x490 (w2182.md fact 38), not on the SGOLD2's DIF pins, which on this board are the chip's host-interface inputs, so FW89's `panel strap 000` of fact 45 says nothing about the module; the panel's reset is a chip pin (w2182.md fact 39); the panel's set-up goes through the DIF in the chip's pin bypass (GPIO 87 high, CLK32 off, DIF pins ALT0; w2182.md fact 40). Fact 31's FW89 step and fact 30's reading of 87 high as "bypass" are borne out; what was missing were the chip's power-up with CLK32, the strap and the reset release. Since 2026-12-10 FW89 does those (`hal/src/dif/w2182.c`) and `hal_dif_panel_strap()` returns the chip-side result. | s75 | w2182.md facts 37-43 | from stock code + trace |

### Backlight

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 32 | PMIC light registers (D1094, I2C 0x31): LIGHT_ENABLE 0x0C (LED1/2/3_EN bits 0–2), LIGHT_PWM1 0x12 and LIGHT_PWM2 0x13 (level 0–80, bits 6:0), LIGHT_CONTROL 0x14 (LED1_EN bit 1, LED2_EN bit 2, PWM1_EN bit 3, PWM2_EN bit 4, MASTER_EN bit 5). | el71, s75 | bsp `lib/gen/peripheral/pmic/D1094XX.h` | from code |
| 33 | Light init: LIGHT_ENABLE = 07, LIGHT_CONTROL = 3A (S75 also PWM1 = PWM2 = 00 between them). | el71, s75 | stock EL71 0.2704 s, S75 0.1877 s | from stock code |
| 34 | On: PWM1 = level, LIGHT_ENABLE = 07, LIGHT_CONTROL = 3E (adds LED2 = EXTBOOST_EN), LIGHT_ENABLE = 05, PWM2 = level (keypad). Stock level 0x40; the S75 dims to 0x28 0.2 s later. | el71, s75 | stock EL71 2.1004–2.1078 s, S75 1.8349–2.0481 s | from stock code |
| 35 | Off (backlight time-out): PWM1 and PWM2 fade by about 1 every 27.7 ms to 0, then LIGHT_CONTROL = 3A (boost off), PWM1 = PWM2 = 0. | el71, s75 | stock EL71 23.13–25.46 s, S75 21.82–23.26 s | from stock code |
| 36 | LIGHT_PWM1 sinks the display backlight `LIGHT_DISP` (on the EL71 also the slider-top keypad light), LIGHT_PWM2 the keypad light `LIGHT_KP`. | el71, s75 | [board-el71.md](board-el71.md) fact 48, [board-s75.md](board-s75.md) fact 36 | schematic |
| 37 | Boost gate: `BOOST_EN` = NOT(VSIM1CTRL AND LED_FL_OFF) AND EXTBOOST_EN. The stock firmware puts GPIO 43 (LED_FL_OFF) in ALT0 (TPU T_OUT0) at level low. FW89 makes it a manual GPIO output, low, so the boost doesn't depend on the TPU. The boost also feeds the camera flash LED: on the EL71 FW89 first puts its switches and the slider LED's in the stock's rest state ([board-el71.md](board-el71.md) fact 63); on the S75 its switch is the W2182's GPIO3, and the boost starts only after FW89 read GPIO3 back as an output driven low (D46, [w2182.md](w2182.md) "Sequence"; [board-s75.md](board-s75.md) facts 45–47). | el71, s75 | board-el71.md facts 49–50, board-s75.md fact 37; stock EL71 PC A04D1884 at 1.262 s, S75 at 1.099 s | from stock code |
| 38 | The emulator keeps the light registers but shows no brightness change. FW89's display-test switches the backlight on, off and on; the PMIC trace shows the writes of facts 34–35 (without the fade and PWM2). | el71, s75 | `test/emu/display_test.py`; [../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md) | verified (trace) |
| 49 | **On after the time-out:** a key on the dark screen gives fact 34's whole sequence again, not only the level: EL71 PWM1 = 40, LIGHT_ENABLE = 07, LIGHT_CONTROL = 3E, LIGHT_ENABLE = 05, PWM2 = 40 (30.2157–30.2214 s, after fact 35's off ending 25.4585 s); S75 the same with 28 (25.4908–25.5000 s, off ending 23.2569 s). No light write between the off and the key. FW89 writes the same after every off and after any failed light write (`hal_light_display()`). | el71, s75 | stock EL71 v45 and S75 v40 in the emulator, `--trace-io PMIC --trace-time`, DOWN pressed after the off (2026-12-11) | verified (trace) |

## Sequence

FW89's bring-up (`platform/display/display.c`, `display_init`):

1. S75 only: VBOOST off and read back (`hal_light_boost_off()`, [w2182.md](w2182.md) fact 50),
   then `hal_w2182_hold_flash_off()` ([w2182.md](w2182.md), "Sequence"; D46). If GPIO3 isn't
   read back held low the chip is powered down, the backlight can't start, and RAM boot stops
   here with −ENODEV; flash builds go on as the stock does without the chip (fact 30).
2. DIF pins and set-up with the board's frame timing (facts 1–5); DMA channel 1 and its interrupt
   (facts 10–11).
3. PMIC light init: VBOOST off and read back first, then LED_FL_OFF low (facts 33, 37);
   backlight off.
4. S75 only: the panel strap (facts 40, 44); a panel without a driver stops here.
5. Panel: reset, init sequence (facts 16–17 or 22–23), address mode.
6. EL71 only: panel id read, logged only. The stock firmware never reads it (fact 6); on the S75
   FW89 doesn't either (fact 26).
7. Clear the whole screen to black by DMA.

A frame or a partial area: window and address counter, the GRAM command, then the pixels by DMA
in packets (facts 9–13).

## Open questions

- Panel sleep: `display_sleep()` uses the JBT6K71's MODE (001D) STB bit and the SSD1286's
  POWER_1 SLP bit after switching the display off. Neither sequence is from the stock firmware
  or a validated bsp test, and the emulator doesn't model either.
- The W2182 register set-up and the per-frame CS2 command (facts 15, 30, 46), including the
  level it gives the flash LED's enable (W2182 GPIO3). It has to come from the stock code (the
  routine around v40 A02AF1BC and its callers), or from a W2182 model in the emulator. Until then
  the S75 display can't work on hardware.
- Which panel the owner's S75 has: the strap (fact 40) only means something once the W2182 passes
  the DIF lines through.
- Drivers for the LR38826A and PCF8882 (fact 42), if a phone has one.
- Real bus speed: the emulator's DIF timing model (fact 8) is not a hardware measurement.
