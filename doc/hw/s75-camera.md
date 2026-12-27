# S75 W2182 camera registers

Read with the [stock camera notes](camera-stock.md), S75 v47. Checked the labeled
functions in S75v47 and the GPU write trace from booting a copy of v47 with
`tools/emu/emu.py start NAME --device siemens-s75 --flash "$FW89_FULLFLASH_S75" --trace-io GPU`,
then Enter, Left, Enter, Enter (open Camera, take a picture). The trace is from the emulator,
including its particular PLL trim result. It is not a measurement of an individual phone. The
capture is from two more traces, with the OV9650 at 1280 x 1024 and with the Micron.

- v40 does the same: its boot writes the same memory registers in the same order and its best quality
  takes the full-size path below. It has the same tables with descriptors at A13ADADC (OV9650) and A13ADBC4 (AU70), so
  `tools/re/stock_camera.py` finds them by their lengths and checks their hash.
- A02ADD6C selects the list at A13AA3C8 and A13AA3D4. A0317918 starts OV9650 with
  descriptors 0 and 14 at A13B0F20. Tables 12, 1 and 9 give 50 Hz, normal brightness
  and auto white balance, 17 and 19 select VGA and full size. A0318674 starts AU70
  with 0, 1, 17 at A13B1008, then flicker, brightness, white balance and 16.
  Trace matches 13, 2, 10 for these defaults, 20 for preview and 23 for the still
  sequencer (page 2, D2, CC, CB). Table order in the generated file groups the two
  mode changes last. Descriptors and delay markers use the EL71 layout.
- A02AC750, A03AB554 and A03ACC50. After the 32 kHz multiplier (B4 = 5100016D,
  B8 = 408C), the PLL divider at 84 is 09101F01, 88 settles at 2B005100 and 8C
  at 08040841. VCLK C0 uses 7D for detect and 4D for AU70 operation. Camera
  control 83C goes to 1A310 then A310. A0354DF4/A0354F84 set F08 prescale 0808,
  start and stop, F0C base 10000000, one address byte.
- A03CE698 to A03E3E64 and A03E2CB4: the memory and the capture, below. A03F02C8 and A03F0814
  read memory by the host bus: index 6 bit 7 on (prefetch), the address, one wait for the ready
  bit, then every word from the same port, at most 0x2800 words with a pause of 1 ms between
  blocks, and index 6 bit 7 off again. Without the prefetch each word has its own ready wait.

### SDRAM

The code around A03AD978..A03ADD00 starts the 2 MiB at 800000..9FFFFF with fixed values; nothing is
measured or tuned for the chip it runs on. After each value marked * the stock reads register 0 and
waits 100 us.

| Step | Registers |
|---|---|
| Standby left | 1C4 bits 1:0 cleared |
| Pads | 19C = 1FFD1003, 3FDD3033, 7DDD7333 |
| Windows | 188 = 11FF1000 (SRAM 100000..11FFFF), 190 = 9FFF8000, 1C0 = 203F2000, 180 bit 2 set |
| First start only | 194 = FF043F7F, 18C = 00080010 *, 700A0010 *, 200 us more |
| Memory type | 1A0 = 00080100; the reset value 01080100 is for another one |
| Start | 198 = 01700031 *, 18C = 00600011 *, 198 = 01700031 *, 81700031 *, 01700031 * |
| Refresh | 194 = 2C002A4A * (its top byte follows the system clock: 15 at the slow one) |
| Ready | 1B8 bit 0, looked at every 100 us |
| Read timing | 1CC = 03826A3C (reset 01000A1F), 1F4 = 0001FAF1 (reset 0001FA00) |
| Power management | 9C = E178, 98 = 00FF40D5 |

It goes to sleep with 194 = FF002A4A, 18C = 00680011, 706A0011, 706A0010.

FW89's first version left out 1C4, 180, 1A0, 1CC, 1F4, 98, 9C and the waits. On the first phone the
viewfinder then had single wrong bytes in some 6 % of its pixels, mostly bits read as 1 that were
written as 0, in places where neighbouring data differ. That fits a memory at the edge of its
timing. `camera: W2182 memory` in the log tells (../camera.md, "Checking an S75"). Nearly all of the
wrong bytes in a preview of that phone were in the second half word of eight bytes, at every column:
one beat of a transfer, not noise of the sensor.

### Reading over the host bus

A03F02C8 reads words: index register 6 bit 7 on (A03F06F8), the address, the words one by one from the
same port, bit 7 off. It waits for the ready bit only when +132D0 of its configuration is not 1; the
S75's driver sets it to 1. A03F0814 divides a long read into pieces of A000 bytes and waits 1 ms
between them. On a phone the ready bit never came for FW89's memory reads (`ready 0`), whatever 18
held.

The stock runs with 18 = 3D982400, 24 = 08038220, 28 = 32002083 and index 5 = 11, set before the
clocks ([w2182.md](w2182.md) fact 20); after a reset they are 31882900, 00038220, 00002380. FW89 makes
the fact's writes when the camera opens, and gets 18 = 3D882000: the stock's other bits are for its
interrupt pin. Reads were already right on the phone without them (1024 words, single, in a burst and
from SRAM after SDRAM in the same burst).

### Capture

VIP writes the sensor's lines into banks of 16 lines in SRAM, the JPEG block reads them, converts to
4:2:0, scales, and writes a planar picture to SDRAM.

- VIP: 808 is the last line above the first, 80C the bytes of a line above the offset, 810 = 4080,
  81C = 5, 824 = 18, 828 its errors (bit 0 overflow, bit 1 flush). 814 = 810 runs on and 811 stops
  after one frame. 820 bit 0 starts; cleared, the frame under way still completes.
- Line banks: 1308 bits 1:0 are their number minus one, bits 5 the 4:2:2 planes, addresses from 130C
  + 12*i and again from 13A4 + 12*i, 133C/1340/1344/1348 pitch, (lines - 1, width - 1), block and
  watermark. 13A0 = 86020 makes the scaler follow VIP.
- Scaler: 13D4..13E0 the input, 0C1C width above height, 0C10 = 886054, bits 9:8 a reduction by
  powers of two. The zoom stage at C28 is only in the path with 13EC = 56.
- Output: 1354 bits 1:0 the banks minus one, addresses from 1358 + 12*i, 1388/138C/1390/1394 as above.
- Status 1350 (line banks), 13E8 (scaler input), 139C (output), cleared by writing ones: bit 0
  interrupt, bits 4:1 bank finished, bits 6:5 the last one, bit 8 idle, bit 9 any bank finished,
  bits 15:11 a count of finished banks. The stock writes 71F to each. With two banks the chip begins
  to write over a finished one as soon as the other is finished.

| | Viewfinder (640 x 480, halved) | Full size |
|---|---|---|
| 814 | 810 | 811: one frame |
| 1308 | 22: three line banks | 21: two |
| 13D8 | 01DF027F | 000F04FF: 16 lines, not the height |
| 0C10 | 886154 (or 886254, a quarter) | 886054 |
| 0C28, 13EC | 110, 56: zoom stage at 1:1 | 0, 0: out of the path |
| 1354 | 60061: two pictures in turn | 60060: one |
| 1390 | 30003 for a quarter; FW89's half takes 70007 | F000F |

**Between two modes** the stock always takes the whole path down and up again:

1. 820 = 0, then it waits until both 1350 and 139C show idle (up to 50 looks), acknowledges the three
   status registers, C28 = 0, C10 without bits 2:1.
2. The sensor's mode table.
3. 810 = 4001, 814 = 810, 818, 81C, 80C = 0, 824 = 18, 810 = 4081, 828 = 0, 1398 = 0, then the VIP
   registers and the line banks.
4. 148 = 408, the soft reset of VIP and the JPEG block, for 6 ms, 148 = 0, 9 ms more.
5. C10 bit 0 on and off, C28 = 0, C10 = 0, C2C = 2A15, C10 = 6000, 86000, 886000, one after another.
6. The scaler and the output registers, C24 = 0, C10 = 886050 and then with bit 2.
7. The status acknowledged, 80C, 820 = 1.

Between two pictures of the viewfinder FW89 only repeats step 6's C24 and C10 and step 7; its first
version, which never made the reset, showed whole viewfinder pictures on a phone that way. A phone's
sensor gives one every 66 ms (below), so the next one starts as soon as the last is read.

In its viewfinder the stock's capture never stops: the stock points the bridge's display overlay (610..66C) at
the picture finished last, and the chip sends it to the panel. No pixel crosses the host bus. The picture
is 160 x 120, a quarter of the sensor's in each direction, so sixteen samples make one pixel. FW89
needs the halved one for recordings and zoom, and averages four of its samples for one of the
screen's.

**A still, OV9650** (A03174EC mode 5). COM8 (13) &= E2: gain and exposure control off, white balance
as it is. Table 19. The exposure (A1 bits 5:0, 10, 04 bits 1:0, in rows) times 1050/498, the frames'
rows. Above 1050 the rest goes to 2D (low) and 2E as extra rows of the frame. Up to 525, it is doubled
for each of the gain's (00) bits 6, 5 and 4 that is set, which is cleared, and for a low nibble above
10, which becomes 0. Then **120 GSM frames, 554 ms**, which drops the frames begun in the old mode.
The Micron takes its table 23 and 28 GSM frames, 129 ms; its sequencer keeps the exposure. The still is
done with 139C bits 1 and 9. The 120 frames are the stock's own (TCC_Task_Sleep(0x78) at the end of
the mode change), so this second can't be shorter than that. Clearing 820 as soon as the first line bank is there does no harm.
Table 0 resets the sensor on the way back; after the tables the stock writes 13 = E2, the gain (00) and
exposure (04, 10, A1) from before the still, and 13 = E7, so the control goes on from there.

At its lower qualities the stock keeps 4:2:0 line banks (1308 = 61, 13A0 = 86060) of 1280 x 960
(808 = 03DF0020). It then makes the thumbnail and the JPEG from the picture in SDRAM with the same
JPEG block, "The encoder" below; C10 = 886304 makes the thumbnail.

### The encoder

A02AA448 (ati_midCaptureJpeg) makes the JPEG from the 4:2:0 picture in SDRAM, memory to memory:

Before it, whenever the block was in its soft reset (148 bit 3), C10 bit 0 goes on and off, as in step
5 of "Between two modes". The bsp's test on a real chip (`unit/ati/vip/vip.c`, `jpeg_reset`) does the
same before each encode, and found the count of C20 exact and the marker at the end.

1. C28 = 0, C10 = 0, 16 words to C14, C10 = 4000, 16 words to C14, C2C = 2A15, C10 = 6000, 86000,
   886000. C10 bit 14 selects the table that C14 fills: luma 0, chroma 1.
2. 0C1C the size, 13F0 = 0, 13A0 = 80060 (a picture in memory, 4:2:0), its planes at 13A4..13AC, the
   other banks 0, 13D4 the pitch, 13D8 the size, 13DC = F000F, 13E0 = 8, 13E4 and 13EC = 0.
3. 1354 = 60043: four banks one behind the other for a stream of bytes, 1388 = A00, 138C = 008F04FF
   (368,640 bytes each), 1390 = F, 1394 = 8. The stock starts them 40 KB before the picture, which
   the stream overwrites as it is read.
4. C24 = 0, C10 = 886002, 882002, the luma table again, 886002, the chroma table again, the status
   acknowledged, 13F0 = 1.
5. Done with 13E8 = 303 and 139C idle. C20 bits 19:0 is the length in words; A03D238C acknowledges
   139C until it stays the same and reads C20 then. 13F0 = 0, C10 = 886000.

A word of C14 holds four table values in zigzag order, the first in the high byte. A value is 256 over
the divisor in 8 bits (the stock's own is 255 over it, A03953C4), so few of the larger divisors are
exact: 3 stands for 74 to 102.

The stream is the entropy-coded data of a baseline JPEG with the standard's Huffman tables for luma on
all three components, no restart markers (property 900C is always 0, A03C2B84), filled up with up to
three FF to whole words, with the EOI marker in the last one. The headers are the host's, and the
stock adds and checks nothing at the end. This is so in 21 photos of 1280 x 1024 that the stock took on
three phones (two S75, one SL75).

FW89 puts the picture at 81F000 and the stream at 800000, and takes the headers' divisors back from
the 8-bit values. It begins with the whole reset (steps 4 and 5 above). Its first version made the
soft reset without C10 bit 0, and on a phone the data of two photos were refused, with every status as
it should be. That is the only step in which it differed from the stock and the bsp's test; that it was
the cause is not proven.

`w2182_jpeg_check` decodes the Huffman codes: the data are good when they give the 30,720 blocks of the
picture and end there. It accepts the 21 photos. FW89 reads 64 bytes more than C20 says, sets the EOI
marker itself, and reads the data again before it gives them up; the picture is gone by then, because
the stream has overwritten it. Then the photo is taken again and encoded by the CPU. After two such
photos in a row the bridge's encoder is left alone until the next start.

### The first phone's scrambled photos

FW89's first version did steps 6 and 7 only, for every frame, with the zoom stage in the path at
1280 pixels and three line banks. The scaler took its size over from the frame before: for the photo
it ran as in the viewfinder, 640 x 480 halved, into the photo's addresses and with its pitch. The
saved picture had 320 x 240 new pixels in the corner of the luma plane, pieces of old viewfinder
pictures, and for the rest what the SDRAM held since power-up (pages of 256 bytes of 00 and FF). The
output bank was reported as finished all the same.

FW89 now does all seven steps between modes. Before a still
it writes marks where its lines have to end: six down the luma plane and one at the end of each chroma
plane. Any that is left, a missing status bit or a capture that doesn't stop is an error; the capture
is done once more and then given up.

### Clock calibration

A03AC20C programs the divider. A03ABEE0 switches SCLK off the PLL during tuning.
A03ABBF8 (AhiClk_CalibratePll) uses DAC code D in 88 bits 23:20 and walks the
offset (15:14) then gain (13:11) to bracket the desired frequency. For 192 MHz
the trace stops at 161, the target is 160 (ten reference periods). With a 12 MHz
reference and lock setting 9, counts at or below 1 are unusable. The lower
measurement tries 7, 6, B, A, E, 9 and the first working choice indexes the final
DAC code through 3, 3, 4, 4, 5, 5 (A0445954 and A044595A). A03ABB38 selects PLL2
(source 1) in 94, pulses bit 9, starts bit 8 and waits 20 us. A0 bit 2 is overflow,
otherwise count is 94 bits 23:16. A03ABEE0 temporarily sets 84's high byte to 45,
clears 88 bit 6 and DAC bits, delays 400 us and restores the lock setting.
The driver rejects a chip outside the measured range instead of forcing the
trace's gain and offset.

The OV9650 gets 12 MHz: A02AC750 asks for 12,000,000 Hz (48 for the AU70), and C0 = 7D is the PLL's
192 MHz over 16. Its own PLL (6B = 4A, times 4) makes 24 MHz of it after the halving. Table 19 (11 = 80)
reads 1050 rows of 1520 clocks with that, table 17 (11 = 83, a quarter of the clock) 498 of 800: **both
take 66.4 ms a frame, 15 a second**, which is why the exposure carries over as 1050/498. Night mode is
off (3B = 01), and both have the same edges (15 = 02), so the viewfinder's pixel clock is the slower
one. The stock's viewfinder shows each frame; on a phone an earlier FW89 showed 5.5 a second, every
third or second one.

OV9650 operating modes at A03174EC use pointers A0317180 (modes 1/2),
A0317184 (3/4), A0317188 and A031718C (5, selected by a sensor flag).
These resolve to descriptors 17, 18, 19 and 20. FW89 uses the normal 17 and 19.
A031704C, A03171B4 and A03172D0 handle flicker, white balance and brightness.
The trace after a Micron still restarts at the reset writes of table 0.
