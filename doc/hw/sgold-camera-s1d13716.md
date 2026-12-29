# Camera behind the S1D13716

How the stocks of the CX65, CX70, M65, SL65, C65, C6V, C72, C75, ME75 and CF75 drive the camera: their
display bridge is an Epson S1D13716 with registers of 8 bits. The S66, S65, CX75 and M75 have the bigger
S1D13732 ([sgold-camera-s1d13732.md](sgold-camera-s1d13732.md)). The sensors are in
[sgold-camera-sensors.md](sgold-camera-sensors.md).

Read in Ghidra on CX65 v50, whose addresses these are unless a phone is named, and compared with the other nine
by running them (`tools/re/sgold_camera_compare.py`). Register numbers, values and addresses are
hexadecimal. A tick is 4.615 ms. Nothing here was tried on a phone.

The functions are the same instructions in the CX65, CX70, M65, SL65, C65 and C6V. In the C72, C75,
ME75 and CF75 the wake, the sensor's power-up, the viewfinder's start and the still were compiled anew;
what they write is the same.

## Transport

| Fact | Source |
|---|---|
| The bridge is on SSC0 (the stock's bus 1), 8-bit frames, rate divider 1 at the wake. `bridge_init` (A126CF8C) reaches it through the DIF, so both controllers are wired to it | A126C250, A126CF8C |
| Pins: GPIO 23 and 24 carry function 1 for the DIF, 2 for SSC0; GPIO 63 likewise. GPIO 5 is the chip's interrupt | A128D500 |
| Lines: 54 bridge select, 55 panel bypass (low = the host talks to the panel), 25 register select (RS), 27 reset, 26 panel select | lcd_gpio, [sgold-board-facts.md](sgold-board-facts.md) |
| Register write: 40 with RS low, number low, number high with RS high, 80 with RS low, value with RS high. Select goes high and low before each byte | A128D8E8 |
| Register read: C0 instead of 80, then one byte is clocked in | A128D5F4 |
| Memory: address in registers 20, 21, 22, index 28, then C0 with RS low and the bytes with the select held. A transfer may be DMA | A128E158, A128E20C; A128DFC4, A128E090 |
| Rate while the viewfinder runs: by the panel's interface type (panel structure +0C) | A126CD34, A128DF40 |

**FW89 uses the DIF for all of it**, as its display does. SSC0 would need the pins changed at every
turn between camera and screen.

## Order

### Wake and sleep

Wake A126C250 (C75 A0885E80):

1. Clock on, reset low, 255 STM ticks, high, bypass off, bus set up.
2. 4C = 3, 18 = 1, 14 = 0, 10 = E6, 11 = C1, 12 = 20, 15 = 20, 16 = 0, 18 = 5; 22 ticks.
3. 14 = 11, 18 = 4, 64 = 2, 60 = 3, 100 = 1. Registers 0 and 1 are read once.
4. The panel's side: 15 bits 2:0, 48, 4C bit 6, 224..226, 240..246. **FW89 leaves it out**, because the
   chip never drives the panel there.

On the C75's generation panel code 10 skips the reset pulse. Sleep A126C3E4: 64 = 0, 60 = 0, 14 = 10, 18 = 5,
18 = 1, bypass on, clock off.

### The sensor's supplies

A126D378 (C75 A08871C4): 64 bit 1 = 0 (reset), 64 bit 0 = 1 (supplies), 72 = 6, 6 ticks, 104 bit 0 = 1
(clock), 6 ticks, 64 bit 1 = 1, 98 ticks, bus speed 0, 80 bit 7 = 1 (bus on). Then the sensors' probes. For
the one found: 100 = record bits 7:5, 102 = record bits 4:0, 108 = 18, and its start function. When none
answers: 104 bit 0 = 0, 64 bit 0 = 0, 72 = 4.

The bus master is the S1D13732's at 80 instead of 180: 88 the byte, 84 the condition (3 start, 4 none, 1
stop), 82 the command (1 send, 3 and 7 receive), 86 the received byte. 80 bit 3 is polled without a limit. 15
bits 6:3 are the speed: 40, 20, 10 (hexadecimal register values) for 0, 1, 2. In a read the first generation
sends the register number without a stop after it, the C75's with one.

### View

A126CC8C: picture address 224..226 = 0; 202 bit 0 = 0; 20C = reduction; window 204..20B (left, top, right,
bottom, low byte first, the last pixel included); 210 = 1; 202 = 81, then 1; 108 = (R & F7) | 6; wait for a frame.
End A126CEB4: 108 = (R & FB) | 8 and one frame.

The view is a crop of n × 128 by n × 96 pixels of a 640×480 sensor (n × 116 by 96 of a 352×288 one),
reduced by n: zoom 1 to 5 is n = 5 to 1 (3 to 1). The window starts at the sensor's first pixel at zoom 1 and
is centred in that area from there on (A128E774).

The picture lands at the start of the chip's memory as RGB565, **low byte first**, the CPU's own order.
Measured on an SL65 (2026-12-29): FW89 took it as high byte first until then, and the viewfinder and the
videos were blue noise. The same pixels with their bytes exchanged are the picture: the mean difference
between neighbours in the screenshot falls from 93 to 11, and the colours are the still's.

### Still

A126C8EC (C75 A0886510):

1. Address and window as for the view, reduction by the size.
2. 300 = FF, 800 bit 0 = 1, 1002 = 80, 1000 = 1 (2 for video), 100A = 100C = 0, 1006 = 6, 1008 = 3C, width
   1012/1014 and height 100E/1010, high byte first; 820/821 = the limit divided by 2 (14000 bytes); 800 = 81,
   802 = 804 = FF.
3. The six JPEG tables (A128E97C), a byte in each second register: 1200, 1280 divisors, 1400, 1440, 1600, 1640
   Huffman.
4. 80A bits 2:1 = 1, 80C bit 3 = 1, 302 bit 3 = 1; one frame.
5. 810 = 1, 1002 = 1, 108 = (R & F7) | 2: one frame is taken. At most 110 ticks.
6. The interrupt's handler reads 802 and 804: done is 802 bit 1, too long 804 bit 3 or 802 bit 2. It reads 1004,
   writes 802 = 804 = FF and reads the length from 81C..81E and the file from the start of the memory by DMA.
7. Too long and not a flash picture: one frame, 800 = 81, the coarse tables, and steps 5 and 6 once more.
8. 80A = 0, 80C = 0, 302 bit 3 = 0, 802 = 804 = FF, 1002 = 80, 1000 bit 2 = 0, 800 bit 7 = 1, then bit 0 = 0.

The divisors are those of the JPEG standard (ITU-T T.81 Annex K) at quality 80, 75 and 25 for the settings 0,
1 and 2; with a 352×288 sensor at 90, 90 and 25. The flash and video use three quarters of the standard's. The
Huffman tables are the standard's too. FW89 therefore computes them.

### Video

A126CB3C: sensor mode 7, encoder mode 2, one JPEG after another; the host makes a file of them. FW89
encodes video itself from the view's pictures, as on the other phones.

## The frame line

The chip's frame signal is on **GPIO 39 (I2S3_CLK), register value 0003, which is input function ALT2:
external interrupt 1**, falling edge. (The PCR's field counts from 1: 1 is ALT0. FW89 selected ALT3 until
2026-12-29, so no phone ever saw an edge. SGOLD2 has EXTI1 on ALT2 of the same pin.) The
pin tables of all 14 phones with a camera and of the SP65 have it: S66 A163AF2C, S65 A13155D0, CX65
A12EE880, CX70 A123DF14, M65 A12EE5A4, C65 A122A6F0, C72 A1237C84, SL65 A12F4C38, C75 A0A10ADC, ME75
A0A0F080, CF75 A0A18DCC, CX75 A0CFEC94, M75 A0CFCF50, SP65 A130F218. The SK65's hasn't. No other pin of
these tables is without a user, and the stock waits for its frames on the resource of that interrupt
(A126BF00, no limit).

## Differences in FW89

| Stock | FW89 | Why |
|---|---|---|
| SSC0 | DIF; a memory pattern read back when the camera opens chooses DMA or word by word reading | one bus for screen, card and camera. **Not proven on a phone** |
| The chip puts the view on the panel | the picture is read and drawn by the CPU | FW89's own screens lie over it |
| Panel registers set at the wake | left out | nothing uses them |
| Waits without a limit | limits, and a line in the log | a sensor that stops must not hang the phone |
| Video as JPEGs from the chip | H.263 or MPEG-4 by the CPU | the same files as on the other phones |

## The emulator

It has the register protocol through the DIF, with a fault in it, but no camera, no frame line and no SSC0
function of the DIF's pins ([emu-gaps](../emu-gaps/2026-12-27-sgold-bridges-without-camera.md)).
