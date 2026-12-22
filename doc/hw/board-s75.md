# S75 board (from the service schematic)

## Summary

What the S75's service schematic says about the parts FW89 v1 drives. The last section checks every
pin in FW89's generated board data (`tools/boardgen/boardgen.py --board s75`) against the
schematic.

The big difference from the EL71: the S75's **display and digital audio don't connect to the
SGOLD2 directly**. They pass through an ATI Imageon W2182 multimedia chip (D5400), which also runs
the camera and the LED flash (facts 25–32). The flash LED shares the backlight's boost converter
and lights whenever the W2182's GPIO3 is high; an S75 with a powered but unconfigured W2182 lit it
(facts 45–47). On the real phone, FW89 has to power the W2182, take it
out of reset and put it in bypass before the LCD or the PMIC's I2S link works. The emulator has no
W2182 and wires both straight to the SGOLD2
([../emu-gaps/2026-12-06-s75-w2182-missing.md](../emu-gaps/2026-12-06-s75-w2182-missing.md)).

Otherwise the S75 agrees with the bsp. The card detect is active-low as the emulator models it
(fact 13). It has one speaker for calls and ringing (fact 34). GPIO 17, which the bsp calls
`LIGHT_PWM3`, is the IrDA transmitter (fact 40).

## Sources

All facts come from `/workspace/reference/schematic/S75_schem/S75_schematic.PDF` (40 pages,
text-searchable; byte-identical to `/workspace/TgSorted/3-reference/schematics/S75_schem.rar`'s
copy; never copied into the repo), read with `pdftotext -layout` and checked against renders of the
sheet regions. It holds two boards:

| PDF pages | Board | Sheets used here |
|---|---|---|
| 1–32 | "X75 Minos B2", Variante 1, Siemens AG 90877, drawn 03.06.2004, version 8 (change 29606, 28.07.2005) | p7 = sheet4 hit points, p8 = sheet10 SGOLD2, p9 = sheet11 supply, p10 = sheet12 flash/SDRAM, p11 = sheet13 PMIC, p12 = sheet14 battery, p13 = sheet15 IO connector, p15 = sheet17 speaker, p17 = sheet21 vibra, p18 = sheet22 display connector, p19 = sheet23 backlight, p20 = sheet26 IrDA, p21 = sheet27 MMI connector and side keys, p25 = sheet48 MMC reader, p26 = sheet49 LED flash, p27 = sheet51 Bluetooth, p28 = sheet54 audio/video interface (W2182) |
| 33–40 | "MMI X75 Minos" keypad board, variant 1, 2 layers, 102117, 11.11.2004 (version 2, 28.01.2005) | p36 = sheet1 keypad |

Ball names, GPIO numbers and confidence levels as in [board-el71.md](board-el71.md): *schematic*
means drawn in the service schematic and not yet tried; *inference* means concluded from the
drawing.

## Facts

### Keypad, END and side keys

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | The keypad board connects through X2705 (14-pin board-to-board): 1 VBOOST, 2 GND, 3 KP_OUT2, 4 KP_OUT1, 5 KP_OUT0, 6–10 KP_IN0–KP_IN4, 11 KB_ON_OFF, 12 LIGHT_KP, 13 KP_OUT3, 14 KP_IN5_OUT6. KP_IN5 carries the extra column `KP_IN5_OUT6`; KP_IN6 is `BT_WAKEUP_GSM` (fact 41). | s75 | p21/sheet27; p8/sheet10 | schematic |
| 2 | Digit keys: KP_OUT0 × KP_IN1–4 = 1, 4, 7, *; KP_OUT1 × KP_IN1–4 = 2, 5, 8, 0; KP_OUT2 × KP_IN1–4 = 3, 6, 9, #. | s75 | p36/keypad sheet1 | schematic |
| 3 | Column KP_OUT3: KP_IN0 NAV_UP, KP_IN1 NAV_RIGHT, KP_IN2 NAV_CENTER, KP_IN3 NAV_LEFT, KP_IN4 NAV_DOWN. | s75 | p36 | schematic |
| 4 | Column KP_IN5_OUT6: KP_IN0 SEND, KP_IN1 OPERATOR, KP_IN2 TASK, KP_IN3 SOFT_LEFT, KP_IN4 SOFT_RIGHT. The bsp names [1,6] BROWSER and [2,6] MUSIC: the positions agree; the schematic's names are the hardware labels, the bsp's the stock firmware's (inference). | s75 | p36; bsp `siemens-s75.toml` | schematic |
| 5 | END (SG2930 on the keypad board) connects `KB_ON_OFF` to GND; KB_ON_OFF goes to the PMIC's ON_OFF input, and the PMIC's ON_OFF_OUT drives `KP_IN0`, as on the EL71. | s75 | p36; p11/sheet13 | schematic |
| 6 | Side keys are two rockers on the main board, common to GND: left rocker SG2702 UP = KP_IN3, DOWN = KP_IN4; right rocker SG2701 UP = KP_IN2, DOWN = KP_IN1. | s75 | p21/sheet27 | schematic |
| 7 | The bsp's [n,10] keys: VOLUME_UP [2,10] and VOLUME_DOWN [1,10] are the right rocker, CAMERA [3,10] and PLAY_PAUSE [4,10] the left rocker. The positions agree; which rocker is "volume" isn't labelled. | s75 | as above; bsp `siemens-s75.toml` | schematic (names: inference) |

### Memory card

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 8 | Socket X4800 ("MMC-X75", an RS-MMC/MMC socket, 7 contacts + shield): 7 DAT, 6 VSS, 5 CLK, 4 VDD, 3 VSS, 2 CMD, 1 CD_DAT3, 0 GND. | s75 | p25/sheet48 | schematic |
| 9 | Only MMCI_CMD, MMCI_DAT0 and MMCI_CLK reach the socket, through 0R EMC resistors R4803/R4805/R4804. MMCI_DAT1 (D12) goes only to SW_TP1060, MMCI_DAT3 to SW_TP1061, MMCI_DAT2 is unconnected. So the card runs in 1-bit mode. | s75 | p25/sheet48; p8/sheet10 | schematic |
| 10 | Socket pin 1 (CD_DAT3) is tied to MMC_VCC, so the card can't be put in SPI mode. | s75 | p25/sheet48 | schematic |
| 11 | Card power: LP3985ITLX-2.9 (N4800), enable VEN = `MMC_VCC_EN` = CLKOUT0 (GPIO 58), output MMC_VCC 2.9 V (C4800 2U2). | s75 | p25/sheet48; p8/sheet10 | schematic |
| 12 | VDDP_MMC (the SGOLD2's MMC pad supply) is on the always-on 2.9V rail. | s75 | p9/sheet11 | schematic |
| 13 | Card detect: `MMCI_CD` (FCDP_RB, GPIO 77, the bsp's `MMC_CD`) ← R4807 1K ← a node with R4806 220K pull-up to 1.8V_MEM1 and C4806 10N to GND, wired to the socket's second VSS contact. A card grounds that contact, so MMCI_CD is **low with a card** and high without, whether or not the card is powered. This matches the emulator's `sd-slot`. | s75 | p25/sheet48 | schematic (contact: inference from the socket symbol) |

### Battery, charger and analog inputs

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 14 | Battery voltage: BATT+ → R1022 330K → `VBAT` → R1023 220K → GND, into M_1 (W17). Matches the bsp `M_1` divider (0.4 × BATT+). | s75 | p8/sheet10 | schematic |
| 15 | M_0 = `TVCXO` (VCXO temperature, R1018 15K); M_7 = `AKKU_TYP` (battery type resistor); M_9 = `BREF` (R1021 15K 1% to GND); M_2 only on SW_TP1044; M_10 has R1039 100K to GND, labelled "HW_DET" (a board-variant resistor; the bsp doesn't model M_10). | s75 | p8/sheet10 | schematic |
| 16 | Battery connector X1400: 1 BATT+, 2 AKKU_TYP (BAV99T clamp), 3 GND. No temperature contact; the PMIC's TBATT is tied to 2.65V. | s75 | p12/sheet14; p11/sheet13 | schematic |
| 17 | Charger path and control as on the EL71 ([board-el71.md](board-el71.md) facts 29–30): IO connector POWER → SI5933DC FET pair → sense resistor → BATT+, gate drive from the PMIC; the SGOLD2's only charger pin is `PM_CHARGE_UC` (T_OUT1, GPIO 44). | s75 | p11/sheet13; p13/sheet15 | schematic |

### PMIC

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 18 | D1300 "MOZART", the same part and wiring as the EL71 for I2C (TWI_CLK/TWI_DATA on I2C_CLK/I2C_DAT, TWI_INT → PM_INT, TWI_INT_CTRL to GND), regulators, ON_OFF/ON_OFF_OUT, RESET_N, RESET2_N → FLASH_RESET and the charger. No address pin is drawn. | s75 | p11/sheet13 | schematic |
| 19 | Watchdog: `PM_WADOG` (DSPOUT1, GPIO 62) → R1308 22K → WDOG. A second net stub `PM_WADOG2` is drawn but unconnected. | s75 | p11/sheet13; p8/sheet10 | schematic |
| 20 | Unlike the EL71, the PMIC's SSC port is wired: SSC_CLK = PM_SSC_SCLK, SSC_CS = `PM_SSC_CS` (T_OUT6, GPIO 49), SSC_DATA_IN = PM_SSC_MTSR, SSC_DATA_OUT = PM_SSC_MRST, to the SGOLD2's SSC1. | s75 | p11/sheet13; p8/sheet10 | schematic |
| 21 | The regulators label their rails directly: VREG2A/VREG2B = 1.5V_UC and 1.5V_DSP; the rest as on the EL71 (2.9V, 2.65V, 1.8V_MEM1/2, VDD_USB, VDD_VIBRA, VDD_SIM, VDD_RTC). | s75 | p11/sheet13 | schematic |

### Display

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 22 | Display connector X2200 (20 pins): 1 DISP_CD, 2 DISP_RESET1, 3 DISP_CS1, 4 DISP_VD, 5 GND, 6 DISP_D0, 7 2.9V, 8 GND, 9 VBOOST, 10 LIGHT_DISP, 11 GND, 12 DISP_RD, 13 DISP_WR, 14–20 DISP_D1–D7. The controller isn't named (the bsp says SSD1286). | s75 | p18/sheet22 | schematic |
| 23 | The DISP_* nets come from the W2182's display port, not from the SGOLD2. The SGOLD2's DIF lines go to the W2182 host interface (fact 26). | s75 | p28/sheet54; p8/sheet10 | schematic |
| 24 | On the SGOLD2, DIF_RESET1 (D6) goes only to test point SW_TP1097, and DIF_HD (B4) only to SW_TP1051. DIF_VD (B3) is `EXT_FL_TRIG` and DIF_RESET2 (C4) is `RF_TPA_DIG`, as in the bsp. | s75 | p8/sheet10 | schematic |

### W2182 multimedia processor

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 25 | D5400 is an ATI Imageon W2182. Its core supply is an LM2770 (N5400) from BATT+_ATI, enabled by `MM_EN` (I2S1_CLK1, GPIO 112); its I/O rails are 2.65V and 1.8V_MEM1; it gets CLK32. | s75 | p28/sheet54; p8/sheet10 | schematic |
| 26 | Host interface, a 16-bit bus: DQ0–7 = CIF_D0–7, DQ8–15 = DIF_D0–7; AD0 = DIF_CD, AD1 = GND, AD2 = `DIF_BYPASS`, AD20 = DIF_CS1; CSB = DIF_CS2, WEB = DIF_WR, OEB = DIF_RD; WAITB → CIF_PCLK; INT0B → `MM_INT0` (CIF_RESET, GPIO 90); INT1B → `MM_INT1` (DSPIN1, GPIO 63); RESETB ← `DIF_RESET`. | s75 | p28/sheet54 | schematic |
| 27 | `DIF_BYPASS` is the SGOLD2's CIF_HSYNC (ball A8, GPIO 87) and `DIF_RESET` is CLKOUT2 (ball E9, GPIO 89). CIF_VSYNC is unconnected. | s75 | p8/sheet10 | schematic |
| 28 | The W2182 drives the display: DISP_D0–7, DISP_CS1, DISP_CD, DISP_WR, DISP_RD, DISP_RESET1, DISP_VD. So the LCD's reset is a W2182 output. | s75 | p28/sheet54 | schematic |
| 29 | The digital audio passes through the W2182: the SGOLD2's I2S2 lines (named I2S2_CLK0_TX, I2S2_CLK1_RX, I2S2_RX, I2S2_TX, I2S2_WA0_TX, I2S2_WA1_RX) go to the W2182, and the W2182 connects to the PMIC's RXCLO/RXWAO/RXDAO and TXCLO/TXWAO/TXDAO. | s75 | p28/sheet54; p8/sheet10; p11/sheet13 | schematic |
| 30 | The camera (CAM_* nets), the LED flash controls `LED_FL_EN` and `LED_FL_TRIG`, and `EXT_FL_TRIG` are W2182 signals too. | s75 | p28/sheet54; p26/sheet49 | schematic |
| 31 | So, on real hardware, showing anything on the LCD or playing audio through the PMIC needs MM_EN high, DIF_RESET released, and the W2182 set to pass the SGOLD2's display and I2S traffic through (presumably what DIF_BYPASS selects, plus W2182 registers). How the stock firmware does it is not known. | s75 | facts 25–29 | inference |
| 32 | The bsp (`siemens-sg2-x75.toml`, `siemens-s75.toml`) has no W2182 and no aliases for GPIO 87 or 89; it wires LCD0 to the DIF with RESET = DIF_RESET1 (a test pad on this board) and the PMIC's I2S straight to the DSP. The C81 board file, also a W2182 phone, does name them: `CIF_HSYNC = "DIF_BYPASS"`, `CLKOUT2 = "DIF_RESET"`. | s75 | bsp files | schematic |

### Audio

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 33 | The SGOLD2's earpiece driver isn't used: EP_P1-1 goes only to SW_TP1015 and EP_N1 is unconnected. EP_PA1-1 and EP_PA2 feed the PMIC's LINEB/LINEA as `VAFL`/`VAFR` through C1073/C1072 100N; EPREF-1 is on SW_TP1043. | s75 | p8/sheet10; p11/sheet13 | schematic |
| 34 | One speaker (sheet17 "SPEAKER SOLUTION 1"): PMIC MONO1_OUT/MONO2_OUT (bridged) → R1701/R1702 0R → XG1702/XG1703. It serves both calls and ringing (inference: there's no other speaker output). The bsp agrees: a LOUDSPEAKER on PMIC:MONO and no RECEIVER. | s75 | p15/sheet17; bsp `siemens-sg2-x75.toml` | schematic |
| 48 | The PMIC's audio inputs that **don't** pass the W2182: LINEA = `VAFR` and LINEB = `VAFL` (the SGOLD2's AFE line outputs EP_PA2/EP_PA1-1, fact 33), and RINGIN = `PM_RINGIN`, the SGOLD2's RF_STR1 ball (GPIO 57). The PMIC's I2S nets (I2S2_RXCLO/RXWAO/RXDAO, TXCLO/TXWAO/TXDAO) appear only on sheets 13 and 54, the SGOLD2's I2S2 nets only on sheets 10 and 54 (net index, p2): every I2S sample reaches the PMIC through the W2182 (fact 29). | s75 | p11/sheet13; p8/sheet10; p2 index | schematic |
| 49 | **Hardware, owner's S75, run 7 (2026-12-06, W2182 unpowered):** `fw89 tone` and an MP3 from the RS-MMC card played on the SGOLD2 side as in the emulator (DSP block requests, no underruns, every PMIC write a stock one), but nothing came from the speaker. With the W2182 unpowered the I2S link to the PMIC (fact 48) is open. | s75 | owner's report via the coordinator; fact 48 | verified (hardware); cause: schematic |
| 50 | The stock S75 (v40, emulator) uses RINGIN once in the first 45 s: at 9.848 s MONO_CONTROL = 0x04 (RINGIN) with GAIN_0 0x1C then 0x24, at 10.680 s back to 0x00. DAC_CONTROL stays 0x00 (no I2S playback). GPIO 57 is ALT2 output from 0.187 s (which peripheral drives it there isn't known). Its switch-on melody (4.72 s) goes through I2S (MONO_CONTROL 0x01, DAC_CONTROL 0x72). Digit keys pressed at the idle screen (about 40 s) made no PMIC audio writes, and LINEA/LINEB were never routed. | s75 | stock S75 v40 in the emulator, `--trace-io PMIC,GPIO`, 2026-12-06 (PCs A01CBBEC for GPIO 57) | from stock code (trace) |
| 113 | **Stock v47's audio, outside the W2182** (plain emulator, [w2182.md](w2182.md) fact 61): the switch-on melody's PMIC writes are v40's (fact 50); at its stop the stock parks the I2S2 pins as GPIOs (CLK0, TX, CLK1 low, WA0, WA1 high, RX input; PC A01CD998) before the gains are muted, which FW89 now does too (`hal_dsp_i2s_park()`); RINGIN again at 10.87 s; digit keys at idle make no audio write. Ringtone previews weren't reached (the emulator's accessory reads as a car kit). | s75 | stock v47 in the emulator, `--trace-io PMIC,GPIO,CGU`, 2026-12-11 | from stock code (trace) |
| 114 | **The I2S path's W2182 balls** (refines fact 29): the SGOLD2's I2S2 lines reach the chip's GPIOC port (CLK0_TX GPIOC2 E18, WA0_TX GPIOC3 D18, TX GPIOC4 E15, CLK1_RX GPIOC5 E16, WA1_RX GPIOC6 B15, RX GPIOC7 A15), the PMIC's lines leave from its GPIOD port (RXCLO GPIOD0 W2, RXWAO GPIOD1 V1, RXDAO GPIOD2 V2, TXCLO GPIOD4 W4, TXWAO GPIOD5 V3, TXDAO GPIOD6 V4). The chip's routing between the two ports: [w2182.md](w2182.md) facts 65-66. | s75 | p28/sheet54 (rendered crop of the GPIO block) | schematic |
| 35 | Headset: PMIC STEREO1_OUT, STEREO2_OUT and PHANTOM_BUF_OUT → IO connector pins 8, 10, 9; headset microphone MICEA (12) and MICEB (14). The PMIC's MIC1A/MIC1B are wired through 33N (unlike the EL71). No headset-detect pin: detection goes through the IO connector's serial lines, as on the EL71. | s75 | p13/sheet15; p11/sheet13 | schematic (detection: inference) |

### Lights, vibra

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 36 | Backlight sinks: PMIC LIGHT_PWM1 → V2302 → `LIGHT_DISP` (R2311 39R); LIGHT_PWM2 → V2330 → `LIGHT_KP` (R2332 120R). The keypad LEDs V11–V16 are on the keypad board, VCC_LIGHT to LIGHT_KP. | s75 | p19/sheet23; p36 | schematic |
| 37 | All LED anodes are on VBOOST from the LM2733 boost converter N1330, whose SHDN is gated exactly as on the EL71: D1391 NAND of the PMIC's VSIM1CTRL (G3) and `LED_FL_OFF` (GPIO 43), D1392 AND with `EXTBOOST_EN` (PMIC LED2). So the backlight needs EXTBOOST_EN high and not both VSIM1CTRL and LED_FL_OFF high. | s75 | p11/sheet13 | schematic (condition: inference) |
| 38 | Vibra: PMIC `VDD_VIBRA` → connector XG2100 (2 contacts), with RB548W V2100 across it. | s75 | p17/sheet21 | schematic |
| 45 | LED flash (sheet49 "LED FLASHLIGHT"): VBOOST → R4903 10R → flash LED V4902 (LTW-591DS) → MOSFET V4903 (FDC633) → R4904 56R → GND. V4903's gate is `LED_FL_EN` through R4901 2K7, with R4902 100K to GND. A second FDC633, V4904, adds R4907 11R in parallel to the 56R; its gate is `LED_FL_TRIG` through R4909 2K7, with R4908 100K to GND. In the BC846S V4901, one transistor (base `LED_FL_OFF`, T_OUT0, through R4900 2K7) pulls V4904's gate low; the other (base on the 56R node) pulls V4903's gate down, a current limit of about 0.65 V / 56R ≈ 12 mA without V4904 (inference). So **the LED lights whenever LED_FL_EN is high and VBOOST is up**; `LED_FL_OFF` can only cut the flash path, not the steady one. | s75 | p26/sheet49 | schematic (current limit: inference) |
| 46 | `LED_FL_EN` is the W2182's **GPIO3** (ball B1), `LED_FL_TRIG` its GPIO17 (J2) and `EXT_FL_TRIG` its GPIO18 (K2). Sheet49 prints DSPIN1 under LED_FL_TRIG, a label from the EL71's version of the sheet (there LED_FL_EN is DSPIN1, GPIO 63, and LED_FL_TRIG is I2S1_CLK1, GPIO 112: [board-el71.md](board-el71.md) fact 52); on the S75 the SGOLD2's DSPIN1 is `MM_INT1` (fact 26) and GPIO 112 is `MM_EN` (fact 25). No SGOLD2 pin and no PMIC output can switch the LED on; the PMIC reaches it only through VBOOST, which LIGHT_CONTROL's LED2 bit (`EXTBOOST_EN`) starts together with the backlight (fact 37). | s75 | p28/sheet54; p26/sheet49 | schematic |
| 47 | **Hardware, owner's S75, run 6 (2026-12-06):** the camera flash LED came on steadily at the moment the screen backlight did and stayed on until the battery was taken out. FW89 had powered the W2182 (MM_EN high, its reset released, DIF_BYPASS high; [display.md](display.md) fact 31) without the stock's register set-up, then switched the backlight on (LIGHT_CONTROL 0x3E). Runs 1–5 ran the same W2182 step but never reached the backlight, and the owner saw no light. So the W2182 at its reset state (core powered, not set up) holds GPIO3 high, as an output or through a pull-up stronger than the 100K (inference). Since then the boost starts only after FW89 read the W2182's GPIO3 back as an output driven low, otherwise the W2182 is powered down (D46; [w2182.md](w2182.md) "Sequence", [../ramboot.md](../ramboot.md) "S75 display: the boost gate"). | s75 | owner's report via the coordinator; facts 37, 45, 46 | verified (hardware); cause: inference |

### Serial port, IrDA, test points, JTAG

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 39 | IO connector X1504 (12 contacts + 13/14): 1 POWER, 3 TX, 4 RX, 5 CTS, 6 RTS, 7 DCD, 8 STEREO1_OUT, 9 PHANTOM_BUF_OUT, 10 STEREO2_OUT, 11 GND_MIC, 12 MICEA, 14 MICEB ("* means only graphical symbol" on CTS and DCD). The lines pass Z1501 (EMIF05MUX02) enabled by `SERIAL_EN` (T_OUT10, GPIO 53) to AC_TX, AC_RX, AC_CTS, AC_RTS, AC_DCD; USB shares contacts through R1531/R1532. USART0 RTS/CTS are crossed as on the EL71. | s75 | p13/sheet15; p8/sheet10 | schematic |
| 40 | USART1_TXD (G18, GPIO 17) is `IR_TX` and USART1_RXD (F17, GPIO 16) is `IR_BT_RX`: the IrDA transceiver (sheet26, shutdown SD = `IR_SEL`, T_OUT12) and the Bluetooth chip's HCI share USART1's receive line. The bsp calls GPIO 17 `LIGHT_PWM3` (an EL71 name; the S75 has no such light). | s75 | p8/sheet10; p20/sheet26; p27/sheet51 | schematic |
| 41 | `BT_WAKEUP_GSM` is KP_IN6; Bluetooth is a BRF6150 (D5100) with HCI on USART1 (BT_TX from IRDA_TX, BT_RTS/BT_CTS). | s75 | p8/sheet10; p27/sheet51 | schematic |
| 42 | JTAG and trace pads: DB_TDI TP1016, DB_TDO TP1017, DB_TMS TP1018, DB_TCK TP1019, DB_TRST TP1020, DB_RTCK TP1021, plus DB_ETMSYNC, DB_ETMCLK and DB_TRACEPKT2/4–7 on SW_TP1022 onwards. EBU address test points SW_TP1200–1231 carry the note "SW-TESTPUNKTE must be available without opening the mobile case!". | s75 | p8/sheet10; p10/sheet12 | schematic |
| 43 | Hardware ID straps: HW_DET_MOB_TYPE1 (R1045), TYPE2 (PIPESTAT1, R1046), TYPE3 (PIPESTAT2, R1047), HW_DET_BLUETOOTH (R1055), HW_DET_BAND_SEL (R1052) 100K to GND ("Minos solution"); TYPE4 (TRACEPKT0) to GND through XG1012. All zero: ID 400, as `boards/s75.toml` says. | s75 | p8/sheet10 | schematic |

### Flash and SDRAM

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 44 | One Intel PF38F4460LVYTB0 stack (D1250): F1_CE = CS0_FLASH, F2_CE = CS2_FLASH, F3_CE = CS3_MEMORY, R1_CS = CS1_SDRAM, F_RST = FLASH_RESET, F_CLK = BFCLKO, F_WP1/2 R1252 100K, F_VPP R1254 10K. This confirms the second flash die on CS2, which [../research/flash-and-boot.md](../research/flash-and-boot.md) marks as assumed and the bsp models (CS0 0x880D, CS2 0x881C). | s75 | p10/sheet12 | schematic |

## Cross-check with FW89's board data

Pins in `tmp/gen/s75/board.h` (boardgen from `boards/s75.toml` and the bsp), against p8/sheet10
unless noted. Keypad pins 0–4 and 7–10 agree as on the EL71.

| GPIO | FW89 name | SGOLD2 pin (ball) | Schematic net | Result |
|---|---|---|---|---|
| 5 | KP_IN5_OUT6 | KP_IN5 | KP_IN5_OUT6 | agrees |
| 6 | BT_WAKEUP_GSM | KP_IN6 | BT_WAKEUP_GSM | agrees |
| 11–15 | AC_RX, AC_TX, AC_CTS, AC_RTS, AC_DCD | USART0_RXD, TXD, RTS, CTS, DSPOUT0 | same | agrees |
| 16 | BT_RX | USART1_RXD (F17) | IR_BT_RX | agrees (shared with IrDA) |
| 17 | LIGHT_PWM3 | USART1_TXD (G18) | **IR_TX** | **differs** (fact 40) |
| 18, 19 | BT_RTS, BT_CTS | USART1_RTS, CTS | same | agrees |
| 35–38 | BT_PCM_* | I2S1_CLK0, RX, TX, WA0 | same | agrees |
| 43–51 | LED_FL_OFF, PM_CHARGE_UC, RF_FE_CTR_GSM/DCS/RX, RF_ANT_DET, PM_SSC_CS, PM_RF2_EN, RF_BAND_SW | T_OUT0–8 | same | agrees |
| 53 | SERIAL_EN | T_OUT10 | SERIAL_EN | agrees (T_OUT9 and T_OUT11 are test pads only) |
| 55 | IR_SEL | T_OUT12 | IR_SEL | agrees |
| 57 | PM_RINGIN | RF_STR1 | PM_RINGIN | agrees |
| 58 | MMC_VCC_EN | CLKOUT0 | MMC_VCC_EN | agrees |
| 61, 62 | CLK32, PM_WADOG | DSPIN0, DSPOUT1 | same | agrees |
| 63 | MM_INT1 | DSPIN1 | MM_INT1 | agrees |
| 66–70, 72 | HW_DET_* | PIPESTAT0–2, TRACEPKT0, 1, 3 | same | agrees; ID 400 (fact 43) |
| 77 | MMC_CD | FCDP_RB | MMCI_CD | agrees, polarity too (fact 13) |
| 90 | MM_INT0 | CIF_RESET (C8) | MM_INT0 | agrees |
| 100 | EXT_FL_TRIG | DIF_VD (B3) | EXT_FL_TRIG | agrees |
| 101 | RF_TPA_DIG | DIF_RESET2 (C4) | RF_TPA_DIG | agrees |
| 110 | BT_TX | IRDA_TX | BT_TX | agrees |
| 112 | MM_EN | I2S1_CLK1 | MM_EN | agrees |
| 87, 89 | (none) | CIF_HSYNC, CLKOUT2 | **DIF_BYPASS, DIF_RESET** | **missing** in the bsp (fact 32) |

Other board data:
- **LCD0:** `boards/s75.toml` (via the bsp) puts the SSD1286 on the DIF with RESET = DIF_RESET1.
  On this board DIF_RESET1 is a test pad and the panel sits behind the W2182 (facts 23–28). This
  is fine in the emulator, but a driver written against it won't light the real screen.
- **Audio:** the bsp's PMIC I2S on `DSP:I2S2_*` skips the W2182 (fact 29).
- **Keys:** positions agree (facts 4, 6, 7); [1,6]/[2,6] are labelled OPERATOR/TASK on the keypad.
- **ADC:** `M_1` 330k/220k agrees (fact 14).
- **Flash:** CS0 + CS2 agree (fact 44).

## Charging and Bluetooth in the stock (2026-12-15)

| # | Fact | Source | Confidence |
|---|---|---|---|
| 115 | **Charging:** the S75's stock (v47 and v52) carries the EL71's battery rows (A041A60C, A041AB54), supply records (A03F7304, A03F7864) and profile (A03F74F8, A03F7A58) unchanged, and its state machine is the EL71's logic; the request-to-code thresholds are the EL71's (v47 A01C9A50); `PASIC_SetChargeCurrent` (v47 A01F2E14, v52 A01F2F1C) uses the EL71's codes and bits but writes CHARGE_CONTROL once, as a whole value. Details: [charging.md](charging.md) facts 62-66. FW89 charges on the S75 with that one-write form. | S75v47 disassembly, raw bytes of S75v52 | from stock code; bus bytes: inference |
| 116 | **Bluetooth's start is not in the stock's trace:** S75v52 in the emulator never starts the controller (40 s, `--gsm off`): PMIC 0x58 = 02 once in `pasic_init`'s burst, `CLK32K_EN` never set, the BT pins at their start-up table's values (16 input, 18 output high, 19 input, 110 output high; GPIO 55 `IR_SEL` output high), USART1 idle. FW89 drives the S75 with the EL71's sequence; unverified ([bluetooth.md](bluetooth.md); [the emulator's part, fixed](../emu-gaps/README.md#fixed-upstream)). | stock trace | verified (emulated); FW89's sequence: inference |

## Open questions

- How the W2182 is set up for bypass and what the stock firmware writes to it (fact 31),
  including the level it gives GPIO3 (`LED_FL_EN`, fact 46). This blocks the S75 display, audio
  and any use of the backlight on hardware (fact 47), not in the emulator. The emulator can't
  show it: the stock polls the W2182 at 0xFA0F0000, gets 0 and gives up (v40 PC A02AF1F4,
  18557 reads), so its set-up writes never run there. The stock pin sequence is
  in [display.md](display.md) facts 28–31; its register writes through the MMICIF are not
  decoded yet.
- Whether DIF_BYPASS high or low selects bypass. The stock firmware drives it high once it has
  set the W2182 up and goes back to the DIF ([display.md](display.md) fact 30), so high is
  likely.
- The `SERIAL_EN` level that enables the serial switch (as on the EL71).
- A sound path without the W2182 (fact 48): the AFE line (LINEA/B) needs the stock S75's AFE and
  PMIC values for it, which a trace of a stock call would show (the emulator has no documented
  voice call); RINGIN needs the peripheral behind GPIO 57's ALT2. The AFE runs at 8 kHz (the bsp's
  EL71 AFE test), so it would carry beeps and voice, not music.
