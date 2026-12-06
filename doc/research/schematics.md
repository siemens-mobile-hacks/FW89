# Service schematics

An index of the Siemens/BenQ service schematics in `/workspace/reference/schematic/` (one folder
per model, `<MODEL>_schem/`), what platform each phone is, and how the later SGOLD2 targets differ
from the v1 phones. The facts FW89 v1 uses are in [../hw/board-el71.md](../hw/board-el71.md) and
[../hw/board-s75.md](../hw/board-s75.md). The schematics stay outside the repo; cite them by file,
PDF page, sheet and net or part name.

## How to read them

- Text PDFs: `pdftotext -layout FILE -` finds net and part names; `pdftotext -bbox` gives their
  positions, and `pdftoppm -r 200 -x -y -W -H` renders the region around them. Layout text alone
  mixes up neighbouring labels (ball names, pin numbers), so check every pin fact on a render.
- Most "TD_Repair … Diagram Set" files start with an index, a netlist and a part list, then one
  page per sheet. Sheet numbers are the same on every SGOLD2 phone: sheet10 SGOLD2, sheet11 its
  supplies, sheet12 flash/SDRAM, sheet13 PMIC ("MOZART / TWIGO"), sheet14 battery, sheet15 IO
  connector, sheet22 display, sheet23 backlight, sheet27 keypad connector, sheet48 MMC reader,
  sheet54 W2182 audio/video interface.
- Scanned sets have no text. OCR (tesseract 5, 300 dpi) recovers only dates and a few part
  names, so their platform below comes from the model generation unless marked.
- `_img/` holds someone's crops and emulator screenshots, not schematics; `_rar/` holds the
  original archives of the folders (47 files, not unpacked). `S6B33B2.pdf` is the Samsung S6B33B2
  STN LCD driver datasheet (v1.5, 79 pages, text). The S75 PDF is byte-identical to
  `/workspace/TgSorted/3-reference/schematics/S75_schem.rar/S75_schematic.PDF`.

## Index

Family: **SG2** = S-GOLD2 PMB8876 (FW89's platform); **SG** = S-GOLD / S-GOLD-lite PMB8875 or
PMB8870; **EG** = E-GOLD family (PMB7860 E-GOLD lite, PMB6850 E-GOLD+), out of scope (D2);
**other** = not Infineon. FW89 column: v1, later (D2), or – (out of scope). Date is the board's
first drawing date or, failing that, the latest revision found.

| Model | Family | Board, date | Pages, kind | FW89 |
|---|---|---|---|---|
| EL71 | SG2 (PMB8876X-V2.1) | "Swift Mainboard B2+", Q2620-A5, 15.03.2005, rev. 09.02.2006; slider "SLIDER MMI SWIFT B2" 14.02.2005 | 37 text + logic and RF overview pages | **v1** |
| S75 | SG2 (PMB8876-V2.1) + ATI W2182 | "X75 Minos B2" var. 1, 03.06.2004, v8 28.07.2005; keypad "MMI X75 Minos" 11.11.2004 | 40 text | **v1** |
| S68 | SG2 | "Polaris B2+", 22.12.2004, v2 15.12.2005; keypad "POLARIS" | 32 text | later |
| SL75 | SG2 + W2182 | "G75 HYDRA MAIN B2.2", 19.05.2005, v1 04.07.2005 | 40 text | later |
| E71 | SG2 (PMB8876X-V2) | "Obsidian B2", Q3340-E2 "V1, 900, w FM", 07.07.2006 | 39 text + logic and RF overview pages | later |
| C81 | SG2 (PMB8876 V2) + W2182 | 27.03.2006 | 39 text | later |
| C65 | SG (PMB8870/PMB8875), Epson S1D13716, D1094DA | V8, 03.08.2004 | 23 text | later |
| C72 | SG (PMB8875 SGOLD-LITE-LF), S1D13716 | 27.09.2005 | 25 text | later |
| C75 | SG (PMB8870, "new name PMB8875") | "C75-Aries_V1 B2", 18.04.2005 | 18, mostly vector, little text | later |
| CF75 | SG (PMB8875) | 2005 | 18 text | later |
| CX70 | SG (PMB8875), S1D13716, D1094DA | 01.03.2005 | 17 text | later |
| CX75 | SG (PMB8875), S1D13732 | 12.04.2005 | 27 text | later |
| M75 | SG (PMB8875), S1D13732 | 08.03.2005 | 27 text | later |
| SK65 | SG (PMB8875), D1094DA | "Mainboard B2.2", 28.07.2004 | 35 text | later |
| SL65 | SG (PMB8875), S1D13716, D1094DA | 18.06.2004 | 18 text | later |
| S65 | SG (by generation; bsp `siemens-s65` is SGOLD) | 28.01.2004 | 33 scanned | later |
| M65 | SG (OCR: "S-Gold_Lite", "PMB8875-SGOLD-LITE") | 2004 | 28 scanned | later |
| CX65 | SG (by generation; OCR: "D1098") | – | 16 scanned | later |
| A31 | EG (PMB7860 E-GOLD lite) | 14.12.2005 | 17 text | – |
| A65 | EG (no part name in the text) | "Puma B5E Mainboard B2", 13.07.2004 | 16 text | – |
| A70 | EG (PMB7860) | "Dorado B6E B2", 18.04.2005 | 17 text | – |
| A75 | EG (PMB7860) | "B6E MAINBOARD B2", 13.05.2005 | 17 text | – |
| AF51 | EG (PMB7860) | "Mainboard V1", 12.06.2005 | 18 text | – |
| AL21 | EG (PMB7860) | 2005 | 18 text + logic and RF overview pages | – |
| AX75 | EG (PMB7860) | "Pegasus B6E B2", 11.05.2005 | 17 text | – |
| CF100 | EG (PMB7860) | 26.09.2005 | 18 text | – |
| A50 | EG (by generation) | 02.05.2002 | 12 scanned | – |
| A55, C55, C60, M55, MC60 | EG (by generation) | 2002–2003 | 13, 15, 16, 15, 15 scanned | – |
| S55, SL55 | EG (by generation) | 2002 | 17, 18 scanned | – |
| CF62 | EG (by generation) | 18.02.2004 | 19 scanned | – |
| S45, SL45 | EG (S45 OCR: "PMB6850", "EGOLD+") | 2000–2001 | 3, 3 scanned | – |
| S35 | EG (OCR: "Egold+") | 16.05.2000 | 8 scanned | – |
| C35/M35, C45 | EG (by generation) | – | 3 JPEG, 3 TIFF | – |
| SX1 | not classified (Symbian phone; OCR found no part names) | 02.05.2003 | 23 scanned | – |
| A38, M315 | other (MAS9124 baseband; ODM designs) | 2005 | A38 10 text + 20 layout; M315 11 text + 2 scanned | – |
| E61, S88 | other (TI TWL3025 with Renesas SH73xx) | – | E61 12 text + 2 scanned; S88 22 text | – |
| EF81, SXG75 | other (Qualcomm MSM6250) | 13.01.2006; 24.05.2005 | 35, 32 text | – |

No schematic in the set for the other SGOLD2 phones D2 names (M81, CL61).

## Later targets compared with the v1 phones

All SGOLD2 sets below have the same PMIC ("MOZART / TWIGO", D1300), the same LM2733 boost converter
gating, the same battery ADC divider (M_1, 330K/220K) and the same IO-connector serial switch
(Z1501 enabled by SERIAL_EN) as the EL71 and S75. The differences:

| | S68 | SL75 | E71 | C81 |
|---|---|---|---|---|
| Slider sheets | no | yes (sheet30, sheet32) | no | not checked |
| Panel path | SGOLD2 DIF straight to display connector X2201 (20 pins: DISP_D0–7, DISP_CS1 with 100R series, DISP_CD, WR, RD, VD, RESET1, VBOOST, LIGHT_DISP, 2.9V); bsp L2F50333T 132x176, RESET = DIF_RESET1 agrees | through a W2182 as on the S75 (DIF_RESET1 only on SW_TP1052); bsp wires the panel to DIF with RESET = DIF_RESET1, the same gap as [s75-w2182-missing](../emu-gaps/2026-12-06-s75-w2182-missing.md) | DIF straight to the display as on the EL71; bsp JBT6K71 240x320 | through a W2182; the bsp already names DIF_BYPASS and DIF_RESET |
| Card slot | none: MMCI pins unconnected, FCDP_RB only on SW_TP1045, CLKOUT0 unconnected, no sheet48 (bsp gap [s68-sd-slot](../emu-gaps/2026-12-06-s68-sd-slot.md)) | none: FCDP_RB unconnected, no MMC sheet; the bsp's x75 include still gives it an `SD_SLOT` (same kind of gap as the S68) | sheet48 with LP3985 and MMCI_CD as on the EL71 (polarity not checked) | not checked |
| Keys | keypad board "POLARIS" with the same 14-pin connector X2705 and the same side rockers (SG2701/SG2702 on KP_IN1–4) as the S75; labels SEND, OPERATOR, TASK, CUSTOMER, soft and nav keys (positions not checked against the bsp's MUSIC [1,6], PLAY_PAUSE [2,6], PTT [4,10]) | sheet30 "keypad for slider", sheet32 open/close detection; OPEN_CLOSE_SW1 on DIF_HD and SW2 on MMCI_DAT1, named as on the EL71 schematic | no slider; DIF_HD is a strap resistor (bsp `HW_DET_FM_RADIO`) | not checked |
| Audio | "TWO SPEAKER SOLUTION" (sheet17): an earpiece from the SGOLD2 (REC_OUT1/2_SGOLD2) plus the PMIC's MONO loudspeaker; I2S2 goes straight to the PMIC | I2S2 through the W2182 | "ONE SPEAKER SOLUTION"; FM radio TEA5761UK/TEA5764UK | I2S2 through the W2182 |
| PMIC extras | SSC wired (PM_SSC_CS on T_OUT6) as on the S75 | as S75 | as EL71 | – |
| HW ID | 404 (only TYPE3 pulled up), agrees with the bsp | bsp 411 (not checked) | bsp 413 (not checked) | – |
| Other | no camera; RF "BRIGHT 6E" HD155165BP; KP_IN6 = BT_WAKEUP_GSM, T_OUT4 = RF_TXONPA | flash on CS0/CS2/CS3 in the bsp | sheet59 "BRIGHT 6PL" RF | BRF6150 Bluetooth, LM2770 for the W2182 |

Sources: S68 `TD_Repair_S68 Diagram Set_R1.0.pdf` p6 (sheet10), p9 (sheet13), p16 (sheet22), p18
(sheet27), p30 (keypad board); SL75 `SL75_schematics.pdf` p1 (contents), p7 (sheet10); E71
`TD_Repair_E71 Diagram Set_R1.0.pdf` p1 (contents), p7 (sheet10); C81 `C81 Diagram Set.pdf`
(parts list); bsp board files `siemens-{s68,sl75,e71,c81}.toml`. "Not checked" means nobody has
read that sheet yet.

What this means for FW89 beyond v1:
- **Three ways to reach the panel:** direct DIF (EL71, S68, E71) or through a W2182 (S75, SL75,
  C81). A W2182 bring-up step written for the S75 covers the other two.
- **Card slots differ:** TransFlash with an active-high, power-dependent detect (EL71, probably
  E71), RS-MMC with an active-low detect (S75), none (S68, SL75). The board data needs a
  "no card" option and a detect polarity.
- **Earpiece:** the EL71 and S68 have one driven by the SGOLD2's own earpiece amplifier; the S75
  and E71 (from its "ONE SPEAKER SOLUTION" sheet title; inference) use one speaker on the PMIC
  for everything.
