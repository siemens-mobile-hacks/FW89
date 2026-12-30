# Camera sensors of the SGOLD phones

Which of the sixteen SGOLD phones have a camera, which sensors their stocks look for, and how each
stock tells them what to do. The bridges in front of the sensors are in
[sgold-camera-s1d13716.md](sgold-camera-s1d13716.md) and
[sgold-camera-s1d13732.md](sgold-camera-s1d13732.md).

Read in Ghidra on S66 v34, CX65 v50, C75 v24, CX75 v25 and two M75 dumps, all at base A0000000.
Two tools cover the other phones and check the camera tables:

- `tools/re/stock_sgold_camera.py` finds the records, lists and tables and checks them against hashes
  (`--check`). It compiles the scripts from supplied dumps or the verified tables in
  `sgold-camera.json` from [FW89-stock-resources](../../third_party/stock-resources).
- `tools/re/sgold_camera_compare.py` runs the stock's functions and FW89's on the same modelled
  bridge and sensor and compares their accesses. The fourteen camera phones match with M75 v25
  as the M75 reference. The [older M75 dump](#m75-stock-revisions) differs during sensor startup.

Nothing here was tried on a phone. Numbers of registers and values are hexadecimal, sizes and ticks
(4.615 ms) decimal.

## Which phone has what

| Phones | Stock read | Bridge | Sensors, in the order they are tried | Picture |
|---|---|---|---|---|
| S66, S65 | v34, v58 | S1D13732, revision 2 | 7, 6 | 1280×960 |
| CX75, M75 | v25, v25 | S1D13732, revision 3 | 9, 10, 11 | 1280×1024 |
| CX65, CX70, M65, SL65 | v50, v56, v58, v53 | S1D13716 | 1, 8, 3 | 640×480 |
| C65, C6V | v56, – | S1D13716 | 5, 4 | 352×288 |
| C72 | v22 | S1D13716 | 12, 13 | 640×480 |
| C75, ME75, CF75 | v24, v22, v23 | S1D13716 | 12, 13, 1, 8, 3, 2 | 640×480 |
| SP65 | v58 | S1D13732 | none | none |
| SK65 | v50 | none | none | none |

**No stock knows a clip-on camera.** The accessory is a flash; the camera itself is built in or
missing. The list is chosen by the mobile type: S66 A0ABAF9C, S65 A12C982C, CX65 A128EB00, CX70
A11C77A4, M65 A128F3D4, SL65 A12985BC, C65 A11B871C, C6V A13623A4, C72 A11C17A0, C75 A0900028, ME75
A08FE9C0, CF75 A090666C, CX75 A0B13CF4, M75 A0B137F0, SP65 A12C86AC, SK65 A0A224B8.

## Sensors

Names are the stock's own strings where it has some, otherwise worked out from the registers.

| Id | Sensor | Address | Registers and values | Recognised by |
|---|---|---|---|---|
| 1 | unnamed VGA | 3C | 8 and 8 bits | 01, low four bits 0 |
| 2 | Agilent ADCM VGA | 53 | pages of 16-bit values | 0, bits 10:3 = 60 |
| 3 | S5X437 | 2D | 8 and 8 | 2F = 0 |
| 4 | ADCM1700 | 51 | pages of 16-bit values | answers at 0 |
| 5 | HAM49002 | 3C | 8 and 8 | 04 = 13 |
| 6 | SEMCO AU70 | 45 | 16 and 8 | its second register set, through 2221..2226 |
| 7 | OV9640 | 30 | 8 and 8 | 0A = 96, 1C = 7F, 1D = A2 |
| 8 | M64286 | 3C | 8 and 8 | F0 = 32 36 32 |
| 9 | OV9650 | 30 | 8 and 8 | 0A = 96, 0B = 51 or 52, 1C = 7F, 1D = A2 |
| 10 | MT9M111 | 5D | pages of 16-bit values | 00 and FF, 1419 to 143A |
| 11 | unnamed | 3D | 8 and 8 | 01, low four bits 3 |
| 12 | PO2030 | 6E | 8 and 8 | 00, 01, 02 = 20, 30, 3 |
| 13 | OV7660 | 21 | 8 and 8 | 0A = 76, 0B = 60, 1C = 7F, 1D = A2 |

The AU70 comes in three versions, told apart by 2225 and 222F; some of its tables depend on it.

### The record

One for each sensor, in flash; `records()` in the extractor finds them.

| Offset | Holds |
|---|---|
| 0, 2, 4, 6, 7 | id, width, height, bus address, register read by the probe |
| 8 | the input: on the S1D13716 bits 7:5 are the sensor clock's divider less one (register 100) and bits 4:0 register 102; on the S1D13732 only bits 4:0 count |
| 10 | probe; 1 when it is this sensor |
| 14, 18 | start, switch-off |
| 1C, 20 | set and get a property: 0 white balance, 1 brightness, 6 flicker |
| 24, 28 | write and read a register |
| 2C | look at the light |
| 30 | set the mode |

EEPROM block 0131 can replace the tables of the ids 6, 9 and 10. FW89 doesn't read it; the stocks' own
tables are used.

## Modes

| Mode | Used by the stock for |
|---|---|
| 0, 1, 2 | the view: normal, dim, dark |
| 3, 4 | a still: normal, dim (S1D13732) |
| 5 | nothing |
| 6 | a still with the flash |
| 7 | video |

Before the modes 0, 1, 2 and 7 the stock writes the white balance again (S66 and CX65 generation: also
before 3, 4, 5), except to the ids 6 and 7. Before mode 6 it writes white balance 3 (S66 A0B30C74, CX65
A126D4C4).

The brightness has seven steps that the stock names 0, 17, 33, 50, 67, 83, 100. White balance is 0
automatic, 1 indoor, 2 outdoor, 3 flash. Flicker is 0 for 50 Hz lamps and 1 for 60 Hz; the stocks of
the 1.3-megapixel phones choose it by the country of the network.

## Light

Each sensor's function at +2C reads the sensor's own exposure control and returns four bits: 1 bright,
2 dim, 4 dark, 8 dark enough for the flash. The ids 6, 7, 9 and 10 keep the last answer between two
thresholds. They start as bright (7).

| Id | Function | Rule |
|---|---|---|
| 1 | CX65 A12AD770 | V = 32 and 33 as one number. V < 300, or V < 750 when the view isn't dark: 1, else 4; from 750 also 8 |
| 2 | C75 A099B634 | V = register 80F × (813 + 814 × 100). V ≤ 6978 (dark view: V < 2710): 1, else C |
| 3 | CX65 A12AD00C | EC = 2, then 1E < 6D (dark view: 3F): 1, else 4; from 46 (dark view: 10) also 8 |
| 4 | C65 A11D124C | V as for id 2. V ≤ 960: 1, else 8 |
| 5 | C65 A11D1804 | E8 ≤ 24: 1, else 8 |
| 6 | S66 A0ABBE2C | by the last view mode, the lines (206A, 206B; 2062, 2063) and the gain 2064 |
| 7 | S66 A11D4014 | 0 bits 6:0 < 0D: 7, from 30: E |
| 8 | CX65 A12AC918 | V = C1 bits 6:0 and C2 bit 7 as one number, > 4D (dark view, 87 bit 6 clear: > 1F): 1, else C |
| 9 | CX75 A0B9F5BC | 0 < 9: 7, from 30: E |
| 10 | CX75 A0BA10D0 | 23F = 237 bits 9:5 and 2F > 1B7: E, else 7 |
| 11 | CX75 A0BA1C20 | 24 < 2A: E, else 7 |
| 12 | C75 A0AF6E3C | AC ≤ 3B: 8, else 1 |
| 13 | C75 A0AF6814 | 0 bits 6:0 > 38: C, ≤ C: 1 |

What the stock does with it:

| | S1D13732 (S66 A10A10C0, job C) | S1D13716 (CX65 A121907C, job E) |
|---|---|---|
| First look | 540 ticks after the view starts | 650 ticks |
| Then | every 54 ticks | every 650 ticks |
| Changes | when the answer changes: mode 0 if bright, 1 if dim, else 2. The view goes on | when two looks in a row say dark (to mode 2) or bright (to mode 0). The view stops and starts again |
| Still | mode 3 when bright, else 4; then one frame; afterwards mode 0 | the view's mode stays |

## Calculations

A still runs at another frame rate than the view, so some sensors' exposure is worked out anew. The
stock has code for it and FW89 its own version (`calculate()` in `siecamera_script.c`). The stock's is in the sensor's mode function:

| Sensor | Stock | What |
|---|---|---|
| 6 | S66 A0ABBF50 | lines, gain and period of the lamps from the view's exposure |
| 7 | S66 A11D405C | half the lines, or half the gain while there is some |
| 9 | CX75 A0B9F604 | the lines as whole periods of 105, the rest as gain |

The steps of a script are in `third_party/siecamera/doc/epson.md`; the layouts of the tables are the
comments in `stock_sgold_camera.py`.

## M75 stock revisions

The older `M75.bin` (`81f0bdcb4d5c9bf3` SHA-256 prefix) and M75 v25 both try sensors 9, 10 and 11,
in that order. The camera list selectors are A0B0FA2C and A0B137F0 respectively. The v25 sensor
records and tables produce the same FW89 scripts as CX75 v25.

| Sensor | Older M75: record, start, initial table | M75 v25: record, start, initial table |
|---|---|---|
| 9 (OV9650) | A0D0C414, A0B9AEFC, A0D0C448 (268 bytes) | A0D10388, A0B9ECC0, A0D103BC (268 bytes) |
| 10 (MT9M111) | A0D0C9A4, A0B9C0D0, A0D0C6EA (436 bytes) | A0D10984, A0B9FE94, A0D106BE (444 bytes) |

The older OV9650 record has 30 at +8, so the bridge gets 10 at 0102. The v25 record has 20, so the
bridge gets 0. The table lists at A009E480 and A009E908 point to different OV9650 startup data.
The MT9M111 startup data differs as well.

The extractor accepts the older MT9M111 tables and does not recognize the older OV9650 list, so the
build uses the full CX75 profile for this dump. The modelled comparison with `M75.bin` records 301
matches and eight startup differences across sensors 9 and 10. M75 v25 matches in all 477 comparisons.

## Not proven

- The names of the ids 1 and 11.
- What the sensors really answer: the comparison runs on a model, which answers what the stock's own
  probe asks for.
- Whether the older OV9650 bridge setting is required on any physical M75.
