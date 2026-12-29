# Camera behind the S1D13732 (CX75, M75, S66, S65)

How the stock firmware drives the camera of the four SGOLD phones whose display bridge is an Epson
S1D13732: registers, values, order and waits, enough to write one driver with the differences as
board data. The other SGOLD phones have an S1D13716 with another register map and an 8-bit protocol;
nothing here applies to them
([sgold-camera-s1d13716.md](sgold-camera-s1d13716.md)).

Read in Ghidra: CX75 v25 and S66 v34, both at base A0000000. The M75 v25 and the S65 v58 were
compared with them by running all four (`tools/re/sgold_camera_compare.py`): what they write is the same. Only
the S65's wake (A1254A38) also knows the SP65, which has the chip but no camera and gets 0110 = 0. Nothing here was tried
on a phone. Addresses are the CX75's unless a phone is named. Register numbers, values and addresses
are hexadecimal; sizes in pixels, counts and rates are decimal unless they start with 0x. A tick is
the stock's OS tick, about 4.6 ms. "R" is the value read from the register that is being written.

The sensors, their modes and the light are in [sgold-camera-sensors.md](sgold-camera-sensors.md).

Register names are the bsp's (`third_party/bsp/lib/gen/peripheral/gpu/S1D13732.h`). A meaning marked
"bsp" comes from that header or from the bsp's tests, not from the stock.

Related: [camera-stock.md](camera-stock.md) (older S66 notes, corrections
[below](#corrections-to-camera-stockmd)), [camera-sensors.md](camera-sensors.md),
[sgold-sirius.md](sgold-sirius.md) (CX75/M75 display), [sgold-s66-card.md](sgold-s66-card.md) (S66
bridge transport and card).

## Summary

- One chip family, two revisions. Register 0000 reads 706A on the S66 and S65 and 706B on the CX75
  and M75. The CX75's stock halts on anything but revision 3 (706B).
- The viewfinder never passes through the host. The chip scales the sensor's picture into its own
  memory and sends it to the panel together with the user interface's frame.
- The still is a JPEG made by the chip. The host reads it from the JPEG FIFO while the frame runs.
- Video is encoded by the chip (H.263 or MPEG-4). The host only does the headers, the rate control
  and the file.
- Neither stock reads raw pixels. The code for it is in both images, but nothing calls it and its
  memory read is an empty function.
- Most register values are the same on both generations. What differs is the panel output, the clocks,
  the sensors and the still's height.

## Transport and bus

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | Register write: 0000 with RS low, then register and value with RS high. The select goes high and low again before each word. | all | A0ABE9FC; S66 A096E7B0 | code |
| 2 | Register read: 4000 with RS low, register and 0000 with RS high, then RS low and one word clocked by sending 8000. | all | A0ABEB20; S66 A096E8D4 | code |
| 3 | Memory write: 0022 = address & FFFE, 0024 = address >> 16 (19-bit address), then command 0000, register 0028 and the data words. DMA for large blocks (request kind 11). | all | A0ABCADC; S66 A11D2CFC and A12E4E78 | code |
| 4 | Memory read: 0022 = (address & FFFF) \| 1, 0024, then command 4000, register 0028, one dummy word and the data. The last word is clocked by 8000 with RS low. | all | A0ABFD00 | code |
| 5 | The main interrupt line is off during each register access. An access while DMA runs is a fatal error, so all register work waits for the DMA. | all | A0ABE9FC; S66 A11D3524 | code |
| 6 | Revision 3 always uses burst reads (registers A0ABFF50, memory A0ABFD00, FIFO A0AC0060). The S66 tests the memory at the first wake and then picks burst or slow access. | see text | A0AC0330; S66 A096FF80 | code |
| 7 | Two controllers share the pins. "Bus 1" is SSC0 (F1100000), "bus 2" is DIF (F1B00000). The function called set_bus_speed (A0A8C4C4) picks the controller, not a rate. | all | A0A8B044, A0ACBA74 | code |
| 8 | A viewfinder session uses bus 2, a still or a recording session bus 1. | all | A082F5A4 / A082F604 / A082F664 with scenario 3 / 4 / 5, A097A0C4 | code |
| 9 | Rate: divider BR = 0 on the CX75 and M75, 1 on the S66, in 16-bit words. BR = 0 is 26 MHz, twice the rate at 1. | see text | A0A8B044; [sgold-sirius.md](sgold-sirius.md) | code |
| 10 | FIFO thresholds: bus 1 TX 4 and RX 8, bus 2 1 and 1. | CX75, M75 | dif_ssc_config_fifo | code |

The camera and the user interface use the same bus one after the other: every transfer, register or
DMA, belongs to one task at a time. While a recording runs, a frame of the user interface is queued
as event 10 and sent by the interrupt task (A0A8C14C).

## Chip start and clocks

Reset (A0A8C434, A0A8AF8C): bus on, chip input clock (32 kHz) on, 255 STM ticks, reset high, 15,
low, 255, high, clock off. Then:

| Step | CX75, M75 | S66 |
|---|---|---|
| after reset | 0004 = 00C0, check register 0000, 0014 = 1211 | 0014 = 1600 |
| wake: clock on, bus open | 0014 bit 12 = 0, 0180 bit 11 = 1 | 0014 bit 12 = 0, 0180 bit 11 = 1 |
| first wake only | (0000 & FC) must be 68, 0014 bit 0 = 0 | (0000 & FC) must be 68, 0014 = 0600 |
| PLL | 000C = 1027, 000E = 1E48, 0010 = 0103, 0018 = 0, 0014 bit 0 = 1, 0012 = 0 | the same with 000E = 2840 |
| wait | 32 ticks, 0014 bit 0 = 0, 21 ticks | 25 ticks, 0014 bit 0 = 0, 21 ticks; first wake 11 ticks and no second wait |
| first wake only | 030C bit 0 = 0, bit 1 = 1 | the same |
| camera block | 0300 = 3, 0110 bit 0 = 0, 0114 = 1, 0100 = 9, 0110 = 0409 | the same with 0100 = 1 |
| end | card controller, main interrupt acknowledged and on, 50 ticks | the same |

Wake is A0A8B104, on the S66 A12E522C. Sleep (A0A8B3D8): card power off, 0180 bit 11 = 1,
0014 bit 0 = 1, 0012 = 0101, 0014 bit 12 = 1, clock off, bus closed.

The bsp's formula gives the system clock: (N + 1) × (L + 1) × 32768 Hz, N in 000E bits 15:12 and L in
bits 11:2, divided by 0018 + 1. 1E48 is **59.97 MHz**, 2840 is **52.00 MHz**. The sensor's clock is
the system clock divided by 0100 + 1 (bsp).

Bypass (host to panel, chip not involved): on is 0014 bit 12 = 1 with the bus given up (A0A8B4E8),
off is the bus taken and 0014 bit 12 = 0 (A0A8B448). The S66 also raises the panel's line 6.

The card shares the PLL. The CX75's card driver divides from 60000 kHz with the same divider fields as the
S66's from 52000 (A0AC2A88), so both need the PLL value of their own phone. The CX75 also has 000E = 2840, only
at the panel's detection during the boot (A0A8C558); every wake writes 1E48 (A0A8B218, A0A8B2D8).

Register 0014 bits 11:8 (0600) belong to the S66's panel. No code of the CX75 or M75 writes them after the
boot.

## Sensor power, clock and bus

Power-up A0AC3CC0, S66 A0B30B28, the same on both:

1. 030C bit 1 = 0 (reset on), 030C bit 0 = 1 (supplies on), 6 ticks.
2. 0110 bit 3 = 0 (sensor clock out), 6 ticks.
3. 030C bit 1 = 1 (reset off), 98 ticks.
4. 0180: speed bits 10:8 = 7, then OR 0880 (transfers on, bit 11).
5. Try the sensors of the list in order; the record's probe (+10) returns 1 for a match.
6. 0102 = record[+8] & 1F, then the record's start function (+14).
7. No match: 0110 bit 3 = 1, 030C bit 0 = 0, and the camera is reported as missing.

**The upper bits of record[+8] never reach the chip.** The records hold 20 and E0 on the CX75, but the
stock masks with 1F, so 0102 is 0 for all three of its sensors: UYVY, syncs active low, rising edge
(bsp names). Record[+C] is 0 and unused.

Shutdown: wait 20 ticks (id 11: none), 0180 bit 7 = 0, then

- ids 9, 10 and the S66's sensors: 0110 bit 3 = 1, 8 ticks, 030C bit 1 = 0, 3 ticks, 030C bit 0 = 0;
- id 11 (A0BA1A2C): 030C bit 1 = 0, 1 tick, 0110 bit 3 = 1, 3 ticks, 030C bit 0 = 0.

The S66's AU70 waits 30 ticks instead of 20.

Sensors of the CX75 and M75 (list A009D5E0, copied to A87E63F8; mobile types 1 and 2, A0B13CF4):

| Id | Sensor | Record | Bus address (7-bit) | Recognised by | 0100 set by its start | Sensor clock |
|---|---|---|---|---|---|---|
| 9 | OV9650 | A0D120CC | 30 | register 0A = 96, 0B = 51 or 52, 1C = 7F, 1D = A2 | 6 | 8.57 MHz |
| 10 | MT9M111 | A0D126C8 | 5D | registers 00 and FF, version 1419 to 143A | 1 | 29.98 MHz |
| 11 | unknown | A0D1285C | 3D | register 01, low four bits = 3 | 9 | 6.00 MHz |

All three are 1280×1024. The start functions choose the clock through A0ABED28, whose argument 0..7
gives 0100 = 1, 2, 4, 4, 5, 6, 8, 9; after it they wait 20 ticks (id 11: 10) before the first sensor
register. The S66 has no such function. It always uses 0100 = 1, 26.0 MHz, and writes it again at each
viewfinder start. EEPROM block 0131 can replace the register tables of ids 9 and 10.

### Sensor bus

0188 is the byte, 0184 the condition, 0182 the command, 0186 the received byte, 0180 the status.

| Access | Bytes: 0188 / 0184 / 0182 | Source |
|---|---|---|
| Write, 8-bit register, 8-bit data | W/3/1, reg/0/1, data/1/1 | S66 A096F49C |
| Read, 8-bit register, 8-bit data | W/3/1, reg/1/1, R/3/1, –/1/7, take 0186 | S66 A096F1FC |
| Write, 8-bit register, 16-bit data | W/3/1, reg/0/1, high/0/1, low/1/1 | A0ABFA34 |
| Read, 8-bit register, 16-bit data | W/3/1, reg/1/1, R/3/1, –/0/3 (high), –/1/7 (low) | A0ABF670 |
| Write, 16-bit register, 8-bit data | W/3/1, high/0/1, low/0/1, data/1/1 | A0ABFB44; S66 A096F56C |
| Read, 16-bit register, 8-bit data | W/3/1, high/0/1, low/1/1, R/3/1, –/0/3, –/1/7 | A0ABF7BC; S66 A096F2FC |

W is address × 2, R is that plus 1. After each command poll 0180 bit 0 until it is 0. At the end of a
write 0180 bit 1 must be 0 (acknowledged).

The CX75 has newer functions for n bytes (read A0ABF4E0, write A0ABF920). They poll bit 3 instead of
bit 0, check bit 1 after each sent byte and bit 6 after each received one, and end a failed transfer
with 0184 = 5 and command 1. **None of the stock's polls has a limit.** 0180 bits 10:8 are the speed:
7 at the start, id 11 sets 4. A larger value is slower (bsp).

## Viewfinder

### Start

A0A8BF90, S66 A12E60AC. The steps are the same except where a phone is named.

1. 003C bit 0 = 0. If the viewfinder already runs, set nothing else up.
2. Panel deselected. 0240 bit 14 = 1, 2050 bit 15 = 0, 0114 = 1, 0114 = 8, 0110 bit 0 = 1.
3. Panel output and panel window ([below](#panel-output)).
4. Overlay (A0A8C8A0, S66 A12E6C30): 0210 = 0, 0212 = 0, 0216 = 0108, 0218 = B580, 021A = 0,
   021E = 0100, 0242 = B580, 0244 = 0, 022A = 1580, 022C = 1, 0246 = 1580, 0248 = 1.
5. Sensor mode 0 and the scaler (A0A8B658, S66 A12E583C): 0940 bit 0 = 0, 094E = (R & FC) | 1,
   094C = factor in both bytes, 0944 / 0946 / 0948 / 094A = left, top, right, bottom (inclusive),
   0220 = 2, 0224 = 81, 0222 = 28, 0226 = 87, 0200 = 1335, 0208 = 8, 0328 = 1, 0240 = 25,
   0940 = (R & FF) | 87.
6. Wait for one frame.
7. 0240 bit 14 = 1, then 0. 2050 |= C000. 0940 bit 0 = 1, then bit 7 = 1.
8. 0112 bit 6 = 0 and 0114 = 4: continuous capture starts.
9. S66 only: 0100 = 1.
10. 0110 = 0401, 0980 = 0, 0A02 = 80, 0A06 = FF, 0A08 = 0, 0A20 = 2000, 2000 = 0, 2002 = 10,
    2050 = 0304, 2060 = 0, 210A = 0F3F, 2088 = 0.
11. Panel selected, unless the first frame after a wake is still to come. Poll 0038 bit 0 until 0, one
    tick apart, 50 times at most. 003C bit 0 = 1.
12. S66 only: start a timer that refreshes the viewfinder. The CX75 has the job but never starts it.

The chip then sends the main picture (132×176 RGB565 at memory 0) with the camera's 128×96 picture
at x 2..129, y 40..135 by itself. The camera's picture has two buffers of 6000 bytes, at B580 and
11580, used in turn (0240 bit 5, bsp).

### Crop and zoom

The sensor delivers 640×480 in mode 0. Zoom 1..5 (parameter 3) is a centred crop of
(6 − zoom) × 128 by (6 − zoom) × 96, reduced by 6 − zoom: 640×480, 512×384, 384×288, 256×192 and
128×96 (A0AC05F4, S66 A12FC364). A new zoom stops and starts the viewfinder.

Effects (parameter 4, A0A8C2F0): none clears bits 4:3 of 0940 and 0960; sepia writes 6080 and mono
8080 to 0950 and 0970 and sets those bits.

### Stop

A0A8C264, S66 A12E63B4: 003C bit 0 = 0, 0114 = 8, poll 0A06 bit 3 until it is **1**, one tick apart,
50 times at most, 0940 bit 0 = 0, frame line off. A timeout is not reported.

### Panel output

| Register | CX75, M75 (LCD1) | S66 (LCD2, serial) |
|---|---|---|
| 0202 | 0400 | 0800 |
| 0030 | 2 | 0101, 0201 or 0301 by the panel's properties |
| 0032 | 2 | 0 |
| size | 0042 = 41, 004C = AF | 0058 = 41, 005A = AF |
| format | 0056 = 8 for RGB565; 2 or 3 for RGB888 | 005C = bus width, polarities and format |
| 003C | bits 7:6 = 2 for panel 30, 0 for 31 and 32 | 0, then bit 7 by the panel's properties |
| source | A0A8B558 | A12E5660 |

The size registers hold width / 2 − 1 and height − 1. The S66's 005C is 80 (16-bit), 20 (9-bit) or 0
(8-bit), plus two polarity bits and the format in bits 3:2.

After these registers the stock sends the panel its window once, in bypass: interrupt state 19, bypass
on, the panel's window function, panel deselected, bypass off. The window is x 0..83, y 0..AF. **The
panel must be left ready for pixels**, because the chip sends no command before a frame.

| Panel code | Panel | Words, commands first | Source |
|---|---|---|---|
| 30 | LR38826 | EF 00, 12 x0, 13 y0, 15 x1, 16 y1, all as commands | A0B16830 |
| 31 | SSD1286 | 44: x1 x0; 45: y1 y0; 21: y0 00; 22 | A0B17F08 |
| 32 | PCF8882 | 2A: x0 x1; 2B: y0 y1; 2C | A0B16F7C |

These functions don't set the pixel format. The stock's normal frame functions do, so the panel must
already be in the format that 0056 names.

One panel controller on the S66 (stock's id 2D) is not set up in bypass but through the chip's register
0034 (A12E4C98): 005C = 0, then groups that each begin with 74 for an index or 76 for data, with the
panel selected around each group: index 16 = 8300, 17 = AF00, 21 = 0000, index 22. At the end 0034 = 76
and 005C = 88 to start pixels. The CX75 keeps only that last step (0034 = 76, 10 ticks, 005C = 88) for
this controller, which its panel table doesn't contain.

### The user interface's frame while the camera runs

A0A8C14C, S66 bridge_lcd_write_frame:

1. Wait for a running camera job.
2. First frame after a wake only: 003C bit 0 = 0, poll 0038 bit 0 as above, panel selected,
   003C bit 0 = 1 (controller 2D: the last step above in between).
3. DMA of 132 × 176 × 2 = B580 bytes to chip memory 0, and wait for its end.
4. Viewfinder on: nothing more. The chip shows the new frame with its next automatic transfer.
5. Viewfinder off: panel selected, 003A bit 0 = 1 (one transfer), 30 ticks. The S66 first repeats the
   window for controller 2D.

No panel command goes out here on any other panel; the window from the start of the viewfinder still
holds. The camera's rectangle is an overlay, so the user interface may draw anything beneath it.

## Still

Order in the camera task (A082FD90, S66 A10A10C0): stop the viewfinder; sensor mode 6 for a flash
picture, else 3 or 4 by the light flag; wait one frame; take the picture; sensor mode 0. The sensor's
mode function waits further frames: OV9650 two, MT9M111 two in mode 6 and three in modes 3 and 4 if
a flag is set.

### Encoder set-up

A0ABE2D4, S66 A0A0D454. The values are the same on both.

1. 0240 bit 14 = 1; 0940 = (R & 18) | 1.
2. 09BC = C0, 09D2 = 0, 0F02 = 2, 0980 = 1, 1002 = 80, 1000 = 1 (4:2:2), 1006 = 6, 1008 = 3C,
   100A = 0, 100C = 0, 0F00 = 0F.
3. The six JPEG tables, one byte per register, registers in steps of 2:

| Registers | Table | Length | CX75 | M75 | S66 |
|---|---|---|---|---|---|
| 1200 | quantisation 0 | 64 | A0CFD19A | A0CFB456 | A0C1E322 |
| 1280 | quantisation 1 | 64 | A0CFD1DA | A0CFB496 | A0C1E362 |
| 1400 | Huffman DC 0 | 28 | A0CFD21A | A0CFB4D6 | A12304F8 |
| 1440 | Huffman AC 0 | 178 | A0CFD236 | A0CFB4F2 | A15A4F76 |
| 1600 | Huffman DC 1 | 28 | A0CFD2E8 | A0CFB5A4 | A15A5028 |
| 1640 | Huffman AC 1 | 178 | A0CFD304 | A0CFB5C0 | A163AB16 |

   They are byte-identical in the three images.

4. 0F04 = quality: C4, 32 or 8F for the settings 0, 1 (and others) and 2.
5. Save 0960 & 18. Window: 0964 / 0966 / 0968 / 096A, 096C = reduction, 096E = 1.
6. 09D0 = 2803; 100E / 1010 = height high / low, 1012 / 1014 = width high / low.
7. 0980 = 81, 09A4 = 3D, 09B0 = 0, 09B2 = 0, 09A0 = 4, 09A0 = 20, 0960 bit 0 = 1, bit 7 = 1.

By the bsp's units the FIFO is 248 KB at 30000 (09BC × 400, 09A4 + 1 blocks of 1000), just below the end
of the chip's 448 KB, and 09A0 = 20 reports it at a quarter, 62 KB.

If the viewfinder's picture is to stay on the panel, the stock then sets the view scaler for the new
sensor size (A0ABE580): 0940 bit 0 = 0, 094C doubled, the still's window in 0944..094A (at zoom 1 without
the first and last 32 lines on the CX75), capture off, 0240 bit 14 pulsed, 0940 bits 0 and 7 = 1.

### Sizes

| Zoom | Window, S66 (1280×960) | Window, CX75 and M75 (1280×1024) | Output for size 0 / 1 / 2 / 3 / 5 |
|---|---|---|---|
| 1 | 0,0–1279,959 | 0,0–1279,1023 | full / 640×480 / 320×240 / 160×120 / 180×240 |
| 2 | 127,95–1150,862 | 127,127–1150,894 | 1024×768 / 512×384 / 256×192 / 146×110 / 144×192 |
| 3 | 257,193–1022,766 | 257,225–1022,798 | 766×574 / 382×286 / 256×192 / 154×115 / 144×192 |
| 4 | 383,287–894,670 | 383,319–894,702 | 512×384 / 512×384 / 256×192 / 170×128 / 144×192 |
| 5 | 511,383–766,574 | 511,415–766,606 | 256×192 / 256×192 / 256×192 / 128×96 / 144×192 |

At zoom 1 the CX75 sets the window's top to line 32 for every size but the full one and leaves the bottom at
1023; the output height does the rest. From zoom 2 its windows lie 32 lines lower than the S66's. Size 5 is
the portrait picture, with windows of its own: 279,32–998,991 at zoom 1 (S66 279,0–998,959).
Windows: A0CF84B8, for size 5 A0CF84E0 (S66 A16333B4 and A16333DC). Sizes and reductions: A0CF8508, six
bytes an entry (S66 A1633404).

### Taking the picture

A0A8BA38, S66 A12E5C1C:

1. 0A02 bit 7 = 0, 0A04 bit 7 = 0 (card interrupt off). Set the encoder up.
2. Read 1004 (clears the encoder's flag, bsp). 0986 = 0, 0982 = FFFF, 0986 = **0602**: encoder end,
   FIFO full, FIFO threshold (bsp names; S66 A12E5CF4).
3. 0A04 bit 2 = 0, 0A02 bit 2 = 1, 0114 = 8, 0114 = 2.
4. Frame line to rising edge, wait one frame.
5. 1002 = 1, 098A = 1.
6. Trigger: 0112 bit 6 = 1 (single frame), 0114 = 4. With flash 1 / 2 / 3 first wait 0 / 1 / 2 frames,
   then flash line on, trigger, one frame, flash line off.
7. Repeat: 0A02 bit 2 = 1, wait at most 110 ticks, 0A02 bit 2 = 0, read 0982 and the FIFO level.
   - Bit 10 (threshold): 0986 bit 10 = 0, read the data, 09A0 bit 10 = 0, 0986 bit 10 = 1.
   - Else bit 1 (end): poll 1004 bit 0 until 0, no limit; read the data; 09A0 bit 1 = 0.
   - Bit 9 (FIFO full), without bit 1: failure. No event within 110 ticks: failure.
8. Read what is left, then two groups of four words from 09A6.
9. Length = 09B4 | 09B6 << 16. 098A = 0, 0A02 bit 2 = 0.
10. Stop (A0ABE698): 0960 bits 4:3 back, 0240 bit 14 = 0, 09A0 = 4, two reads of 09A6, 1002 = 80,
    0986 = 0, 0982 = FFFF, 0980 = 80, 0F00 = 1, read 1004.
11. Frame line to falling edge, 0A02 bit 7 = 1. Report the buffer and **length + 4**.

The stock never writes 0982 inside the loop. It clears bits 10 and 1 of 09A0 instead, which have no such
function in the bsp's header. Perhaps 0982 was meant. A driver should acknowledge 0982 and test that.

### Reading the FIFO

- Level in bytes = 4 × (09A8 + ((09AE & 0300) << 8)).
- Below 501 bytes: burst read of register 09A6, level / 2 words.
- From 501 bytes: DMA (request kind 14, halfwords), at most 0x26D18 bytes a go, the length padded to a
  multiple of 16. The last 16 bytes are read word by word, the very last word with 8000. The wait for the
  DMA is limited to 500 ticks.
- The stock writes back and invalidates the buffer's cache lines. The JPEG's byte order in memory needs
  no change by the host.

A still at full size must be read while the encoder runs: the FIFO holds 248 KB and a full FIFO is an
error.

## Raw pixels

The stock takes none, but both images hold this unused code:

| Function | What it does | State |
|---|---|---|
| bridge_cam_read_resized_image A0A8B8D8 | reads the scaler's output through 0800..080A | no caller |
| bridge_cap_init A0B12C24, S66 A131BE58 | starts the capture unit | no caller |
| bridge_cap_read_frame A0B13594, S66 A131C7C8 | reads one planar frame from memory | no caller, and the memory read it calls is empty (A0B11A00, S66 A0B44DF0) |

The capture unit's layout is **the same on both generations**:

- Planar 4:2:0, three buffers from 26200, each w × h × 3 / 2 bytes. 2030 and 2062 hold the first buffer's
  address divided by 10, 2064 and 2066 the second's and third's.
- 2050 bits 1:0 name the current buffer; 3 means none.
- 2068 = width / 16 | (height / 16) << 8. Widths 176, 128, 96; heights 144, 96, 80.
- The first plane (w × h) starts at the buffer, the second (w × h / 4) at + w × h, the third at
  + w × h × 5 / 4. Which of the two is Cb, the stock doesn't say.
- 2060: bit 2 mirror, bits 5:4 buffer index, bits 7:6 rotation; with bit 7 width and height swap.
- A new frame sets 0A06 bit 3 when 0A08 bit 3 is set.

The same buffers feed the video encoder, so the unit itself works. Reading them with an ordinary memory
read is plausible but no stock does it.

The bsp's test `s1d13732-camera`, made for the CX75, shows another way that a driver could use:
0240 = 8100 (converter bypassed, YUYV), a target address in 0242 / 0244, scaler and window as above,
0112 bit 6 = 1, 0114 = 4, wait until 0116 shows neither start nor busy, then read the chip's memory
through 0028. A comment there says that the chip loses pixels when a 1280-pixel line takes 61 µs and
doesn't at 123 µs.

The 308PM S66 test with sensor 7 (OV9640) saw no GPIO39 edges. A single
exposure completed in 158081 µs, 0116 = 0040 and 0A06 = 0008, yet the view
still showed noise. The encoder stalled at 0982 = C000 with length 592 and
584 bytes read. This is too early for a whole picture.

For this combination FW89 uses the BSP camera test's `frame_configure` and
`test_view` sequence (unit/s1d/s1d13732/camera/camera.c). The clock is gated
only when changing 0112 to single mode. Each exposure sets 0930 = 0 (camera
input), resets the converter, reloads the window, sets the write pointer to
2000 and selects YUYV bypass (0240 = 8100). The scaler updates immediately
(0940 = 0005, then 0085). The driver polls 0116 bits 2 and 3 with a 400 ms
limit and checks 0A06 for overflow before reading the stopped frame. The
CPU converts the YUYV pairs to RGB565. Other sensors keep their RGB path.

In the BSP's `unit/s1d/s1d13732/yuv/yuv.c`, read_output_pair and
test_output_formats give 5A12 5A34 for YUYV with Y = 5A, fixed U = 12
and V = 34. Each 16-bit word has Y in its high byte. Putting the low
byte in Y produced the green preview on the S66. The software JPEG
encoder takes the same high bytes for Y and averages each low byte
vertically for 4:2:0.

In the hardware JPEG trial the same sensor ran from 13 MHz during the shot
(0100 = 3), returning to 26 MHz afterwards. The shared PLL stayed at 52 MHz.
The capture scaler used the BSP's immediate update and bypassed reduction
at native size to test the short-line problem described above. After
a timeout without an end marker, the SDK encoded a fresh YUYV
exposure from the view scaler. A 320×240 frame starting at 2000 ends before
the FIFO at 30000. The smaller crop for zoom or portrait keeps its own
dimensions.

All of this ran without the frame line: GPIO 39 had the wrong input function until 2026-12-29
(fact 13). With edges the S66 takes the stock's path again: continuous RGB565 view, light scripts,
hardware JPEG. Its register accesses are the S66v34 stock's (`tools/re/sgold_camera_compare.py --part
bridge`: 36 the same, 0 different). No byte swap is needed in the view, unlike on the S1D13716: the
BSP's `yuv.c` reads Y = 5A, U = A8, V = 48 back as the word 0BB4, RGB565 in the CPU's order. If the
encoder still ends in a timeout, `hal_sgold_camera_poll()` puts the session on the YUYV path above,
which takes that photo and the rest. None of this has run on an S66 yet.

The S66's header-only timeout left JPEG control 0980 at 0080. The
saved 320×240 picture contained old 128×96 view buffers at 2000 and
B580. Build 67b82880c restarted the normal view sequence, including
0980 = 0, before programming the larger raw window. FW89 writes markers to the
first and last four words while the converter is in reset and rejects
a capture if either is still present after reading the frame.

Build 67b82880c gave a working preview. At 37.050 and 53.740 seconds
of uptime a light check changed the sensor mode. The following exposure
left a marker intact in each case. The JPEG engine still stopped after
584 bytes. IMG_0004.jpg had noise across all 320×240 pixels despite
both markers being overwritten.

The S66 with sensor 7 and no GPIO39 edges now stays in preview mode.
It skips the light scripts, retries a lost view once and goes directly
to a fresh YUYV exposure for the software encoder. A shot with large
differences between adjacent rows in both luma and chroma is suspect.
The decoded IMG_0004.jpg has mean absolute differences of 85.6 and
17.5 respectively. The current heuristic checks for at least 60 and
12 in the raw frame, before JPEG compression and subsampling.
For this or an incomplete exposure, FW89 retries once with the smaller
viewfinder window. The log reports the actual size encoded.

## Video

Job 5: sensor mode 7, 003C bit 0 = 0, 30 ticks, encoder start (A0ABD48C, S66 A15EE9B0), 0A02 = 31.

**Sizes and defaults.** 176×144 or 128×96 (96×80 exists, unused). 15 frames/s, 64 kbit/s, an intra frame
every 150 frames. QP 12..24 starting at 10 for 176×144, 4..13 starting at 8 for 128×96. EEPROM block
0131 whose first word is 0263 replaces these.

**Start** (A0B128C0, S66 A131BAF4):

1. 34 register values from A009D48C (the same on the S66), in this order: 0A04 = 0, 2002 = 10, 2022 = 0,
   2024 = 2F, 2030 = 0, 2038 = 0, 2050 = 0403 with bits 6:4 kept, 2060..206A = 0, 2070 = 2010, 2080 = 0,
   2090 = 5, 2092 = 0, 2100 = 0, 2102 = 0, 210A = 0F3F, 2108 = 0F3F, 210C..2116 = 0, 202C = 20, 2118 = 1,
   2000 = 0, 0980 = 1, 0988 = 80, 0988 = 0, 0980 = 0.
2. Two quantisation tables of 64 bytes (A0CFD80C, A0CFD84C; M75 A0CFBAC8, A0CFBB08; S66 A15A5444,
   A15A5484) to 1200 and 1280 with 0980 = 1.
3. Memory: reconstruction 13900, capture 26200, stream 5C000 with length 13900 (2110..2116),
   210C and 210E = 9C80, 2118 = 1. Two reconstruction frames of 176×144 end just at 26200.
4. 2000 = width / 16 | (height / 16) << 5, and 2068.
5. Capture on: 2050 |= C008, 0940 |= 81.
6. 2022 = 21, 210A = (R & ~0400) & 0F3F, 0A08 bit 3 = 1, 2000 |= 1800, short header 2000 bit 10,
   H.263 2002 bit 9, 2002 |= 8000, 202C = 20.

**Input for 176×144** (A0ABD26C, S66 A15EE790): 003C bit 0 = 0, 0114 |= 8, poll 0A06 bit 3 until **0**,
without a limit; 2050 bit 15 = 0, 0940 bit 0 = 0, bit 2 = 1, 094C = factor, 094E bit 0 = 1,
2088 = low byte from the table, crop, 0940 bit 7 = 1, 2088 bits 14 and 15 = 1, 2050 |= C000,
0940 bits 0 and 7 = 1, 0114 |= 4, 003C bit 0 = 1. The panel shows it with 0220 = 8, 0222 = 28,
0224 = 82, 0226 = 87 and 2080 = 80C2.

| Zoom | 2088 low | Factor | Crop: left, right, top, bottom (hex) |
|---|---|---|---|
| 1 | 1C | 3 | 1C, 264, 0, 1DF |
| 2 | 55 | 2 | 56, 229, 31, 1AE |
| 3 | 0 | 2 | 90, 1EF, 60, 17F |
| 4 | 55 | 1 | CB, 1B4, 91, 14F |

**Events:**

| Status | Acknowledge | Meaning | Host's work |
|---|---|---|---|
| 0A06 bit 3 | 0A06 = 8 | camera frame ready | 2002 bits 13:12 = 2050 & 3; 2002 bit 0 for an intra frame; 202C = 81 or 1; start with 2002 \|= 4000 |
| 2020 bit 5 | 2024 = 20 | rate control | read 2040, 2104, 2106; new QP to 2070, or skip the frame with a pulse on 2002 bit 8 |
| 2020 bit 0 | 2024 = 1 | data ready | length = (2044 & 3FFF) × 4 bytes; 2102 bit 0 = 1; read register 2010 by DMA in halfwords; more than 3000 bytes is an error |
| 0A04 bit 4 | clear it by a read and a write | frame finished | next frame |

The chip does all of the block coding. The host adds the MPEG-4 headers and end code, or the short
header.

## Interrupts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 11 | The main line is resource 0D, rising edge: capture input 0 of CAPCOM1. The PMB8875 has that input on KP_IN5, the pin that the bsp calls CIF_INT on the S65 and CX75. | all | A0ABE7D8, S66 A096E58C (0D00); table A0CF6B18; bsp | code and bsp agree |
| 12 | The frame line is resource 1, external interrupt 1, falling edge; rising during a still. | all | the same (0100); table A0CF6914 | code |
| 13 | The frame line comes in on GPIO 39 (I2S3_CLK) with register value 3 (input function ALT2), external interrupt 1. | all | pin tables, [sgold-camera-s1d13716.md](sgold-camera-s1d13716.md#the-frame-line) | code |
| 14 | Enable 0A02: bit 0 debug group (0A06 and 0A08), 2 JPEG, 3 camera, 4 host, 7 card; bit 5 has no name. The stock uses 80 for the viewfinder, 04 during a still, 31 during video, where bits 4 and 5 bring the encoder's events. | all | A0ABDB80 | code; names from the bsp |
| 15 | Status 0A00, the same bits, read only. Each group is acknowledged at its source: 0A06, 0982 and 1004, 2024, or the card's registers. | all | A0ABDB80; bsp | code |
| 16 | The frame line is on only while something waits for a frame, and that wait has no limit (A0A8AC70). | all | A0A8AC70, S66 A12E4E1C | code |

A driver needs neither line for a first version: 0116 shows the capture's state, 0982 the encoder's. A
frame wait must have a limit; the stock hangs when the sensor stops.

## Differences

What one driver has to know for the four phones.

| Step | S66 (S65) | CX75, M75 | Comes from | Needed in board data |
|---|---|---|---|---|
| Chip | 706A | 706B; the stock halts on 706A | chip revision | no, accept both |
| Read access | memory test picks burst or slow | burst | chip revision | by revision |
| Register 0004 | not written | 00C0 after reset | not clear: chip revision or software | yes |
| Register 0014 | 1600, first wake 0600 | 1211, first wake bits 12 and 0 cleared | panel (bypass mode in bits 11:8) | yes |
| PLL 000E | 2840, 52.00 MHz | 1E48, 59.97 MHz | software's choice | yes |
| PLL wait | 11 or 25 ticks | 32 ticks | software | no, take the longer |
| Sensor clock 0100 | 1, 26.0 MHz | 6 / 1 / 9 by sensor | sensor | in the sensor's record |
| Bus divider | 1 | 0 | board | yes |
| Panel output | LCD2 serial, 0202 = 0800 | LCD1, 0202 = 0400 | panel | yes, the register set |
| Panel window | bypass, or register 0034 for controller 2D | bypass | panel | in the panel's driver |
| Line 6 in bypass | raised | not touched | board | yes |
| Viewfinder timer | refreshes the viewfinder | not started | software | no |
| Sensor register access | 8-bit data | also 16-bit data, 8-bit registers | sensor | in the sensor's record |
| Bus speed 0180 bits 10:8 | OR 7 | 7, id 11 sets 4 | sensor | in the sensor's record |
| Input format 0102 | 10 (id 7), 0 (id 6) | 0 | sensor | in the sensor's record |
| Sensor's still height | 960 | 1024 | sensor | in the sensor's record |
| Still windows | centred in 960 lines | centred in 1024 lines | sensor | compute them from the height |
| JPEG and video tables | – | identical | – | no |
| Viewfinder, overlay, encoder, FIFO, video and interrupt values | – | identical | – | no |

84 functions of the camera, encoder and bridge code are the same on both after addresses are
normalised. The others differ by inlining or by a row of this table.

## M75

292 of 337 functions of the CX75's bridge, camera, encoder and sensor code are identical in the M75 v25
when addresses are masked. In the others every differing word is a pointer with a constant shift. **The
only real difference is the mobile type that the hardware check expects** (1 on the CX75, 2 on the M75,
A0832C50). The tables compared (sizes, windows, JPEG, video) are byte-identical. One small function,
cam_adcm1700_set_streaming_flag, wasn't found; it belongs to a sensor that neither phone lists.

M75 address = CX75 address minus: E44 for A0A8xxxx, 954 for A0ABxxxx and A0ACxxxx, 504 for A0B1xxxx,
1DC for A0B9xxxx and A0BAxxxx, 1120 for A082Fxxx to A0831xxx, 1D44 for the data at A0CFxxxx to A0D1xxxx.

## The bsp's header and the emulator

The header names all registers of the camera, scaler, converter and JPEG path. It lacks these, which the
stock uses:

- 020C, 0800, 0802, 0804, 080A: only in the unused read of the scaler's output.
- 0988, 2010, 2020, 2024, 202C, 2040, 2044, 2104, 2108, 2118: the video encoder.

0950 and 0970 (effects) are in it as unknown, and the rest of the 2000 block only as
numbered MPEG-4 registers.

The emulator (pmb887x-emu-latest, qemu 0a9c588e71) models the chip as 706B with 448 KB of memory. It has
the register protocol, the memory port with its error flags and the serial bypass to the panel. **Every
other register is plain storage**: it reads back what was last written. The tests in `bsp/unit/s1d/s1d13732`
cover the camera, scalers, converter, JPEG and interrupts, but they describe the CX75's real chip. By the
model's source they can't pass in the emulator; they weren't run for this document.

| Part of the camera path | In the emulator |
|---|---|
| Reset, identity, PLL and register set-up | runs; clocks have no effect. A stock S66 also gets 706B |
| Sensor bus | the polls end at once and every read gives 0, so no sensor is found |
| Writing and reading chip memory | works |
| Window commands in bypass | work with serial bypass (0014 bits 11:8 = 4 or 6) and with the 1xx0 / 3xx0 / D000 commands. The CX75's 0014 = 1211 selects mode 2, which isn't modelled |
| Chip memory to panel (003A, 003C) | nothing is sent; 0038 reads ready |
| Viewfinder, overlay, scaler, capture | nothing |
| JPEG, FIFO, video | nothing; 0982 reads back FFFF and the FIFO level is 0 |
| Interrupt and frame lines | don't exist, so a wait without a limit hangs |
| 0A06 after a write of FF | reads FF: the stop's poll passes, the recording's poll never ends |

A test without a sensor can therefore check the order of the register writes from a trace, the error path
for a missing sensor and the time limits. Pictures need a phone or more of the model.

## Corrections to camera-stock.md

- The S66's bridge is an S1D13732 (706A), not an S1D13716. The service circuit's label S1D13732B01 is
  right, and the check (0000 & FC) = 68 fits it.
- "Preview", step 2: 0030, 0032, 0058, 005A, 005C and 003C bit 7 set the **panel** output (its clock, size,
  bus width, polarities and format), not the sensor's input. The sensor's input is 0102.
- "JPEG output": the second write to 0986 is 0602. The trigger also sets 0112 bit 6.
- "Preview", step 5 leaves out 2050 = 0304 (A12E621C).

## Differences in FW89

| Stock | FW89 | Why |
|---|---|---|
| The chip shows the view on the panel; two buffers | one buffer at B580, read and drawn by the CPU | FW89's screens lie over it |
| The encoder's and FIFO's events by interrupt | the status polled every tick | the interrupt line is the card's |
| 09A0 bits 10 and 1 cleared after an event | left alone | no effect at the values used, 0020 |
| Flash line, thumbnail, panel scaler during a still | left out | FW89 has no flash accessory and makes its own thumbnail |
| Memory read by DMA on SSC0 (S66 A096EF6C: F1100034 = 401, F1100030 = 801, F110005C = 3) | by DMA on the DIF, channel 1 receiving, channel 2 sending zeros | one bus for screen, card and camera. **Not proven on a phone**: a pattern is written to the chip's memory and read back when the camera opens, and word by word reading takes over if it differs |
| The frame line's edges only | after 1 s without an edge pictures are taken by time, 150 ms apart, with a line in the log | a silent line must not end the camera |
| Waits without a limit | limits, and a line in the log | the same |
| The chip sleeps between uses | it sleeps when neither the card nor the camera holds it | the same chip serves both |
| Video by the chip's encoder | by the CPU, from the view's pictures | the same files as on the other phones; slower ([video-recording.md](../video-recording.md#measured)) |

## Open questions

- What sensor id 11 is.
- What register 0004 does and whether revision 2 has it.
- Which of the capture unit's two small planes is Cb, and whether reading them during capture works.
- How the status bits of 0982 are cleared (see "Taking the picture").
- Frame rates of the sensors. They follow from the sensor tables and clocks above and weren't worked out.
- Whether an S1D13732 of revision 2 runs with the CX75's PLL value and bus rate.
