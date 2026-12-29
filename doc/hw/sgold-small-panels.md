# SGOLD panels: how the stocks tell them apart and drive them

## Summary

Every 65- and 75-series SGOLD stock except the S1D13732 (Sirius) ones carries the same display
driver set. A table of display types gives each type a driver code, nine driver functions and the
visible size. At start the stock picks the type from its mobile type and, on most phones, one or two
display straps read on DIF signal pins. C65 and C72 drive a 130x130 panel with 16-bit
register words (code 0x28, the bsp's LH15KAH2). SL65 drives a 130x130 panel with byte commands
(code 0x2A, the bsp's L2F50250). The CF75's main 128x160 panel gets S6B33B2 byte commands
(code 0x39). All five start the S1D13716 in 8-bit mode (40/4C/00/80/03).

The selection also allows other panels. FW89 makes the same choice at start and drives every one of
them ("Selection"). A C65 with other straps gets code 0x29 or 0x2F (both
130x130). A C72 with GPIO52 low gets 0x36 (128x128). A CF75 with both straps low gets 0x37
(128x160). `tools/re/stock_display.py` reads the type table from every dump, and `--check`
compares it with `tools/boardgen/r65_display.py`. `tools/re/stock_panel.py` runs a stock in the
emulator with other straps or another panel wire and prints the words it sends;
`test/emu/sgold_panels.py` compares them with FW89's.

Inputs (SHA-256 prefixes): the clean C65v56, C72v22, SL65v53 and CF75v23 of
`/workspace/fullflashes/clean-fullflashes` (CF75v23 `445b2fa47a6c2a78`). The run of
`stock_display.py` covered all 94 distinct SGOLD dumps of the owner's collection. Traces come
from pmb887x-emu 2f6ddc8e2e (build-fresh, its bsp) on disposable copies.
The trace options were `--trace-io DIF,GPIO[,DMAC] --trace-log GIMMICK,LCD0[,DIF] --trace-time`, with 25-30 s per run.
Times are guest times from the first display GPIO write. Values are hexadecimal.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | The display state machine `lcd_state_machine` decodes the mobile type (`hwid_get_mobile_type`, record +0x2A), stores it at +0x0E of its state and picks the detection in one state. | all 65-series | C65 A1195000 (A1195078..A11952EC), A1195F38/A119611C store; SL65 A1279CD4; CF75 A08916B4 (type at +0x10, A089173C) | from stock code |
| 2 | C65 (mobile type 7) reads signal 1 (GPIO26 DISPLAY_CS1) and signal 8 (GPIO52 DISPLAY_RESET) as inputs. Both high gives display type 5, 0 and 1 gives type 3, anything else type 7. Types 0/4/5/6/14 drive signals 0 and 10 and read signal 1 (types 0, 1, 2, 6). Types 11/12 take type 4. Others stop with "PCB type unknown" (A11955BC) and type 0x63. | c65, c6v | C65 A1195108..A1195190, A1195194..A1195264, A11950D0, A11952D8; trace: GPIO26/52 to input at 20.09 ms, read at 63.81 ms by A1158404 (LR A11C1F04) | from stock code + trace |
| 3 | The type table is made of 56-byte records: index, driver code, nine driver functions, then three data pointers. In the third structure +0x14/+0x18 hold the visible width and height, and +0x20..0x28 the contrast default, minimum and maximum. A second table of the same shape follows for the sub display. | all 65-series, C75 family | C65 A121FB6C (main), A121FD2C (sub); C72 A122B4D8/A122B7B0; SL65 A12E8890/A12E8A50; CF75 A0A00D84/A0A0105C; the state machine reads entry+4 and calls entry slots (A11952F0..A1195330) | from stock code |
| 4 | Main table of C65, C6V, SL65, CX65, CX70, M65 and SK65 (8 types): 0 = 26 132x176, 1 and 2 = 2C 132x176, 3 = 29 130x130, 4 = 2A 130x130, 5 = 28 130x130, 6 = 2D 132x176, 7 = 2F 130x130. C72, CF75, C75 and ME75 add 8 = 37 128x160, 9 = 39 128x160, 10 = 3C 132x176, 11 = 3D 132x176, 12 = 36 128x128. One CF75 dump has 12 types (no 36). S65, S66 and SP65 have 7 types (26, 27, 2C, 29, 2A, 28, 2D), all marked 132x176. | see fact | `stock_display.py` on all 94 dumps | from stock data |
| 5 | Sub table: 26 and 2D 132x176 on every 65-series stock. C72, CF75, C75 and ME75 also have 38 96x64 (types 8-11) and 36 128x128 (type 12). | see fact | `stock_display.py` | from stock data |
| 6 | CX75 and M75 stocks (S1D13732) have no such table. | cx75, m75 | `stock_display.py` | from stock data |
| 7 | C72 (mobile type 14) sets signal 8 (GPIO52) to input, waits and reads it. High gives type 5 (28, 130x130), low gives type 12 (36, 128x128). | c72 | C72 A11A1D0C..A11A1D44, A11A1CFC, A11A1FBC; trace: GPIO52 input at 30.10 ms, read 74.41 ms (A1161E9C) | from stock code + trace |
| 8 | SL65 (mobile type 11) takes type 4 (2A) without reading a strap. Its switch sends types 11-13 there. | sl65 | SL65 A1279CD4 jump table, A1279D24 | from stock code |
| 9 | CF75 (mobile type 10) sets signals 1 (GPIO26) and 2 (GPIO18 DISP_CS2) to input, waits and reads both. Both low gives type 8 (37, 128x160), anything else type 9 (39, 128x160). The emulator reads GPIO26 high and GPIO18 low, which gives type 9 (the bsp's "display code 9"). | cf75 | CF75 A0891A50..A0891AA8; reads at 35.87 ms (LR A0914B54) | from stock code + trace |
| 10 | DIF signal numbers map to GPIOs: 1 = GPIO26, 8 = GPIO52 (C65), 2 = GPIO18 (CF75). | c65, cf75 | C65 `lcd_if_signal_read` A11C1EAC; CF75 A0914ADC; traces | from stock code + trace |
| 11 | All five start the bridge identically. GPIO52, 55 and 27 go low and 54 is set up. GPIO63 goes to 0002, 23/24 to 0210, and 25/26/58 to 0700. DIF CLC 100 and CON 8000 follow, then CON 0, BR 1 and 8-bit mode. After 256 us GPIO27 and GPIO55 go high, then 40/4C 00/80/03 are sent: RS low for 40 and 80, RS high for the rest, GPIO54 low around each byte. GPIO55 then goes low. None sends the 16-bit 00/14/1600. | c65, c72, sl65, cf75 | C65 A1158128..A115813C, A11C1204..A11C17B4, A11583EC; SL65 A1243794, A12A10A4, A1243A50; CF75 A07EBA44, A0913E80, A07EBD00; C72 A1161BC8, A11CC2C8 | trace |
| 12 | The DIF mode switch always writes CON 4000, 4030, then BR when it changes, then 74030/7C030 for 8-bit or F4030/FC030 for 16-bit (MSB first). | c65, sl65, cf75 | `dif_set_mode` C65 A11C15B8 (A11C1654..A11C17B4); SL65 A12A14F4, A12A1DE4; CF75 A09142F0, A0914B94 | trace + stock code |
| 13 | Code 28 (C65, C72) sends 16-bit words at BR 3, RS high, as register<<8 \| value. GPIO26 and GPIO58 go high then low around every word. The init list, window and pixel phase are in "What FW89 needs". | c65, c72 | `lcd_28_init` C65 A11BC64C (constants 8000, 8100, 0E00, C000 at A11BC78C..A11BC9E4); trace at 91.50 ms | from stock code + trace |
| 14 | C72's code 28 init differs from C65's in word 11 (4A00, C65 7100). It ends without the C65's 1851 0401 0500 and sends 1851 124A after the first fill. Both stocks re-send the init list (without window and pixels) every few seconds, with words 11-17 changed to 5600/4A00 041A 0500 512E 0000 00A0. | c65, c72 | traces at 10.2, 13.7, 17.0 s (C65), C72 at 102.1 ms | trace |
| 15 | Code 2A (SL65) sends byte commands with RS low and parameters with RS high, at BR 2. GPIO58 (the bsp's DISPLAY_CS1) and GPIO26 go low once for a burst. | sl65 | `lcd_2a_l2f50250_init` SL65 A129BA64 (B0, CA, 98, 82, 0B, 80, B1, 3A 05, 11, 29); trace at 33.37 ms | from stock code + trace |
| 16 | Code 39 (CF75 main) sends every command and parameter byte with RS low at BR 2. GPIO26 and GPIO58 pulse around every byte. Pixels go as 16-bit words with RS high. 51 is sent once, after the first full frame. No 50 (display off) or 2D (standby) was seen in 30 s. | cf75 | `lcd_39_s6b33b2_init` CF75 A090DCF4, writer A090E730; trace 70.25 ms, 51 at 182.98 ms, 10.26 s, 15.58 s, 20.76 s | from stock code + trace |
| 17 | The CF75 outer display uses GPIO18 (DISP_CS2) as its select, with DIF CON 7C050 (8-bit, other clock phase) and 16-bit pixels with CON BC050. Its commands are RS low, parameters RS high: D1, 94, 20, 82, CA, FB, 81, BC, BB, F7, F2, 15, 75, 5C, AF, A7. | cf75 | trace 382.98..444.34 ms | trace |
| 18 | Code 29 sends 16-bit command<<8 \| parameter words. Its init list is 2C00, 0201 (0205 in variant 1), 1030, 2001, 2201, 2405, 260F, 2800, 2A00 \| contrast, 3001, 3201, 3482, 4000, then 5500 or 5637 574B 5501, then 5100. This is the S6B33B-family command set. | c65 (straps 0/1), all type-3 phones | `lcd_29_init` C65 A11BE100, literals A11BE7F4..A11BE81C | from stock code |
| 19 | Code 2F sends byte commands: 3A 05, 26 01, 2A 01 82, 2B 01 82, 36 10, 35 01, 25, B6 04 6A 22, B7 11 02 15, BA 3C 02, BB DC, B1 03, BC 10 05 40 22, BE 81, C0 00, C1 21, C2 00, B3, B4 and 2D (each followed by a table of 17 or 20 entries), 11, 29. | c65 (other straps) | `lcd_2f_init` C65 A11B8884 | from stock code |
| 20 | Code 37 uses the CF75 outer display's command set (fact 17: D1 94 20 82 CA FB 81 BC BB F7 F2 15 75 5C AF A7 A8 A9 AE 8E). Code 36 uses byte commands 25, 11, 20, 38, 13, 36 00, 3A 05, B4 03 08 0B 0E, B5 03 08 0B 0E, BA 07 0D 11, 30 33 47, BA 07 20 39. | cf75, c72 (other straps) | `lcd_37_init` CF75 A09102DC (writers A0910A5C/A0910A9C, driver A0910128..A0910968); `lcd_36_init` CF75 A090A5A0 | from stock code |
| 21 | Every traced frame was a full window; no sub-rectangle window was seen in 25-30 s on any of the four. A full frame is sent by DMA channel 1 (control 14281FF0, as on the S66), the first word by the CPU. | c65, c72, sl65, cf75 | traces; C65 DMA A1157A34 / DIF_DMAE A11C2930 | trace |
| 22 | The stock frames are correct images. Rendering the C65 frame's 16900 RS-low words 130 wide gives an upright image, and so does the CF75's 20480 RS-high words at 128 wide. | c65, cf75 | DIF_TB words of the traces at 24.31 s (C65) and 3.37 s (CF75) | trace |
| 23 | The waits in the detection are multiples of the stock's delay unit: for example, signal 8 is read 43.7 ms (about ten 4.615 ms frames) after it became an input. Times below are as traced. | all | C65 A1195120 (wait 0A), trace 20.09 / 63.81 ms | trace |

## Ghidra names

Projects created for this topic (raw import at A0000000, ARM v5t LE, wiki options through
`SiepatchPrepare.java`, auto-analysed headless; no RAM dumps): `/workspace/ghidra-projects/C65`
(`/C65v56.bin`), `SL65` (`/SL65v53.bin`), `CF75` (`/CF75v23.bin`), `C72` (`/C72v22.bin`, not named).
Functions were also created at every descriptor slot of both tables in C65, SL65 and CF75.

| Project | Address | Name | Evidence |
|---|---|---|---|
| C65 | A11518CC | `hwid_get_mobile_type` | returns record +0x2A (sgold-hwid.md fact 4), the selector stored by fact 1 |
| C65 | A11518FC | `hwid_check` | compares +0x2A with 7, message at A1151990 (`stock_hwid.py`) |
| C65 | A1195000 | `lcd_state_machine` | state jump table A1195030, detection state, descriptor calls |
| C65 | A11C1EAC | `lcd_if_signal_read` | signal → GPIO id, read by A11583F4; trace reads GPIO26/52 |
| C65 | A11C1DB4 | `lcd_if_signal_set` | signal → GPIO id, written by A11583C0; trace GPIO52/25 writes (LR A11C1EA8) |
| C65 | A11C1B04 | `lcd_if_signal_mode` | called with (1,0)/(1,1) around the strap reads |
| C65 | A11C2028 | `lcd_if_write_word` | calls the DIF word writer through state +0x14; every init word |
| C65 | A11C0DEC | `dif_tx_word` | writes DIF_TB at A11C0E88, polls CON at A11C0E8C |
| C65 | A11C15B8 | `dif_set_mode` | the CON/BR sequence of fact 12 |
| C65 | A11BC64C | `lcd_28_init` | slot 1 of type 5, the traced init words |
| C65 | A11BE100 | `lcd_29_init` | slot 1 of type 3, fact 18 |
| C65 | A11B8884 | `lcd_2f_init` | slot 1 of type 7, fact 19 |
| SL65 | A129BA64 | `lcd_2a_l2f50250_init` | slot 1 of type 4, the traced B0/B1/3A/11/29 |
| CF75 | A08916B4 | `lcd_state_machine` | fact 9 |
| CF75 | A0914ADC | `lcd_if_signal_read` | signal → GPIO id table; trace reads GPIO26/18 (LR A0914B54) |
| CF75 | A09146C0 | `lcd_if_signal_mode` | fact 9 |
| CF75 | A09149D4 | `lcd_if_signal_set` | signal 8 low/high around the reset (A0891B28..A0891B44) |
| CF75 | A090DCF4 | `lcd_39_s6b33b2_init` | slot 1 of type 9, the traced S6B33B2 bytes |
| CF75 | A09102DC | `lcd_37_init` | slot 1 of type 8, fact 20 |
| CF75 | A090A5A0 | `lcd_36_init` | slot 1 of type 12, fact 20 |

## What FW89 needs

The driver is `hal/src/dif/sgold_display.c`. The board data (`tools/boardgen/r65_display.py`) names each
board's usual panel; the one found at start replaces it, with its size, and the log names it
(`sgold: panel strap… code XX`). When the straps answer nothing the stock knows, the usual panel stays.

### Selection

| Phones (mobile type) | What the stock reads | Panel codes |
|---|---|---|
| S66, S65, SP65, CX65, CX70, M65, SK65 (0, 4, 5, 6, 15) | GPIO26 as an input, about 18 ms after each step: RS (GPIO25) low, RS high, the data line (GPIO24) low, then high | 0 with RS low and high: 26. Low, then high on the data line: 2D. Else 2C (its 1, x answer is called 27 on the S65 and S66) |
| C65, C6V (7) | GPIO26 and GPIO52 | 1, 1: 28. 0, 1: 29. Else 2F |
| C72 (14) | GPIO52 | 1: 28. 0: 36 |
| SL65 (11) | nothing | 2A |
| CF75 (10) | GPIO26 and GPIO18 | 0, 0: 37. Else 39 |
| C75, ME75 (9, 13) | GPIO26, 10 ticks (4.615 ms) after the data line goes low, then high | 1 with it low: 3D. 1 with it high: 3C. Neither: an error and code 36; FW89 keeps 3D there |
| CX75, M75 (1, 2) | GPIO26 after the bridge's SPI header (0060) selects one wire at a time: C0, E0, C1, 2 ticks each | C0 (FPDAT6): 31. E0 (FPDAT5): 30. C1 (FPDAT0): 32. None: 31; FW89 keeps the usual one |

The probe of the first row is the same code in the CX65 (A126E548), CX70 (A11A8F38), M65 (A126EE08) and
SK65 (A09DC5A4) stocks; S66 A0AAA160, S65 A12A5A04; C75 A08885CC; CX75 A0AC51E0 (table A0CF8858).

### Contrast

Every panel takes the phone's calibrated contrast v: EEFULL block 5007, byte 0 (version 0; 7F when
the block is missing). EEFULL is at A0220000 on layout A and at A1FC0000 on layouts B and the SK65.

| Code | Word sent |
|---|---|
| 28 | word 11 of the list: (D5 - v) << 8 |
| 29 | 2A00 or (131 - v) and FF |
| 2F | 25: BB - v |
| 36 | 25: C0 - v |
| 37 | 81: 8C - v, 05 |
| 39 | 2A: 106 - v |
| 2A | a v outside 6A..8C counts as 7F. 7F sends nothing; else BE 9C (below) or BE 9D (above), one more time than the distance from 7F, one tick each, then 10 ticks |

Readers: C65 A11BD514 (28), A11B989C (2F); CF75 A090E6E0 (39), A0910A18 (37); SL65 A129BDF0-A129BEDC.
The init lists below show the values of the dumps they were traced with.

### Not proven

- Codes 2D and 3C can't be selected in the emulator (its strap inputs don't follow the data line). FW89's
  words for them come from the stocks' code.
- Codes 26, 29, 2F, 36, 37 and 30 send the stock's words in the emulator, where no model of these panels
  exists or shows them, so no picture was seen. 26 was seen on a tester's CX70.
- No other panel than the CX70's 26, the S66's and the S65's was seen on a physical SGOLD phone.

### Bridge setup (all five)

| Step | Pins and DIF | Wait |
|---|---|---|
| 1 | GPIO52 low, GPIO55 low, GPIO27 low, GPIO54 set up; GPIO63 0002; GPIO23/24 0210; GPIO25, 26, 58 high | — |
| 2 | DIF_CLC 100, CON 8000, LCD_UNK9C 0, TXFCON 0101, SYNC_CONFIG 0, PBCCON 0, CON 0, BR 1, 8-bit mode (fact 12) | — |
| 3 | GPIO27 high, GPIO55 high | 256 us after step 2 |
| 4 | GPIO54 low/high around each byte: RS low 40, RS high 4C, RS high 00, RS low 80, RS high 03 | — |
| 5 | GPIO55 low; about 5.6 ms later GPIO63 0204 | — |

### Code 28, 130x130 (C65, C6V, C72; bsp LH15KAH2)

| Step | Values | Wait |
|---|---|---|
| Detect (C65) | GPIO26 and GPIO52 to input (0300/0100), read both after 43.7 ms: both high selects this panel. On C72 only GPIO52 is read (fact 7). GPIO26 back to output high. | 43.7 ms |
| Reset | GPIO52 output low; 1.9 ms later DIF 16-bit with BR 3; GPIO52 high 4.6 ms after it went low | then 23.1 ms |
| Word framing | each word: GPIO26 and GPIO58 high, then low, RS (GPIO25) high, the word, wait for DIF not busy | — |
| Init | 8000 0682 0101 0082 8100 0117 0000 0000 009D 0E03 7100 (C72 4A00) 0400 0500 502E 0000 0015 1AA0 0003 070B 0F13 171B 1F23 272B 2F33 373B 303F C000 0307 0B0F 1317 1B1F 2327 2B2F 3337 3B50 3FE0 0003 070B 0F13 171B 1F23 272B 2F33 373B 703F | no waits inside |
| Display on | C65: 1851 0401 0500 after the list; C72: 1851 124A after the first frame. FW89 sends 1851 after the list on all three and no 124A | — |
| Window | 04xx X start, 05xx Y start, 06xx X end, 07xx Y end (inclusive), then 1B00; full frame: 0401 0500 0682 0781 1B00 | — |
| Pixels | RS low, RGB565 16-bit words, MSB first, row by row from the window's start | — |
| Visible area | GRAM columns 1..130, rows 0..129 (the stock never writes column 0 or 131) | — |
| Refresh | every few seconds the init list again, with words 11-17 changed to 5600 (C72 4A00) 041A 0500 512E 0000 00A0 (fact 14). FW89 doesn't send it. The C72 also sets its first window once before display-on | — |

### Code 2A, 130x130 (SL65; bsp L2F50250)

| Step | Values | Wait |
|---|---|---|
| Detect | none (mobile type 11) | — |
| Reset | GPIO52 low from the bridge setup; set to input (0100) to release it | 11.6 ms low, then 11.2 ms |
| Mode | DIF 8-bit, BR 2; GPIO26 and GPIO58 low for the whole burst | — |
| Framing | command byte with RS low, its parameters with RS high | — |
| Init | B0: CA 00 A6 98 82 0B 00 80 | — |
| | B1: 00 20 10 01 00 10 10 10 10 20 40 82 08 44 21 12 24 92 95 2A 95 6A DB BF FF 00 00 00 00 00 00 00 | — |
| | B2: 08 04 04 01 01 02 02 02 04 08 10 21 08 22 11 11 24 49 25 29 52 AA D6 DF FF 00 00 00 00 00 00 00 | — |
| | 36: 00; 3A: 05; 2A: 01 83; 2B: 01 83; 11 | 2.49 ms |
| | BE: 9D, five times | 4.61 ms between, 50.77 ms after the fifth |
| Display on | 29 | — |
| Window | 2A: x1 x2; 2B: y1 y2 (inclusive); 2C; full frame 2A 01 82, 2B 01 82, 2C | — |
| Pixels | DIF to 16-bit, RS high, RGB565 MSB first; back to 8-bit afterwards | — |
| Visible area | GRAM columns 1..130, rows 1..130 | — |

### Code 39, 128x160 (CF75 main; S6B33B2)

| Step | Values | Wait |
|---|---|---|
| Detect | GPIO26 and GPIO18 to input, read after 7.7 ms: not both low selects this panel (fact 9) | — |
| Reset | GPIO52 low from the bridge setup | 37 ms low, then 11.3 ms |
| Mode | DIF 8-bit, BR 2 | — |
| Framing | every byte with RS low; GPIO26 and GPIO58 high, then low, around each byte | — |
| Init | 2C; 02 01; 20 0F; 26 01; 26 09; 26 0B; 26 0F; 28 02; 2E; 45 00; 53 00; 10 22; 40 00; 22 22; 24 22; 2A 79; 2B 80; 34 10; 36 01; 53 00; 55 00 | no waits |
| Window | 43 c1 c2 (columns), 42 r1 r2 (rows), inclusive; full frame 43 00 7F, 42 02 A1 | — |
| Pixels | DIF to 16-bit, RS high, RGB565 MSB first | — |
| Display on | 51, once, after the first full frame | — |
| Visible area | columns 0..127, GRAM rows 2..161 | — |
| Outer display | leave GPIO18 high; the main panel needs nothing from it | — |

## 132x176 panels

From CX70v56 (a tester's phone and the dump; type table A1231D18, fact 4's codes). The other stocks of
the first row of "Selection" send the same words.

| GPIO26 answers | Code | Panel |
|---|---|---|
| 0, 0 | 26 | 132x176, commands BC CA CB CC CD D0 94 15 75 AA AB AF, pixels after 5C |
| 0, 1 or 1, x | 2C | the LR38826 (the emulator's: 1, 1) |
| 0 then 1 on the data line | 2D | 132x176, index and data by start bytes 74 and 76 |

Init, frame and switch-off words were read by running the stock's routines (init A11CA3AC, A11CC8E0,
A11C9364; draw A11CA6A8, A11CCBA4, A11C9CA0) under Unicorn with a stock RAM snapshot. FW89's built
driver sends the same init words for all three (176, 35 and 210 words). Code 26 uses DIF CON
FC050, 2D 7C030 with FC030 for pixels. GPIO58 moves with GPIO26 at every select. The tester's phone
answers 0, 0 (code 26) and shows FW89 correctly; 2D was never seen on hardware.

Code 3C on the C75 is the PCF8882 with its own init list (C75 A090641C); 3D is the SSD1286. The CX75's
and M75's panels behind the S1D13732 are in [sgold-sirius.md](sgold-sirius.md).

## Switch-off

The fifth word of a type table's record (+0x10) is the panel's off function, called at a switch-off
(`display_call_controller_off` SL65 A127B160). Read from the code of 7 stocks (S66v34, SL65v53, C65v56,
C72v22, C75v24, CF75v23, CX70v56) with the tracer of `tools/re/stock_panel_rest.py`; each code has the
same words in all of them.

| Code | Words |
|---|---|
| 2A, 2F | 28, 12 ticks, 10 (SL65 `lcd_type4_display_off` A129BBBC) |
| 28 | 1501 1B03 |
| 29 | 2D00 2600 0200 |
| 36 | 28 10 |
| 37 | AE 95 D3 |
| 39 | 20 01, 20 00, 22 03, 26 00, 50, 2D with 1 tick between each two, as mode 1 below |
| 3C | 28, C8 00 00, 72 ticks, 10, 3 ticks |
| 3D | 07 0000, 10 1F93 |
| 26, 2D | AE00; the start-byte words of the 132x176 panels |

FW89 sent these only to 2C, 26 and 2D until 2026-12-29: an owner's SL65 kept its last picture after a
switch-off, with the light off. Now `hal_sgold_display_off()` sends a black frame and these words on every
panel but the CX75's and M75's (30, 31, 32). Not yet seen on a phone.

## The panel's reduced mode

With the light off, the stocks leave the panel on and keep drawing, but on the main screen they put
some panels into a mode of lower drive. Read from the code and the runs with
`tools/re/stock_panel_rest.py` (`--check` compares FW89 with each dump, `--run` shows it in the
emulator).

| # | Fact | Source | Confidence |
|---|---|---|---|
| R1 | The type table's eighth driver function (+0x24) sets a display mode: 0 normal, 1 reduced, 2 reduced with few colours. | S66v34 table, `lcd_ls020_set_colour_mode` A12874C4; job 11 from `display_post_mode_change` A0AAB2D0 | from stock code |
| R2 | A module of the idle display counts who asks for the modes 1 and 2 and hears two events: 0x101 the light is off, 0x100 it isn't. The main screen asks for mode 1 while it has the focus. With the light off and someone asking, it starts a timer of 1964 (6500 ticks of 4.615 ms, 30.0 s); its end sets the mode. The light's return, or the last one who asked leaving, deletes the timer and sets mode 0 at once. | S66 handler A11567B2, apply A11566EC, `MainScreen_OnGuiEvent` A0B227D6 (events 4 and 6), timer A11567D6 | from stock code + traces R5 |
| R3 | The C65's, C6V's and SL65's module has no timer: the mode is set as the light goes off. All the others have the S66's timer, the CX75 and M75 too. | C65 A16F6BDE, C6V A087A8B6, SL65 A16510C6 against 13 others; the tool's `ticks` | from stock code |
| R4 | Mode 1 and mode 0 have words of their own only on the panels of the table below. The others get no register values in mode 1 (26, 28, 29, 2F, 3C, 3D and the Sirius phones' 30, 31, 32). In mode 0, 29 gets the periodic list, 26 A900 CD00, 30 EF00 7E0C 8200 7E0D, 3D and 31 most of the register list of the start; 28, 2F, 3C and 32 nothing. | the tool's `panels` for 16 stocks (one result for each code); CX75 A0B167A4, A0B17C3C, A0B16F28 | from stock code |
| R5 | In the emulator, idle, with a SIM and a cell: S66, CX65 and SK65 (2C) mode 1 at 30.06 s after the light's switch; SL65 (2A) at 0.06 s; C65 (28), C75 and ME75 (3D) nothing. At a key the light's switch comes 0.7-0.8 ms after the keypad's interrupt, mode 0's first word 0.8-0.9 ms. | traces of S66v34, CX65v50, SK65v50, SL65v53, C65v56, C75v24, ME75v22 | trace |
| R6 | Mode 2 belongs to the clock that the S66 and SK65 show as their screensaver: 35 to 57 s after the light, mode 0 and the clock; the SK65 went into mode 2 30 s later. FW89 has no such screensaver and doesn't use mode 2. | traces of S66v34 and SK65v50 | trace |
| R7 | The picture stays, and the stock sends frames in mode 1 as before. | SK65v50 trace, a frame every 2.3 s for 27 s | trace |

| Code | Mode 1 | Mode 0 |
|---|---|---|
| 2C | EF90 4A40 7F7F EE04 4306 in one select, released 2 ticks later | EF90 4A04 7F3F EE04 4306, 5 ticks, EF00 7E8C 8200 7E8D in one select |
| 2D | 02 = 0400, 0B = 0003, 07 = 0037, 14 = AF00 | the same with 0B = 0000 |
| 2A | 26 00 | 13, 38, 26 01 |
| 36 | 39 | 25 (contrast), 11, 20, 38, 13, 36 00, 3A 05, B4 03 08 0B 0E, B5 03 08 0B 0E, BA 07 0D, 11, 29 |
| 37 | 95 | D1, 94, 1 tick, 20 0F, 82 00, CA 00 27 00, A9, FB 01, 81 (contrast) 05, A7, BC 02 01 00, BB 02, F1 C0 00 00, F7 28 0E 05, F2 0C 16, AF, A7 |
| 39 | 20 01, 20 00, 22 03, 26 00, 50, 2D with 1 tick between each two | 2C, then the start's list from 02 01 to 55 00, 51 |

The words of 37 and 39 for mode 0 are their periodic list, which the mode function calls (C75
A0909BB0, A0907F48). FW89 does the same (`hal_sgold_display_reduced()`, powerd's `panel_rest.h`, the wait in
`R65_PANEL_REST_TICKS`): the UI tells powerd when the idle screen is in front with nothing over it.
Deliberate differences: a panel without a mode 1 gets nothing in mode 0 either, as FW89 never changed
it; powerd looks every 0.5 s, so mode 1 comes up to that much later.
`test/emu/sgold_panel_rest.py` checks the words, the wait and the order on the S66, SL65, C72 (with
the strap for code 36) and CF75 (code 39).

Not proven on a phone: every panel, 2D and 37 in the emulator either. `powerd: panel reduced 0` and `panel full
0` in the log say that the words went out; a tester sees whether the dark screen still shows its
picture and looks normal once the light is on.

## The periodic register list

The stocks send some panels their registers again and again, whether the light is on or off.

| # | Fact | Source | Confidence |
|---|---|---|---|
| P1 | A timer of the display driver posts the job and starts itself again. Before that it asks layer 1 to move its end to the next paging block, so the phone wakes once for both. The S66 posts nothing while the byte at A8515654 isn't 0. | S66 `display_on_refresh_timer` A0AAB460, `l1_align_delay_to_next_rx_block` | from stock code |
| P2 | The time: 650 ticks of 4.615 ms (3.0 s) on the S66, CX65, CX70, M65, C65, C6V, SL65, SK65, 866 (4.0 s) on the S65 and SP65, 1083 (5.0 s) on the C72, C75, CF75, ME75, CX75, M75. | the tool's `refresh_ticks`; the literal at S66 A0AAB498; S65 A12A6DDC, SP65 A12A1328, CX65 A126FC84, CX70 A11AA674, M65 A1270544, C65 A11968D0, C6V A134977C, SL65 A127B524, SK65 A09DDCE0, C72 A11A35C8, C75 A088A1C4, CF75 A08931F4, ME75 A0889734; CX75 `display_on_refresh_timer` A0AC67E0, M75 A0AC5E8C | from stock code |
| P3 | Camped in the emulator: C65 every 3.295 s, C75 every 5.18 s, from 10.3 s after the start on, also in the dark. | traces of C65v56, C75v24, 90 s | trace |
| P4 | The job calls the second function of the panel's record in the type table (+0x0C; on the CX75 and M75 +0x0C of 60 bytes, tables A0CF8858, A0CF6B14). What it sends is in the table below, one result for each code in all the stocks. | S66 `display_task_run_state` A0AAA010 job 9; CX75 A0AC51E0; the tool's `refresh` for a dump of each of the 16 phones | from stock code |
| P5 | Seen in traces: code 28 on the C65 (contrast word 5600) and C72 (4A00), code 3D on the C75. | traces of C65v56, C72v22, C75v24 | trace |
| P6 | The reduced mode (R1) stops it for 2A and 2D; 36, 37 and 39 then get another list. The SL65's trace shows no list for 2A: it reduces the panel as the light goes off. The others get the same list in both modes. | the tool's `refresh`: from the panel's start on, in mode 0 and after mode 1; SL65 A129BA64, state byte A8789FEF | from stock code + trace |
| P7 | Nothing is sent to 2C, 26 and 30 (the function returns at once) or 3C (its select only goes low and high). | S66 A1286C28, A13A6AC0, C75 A0906654, CX75 A0B161C4; trace of CX65v50 | from stock code + trace |
| P8 | Code 32 is reset and started again, with a white picture written into its memory, and then gets 26 04, 3A 05, 2A 00 84 and, as if it were a parameter, 2B, 00 B0. A CX75 or M75 with this panel would show white every 5 s until its next frame. | CX75 A0B16BB0, which calls A0B16A78 | from stock code |
| P9 | The 650-tick timers of the same form (CX75 A0A8C878, M75 A0A8BA34, S66 A12E6D68) are the camera viewfinder's; only the camera's task starts them. | `bridge_cam_viewfinder_timer` | from stock code |

| Code | List (values in hexadecimal; "c" is the contrast) |
|---|---|
| 28 | 8000 0682 0101 0082 8100 0117 0000 0000 009D 0E03 c 041A 0500 512E 0000 00A0, then the start's three curves (0003 to 703F) |
| 29 | the start's words with 5500 before 5100 |
| 2A | 10, B0 CA 00 0D 98 82 0B 00 80, B1 as at the start, 3A 05, 11, 1 tick, 29 |
| 2D | 00=0001 04=0000 0C=0001 03=000C 0E=2D1F 0D=0414 01=0215 0F=0000 11=0000 06=0000 05=0030 15=0000 16=8300 17=AF00 20=0000 30=0000 31=0400 32=0207 33=0700 34=0005 35=0703 36=0707 37=0007 3A=1200 3B=0009 |
| 2F | the start's list to 2D, then 11, 29, 38, 13 |
| 36, 37, 39 | mode 0's words above; in mode 1 the 36 gets 39, the 37 the same list with 95 instead of 94, the 39 the same with 2D instead of 2C |
| 3D | 21 0000, 44 8300, 45 AF00, 22 |
| 31 | 00=0001 10=1F92 11=0014 twice, 28=0006 02=0000 12=040B 03=6830 01=31AF 07=0033 44=8300 45=AF00 2C=3000 2D=310F |

FW89 sends the same (`hal_sgold_display_refresh()`, `R65_PANEL_REFRESH_TICKS`), from powerd's loop and
between two frames: the bridge's lock waits for a frame's DMA. `tools/re/stock_panel_rest.py --check`
compares the lists and periods with the dumps, `tools.test_sgold_panel_lists` the driver with the lists,
`test/emu/sgold_panel_rest.py` the words and the period on the C65, SL65, C72 (code 36), C75, CF75 and
CX75. Deliberate differences: powerd's own wake-ups stand for the alignment with the paging block, so
the list comes up to 0.5 s late; code 32 gets only 26 04 and 3A 05, since the stock's restart would
blank the picture.

Not proven on a phone: every panel. `powerd: panel registers 0` in the log says that the first list
went out; another number is its error.

## Other SGOLD stocks

Beyond the panels in `R65_DISPLAY`, each stock's table carries these display types (fact 4).
Which of them a phone can select is in "Selection".

| Stocks | Extra codes in the main table |
|---|---|
| S65, S66, SP65 | 26, 27, 2C, 29, 2A, 28, 2D (all marked 132x176) |
| CX65, CX70, M65, SK65, C65, C6V, SL65 | 26, 2C, 29, 2A, 28, 2D, 2F (132x176 and 130x130) |
| C72, C75, ME75, CF75 | as above plus 37, 39 (128x160), 3C, 3D (132x176), 36 (128x128) |
| CX75, M75 | none (no table) |

## Open questions

- Which controllers codes 26, 29, 2D, 2F, 36 and 37 are.
- What the periodic register list is for. It would repair registers that a static discharge has
  changed, which is a guess.
- Whether the S6B33B2's DC-DC steps (26 01/09/0B/0F) need waits on hardware; the stock sends
  them back to back.
- The C6V has no board of its own in the emulator; it ran on the C65's (`emu.py` device `siemens-c6v`).
