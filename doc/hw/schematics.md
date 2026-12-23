# Service schematics

An index of the Siemens and BenQ service schematics FW89's hardware facts cite, and how to read
them. They are in `/workspace/reference/schematic/`, one folder per model (`<MODEL>_schem/`), and
stay outside the repository: cite them by file, PDF page, sheet and net or part name. The facts
taken from them are in the board documents ([README.md](README.md)); the phone families are in
[platform.md](platform.md).

## How to read them

- Text PDFs: `pdftotext -layout FILE -` finds net and part names; `pdftotext -bbox` gives their
  positions, and `pdftoppm -r 200 -x -y -W -H` renders the region around them. Layout text alone
  mixes up neighbouring labels (ball names, pin numbers), so check every pin fact on a render.
- Most "TD_Repair … Diagram Set" files start with an index, a netlist and a part list, then one page
  per sheet. Sheet numbers are the same on every SGOLD2 phone: sheet10 SGOLD2, sheet11 its supplies,
  sheet12 flash/SDRAM, sheet13 PMIC ("MOZART / TWIGO"), sheet14 battery, sheet15 IO connector,
  sheet22 display, sheet23 backlight, sheet27 keypad connector, sheet48 MMC reader, sheet54 W2182
  audio/video interface.
- Scanned sets have no text. OCR (tesseract 5, 300 dpi) recovers only dates and a few part names, so
  their platform below comes from the model generation unless marked.
- `_img/` holds crops and emulator screenshots, not schematics; `_rar/` the original archives.
  `S6B33B2.pdf` is the Samsung S6B33B2 STN LCD driver datasheet (v1.5, 79 pages, text).

## Index

Family: **SG2** = S-GOLD2 PMB8876; **SG** = S-GOLD / S-GOLD-lite PMB8875 or PMB8870; **EG** = E-GOLD
family (PMB7860 E-GOLD lite, PMB6850 E-GOLD+), out of scope (D2); **other** = not Infineon. FW89
column: the board document, "SGOLD" for the phones of the `sgold-132x176` image, "no" for a phone in
FW89's range without a port, – for out of scope. Date is the board's first drawing date or, failing
that, the latest revision found.

| Model | Family | Board, date | Pages, kind | FW89 |
|---|---|---|---|---|
| EL71 | SG2 (PMB8876X-V2.1) | "Swift Mainboard B2+", Q2620-A5, 15.03.2005, rev. 09.02.2006; slider "SLIDER MMI SWIFT B2" 14.02.2005 | 37 text + logic and RF overview pages | [yes](board-el71.md) |
| S75 | SG2 (PMB8876-V2.1) + ATI W2182 | "X75 Minos B2" var. 1, 03.06.2004, v8 28.07.2005; keypad "MMI X75 Minos" 11.11.2004 | 40 text | [yes](board-s75.md) |
| S68 | SG2 | "Polaris B2+", 22.12.2004, v2 15.12.2005; keypad "POLARIS" | 32 text | [yes](board-s68.md) |
| SL75 | SG2 + W2182 | "G75 HYDRA MAIN B2.2", 19.05.2005, v1 04.07.2005 | 40 text | no |
| E71 | SG2 (PMB8876X-V2) | "Obsidian B2", Q3340-E2 "V1, 900, w FM", 07.07.2006 | 39 text + logic and RF overview pages | [yes](board-e71.md) |
| C81 | SG2 (PMB8876 V2) + W2182 | 27.03.2006 | 39 text | no |
| C65 | SG (PMB8870/PMB8875), Epson S1D13716, D1094DA | V8, 03.08.2004 | 23 text | SGOLD |
| C72 | SG (PMB8875 SGOLD-LITE-LF), S1D13716 | 27.09.2005 | 25 text | SGOLD |
| C75 | SG (PMB8870, "new name PMB8875") | "C75-Aries_V1 B2", 18.04.2005 | 18, mostly vector, little text | SGOLD |
| CF75 | SG (PMB8875) | 2005 | 18 text | SGOLD |
| CX70 | SG (PMB8875), S1D13716, D1094DA | 01.03.2005 | 17 text | SGOLD |
| CX75 | SG (PMB8875), S1D13732 | 12.04.2005 | 27 text | SGOLD |
| M75 | SG (PMB8875), S1D13732 | 08.03.2005 | 27 text | SGOLD |
| SK65 | SG (PMB8875), D1094DA | "Mainboard B2.2", 28.07.2004 | 35 text | SGOLD |
| SL65 | SG (PMB8875), S1D13716, D1094DA | 18.06.2004 | 18 text | SGOLD |
| S65 | SG (by generation; bsp `siemens-s65` is SGOLD) | 28.01.2004 | 33 scanned | SGOLD |
| M65 | SG (OCR: "S-Gold_Lite", "PMB8875-SGOLD-LITE") | 2004 | 28 scanned | SGOLD |
| CX65 | SG (by generation; OCR: "D1098") | – | 16 scanned | SGOLD |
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

The set has no schematic of the M81, CL61, M72 and S66.
