# EL71 board (from the service schematic)

## Summary

What the EL71's service schematic says about the parts FW89 v1 drives: keypad and side keys, END,
slider, memory card, battery measurement, PMIC, LCD, audio, vibra, lights, serial port, test points
and memory. The last section checks every pin in FW89's generated board data
(`tools/boardgen/boardgen.py --board el71`) against the schematic.

Most of it agrees with the bsp. The differences that matter:
- The **card detect works the other way round** from the emulator: high with a card, and only
  while the card is powered (facts 20–22).
- The bsp's **slider switch names were swapped** against the schematic until bsp 8bf8f314 (fact 13).
- The keys at matrix [1,6] and [2,6] have **different names** in the schematic (fact 6).
- The display and keypad **backlights need the PMIC's boost converter** (VBOOST), which is enabled
  by a PMIC output and can be cut by `LED_FL_OFF` (facts 48–50).
- The **serial port** reaches the connector only through a switch enabled by `SERIAL_EN`
  (fact 58).

## Sources

All facts come from `/workspace/reference/schematic/EL71_schem/TD_Repair_EL71 Diagram
Set_R1.0.pdf` (37 pages, text-searchable; schematics are never copied into the repo), read with
`pdftotext -layout` and checked against renders of the sheet regions. It holds two boards:

| PDF pages | Board | Sheets used here |
|---|---|---|
| 1–27 | "Swift Mainboard B2+ build", Q2620-A5, drawn 15.03.2005, version 1 (change 36309, 09.02.2006) | p6 = sheet10 SGOLD2, p7 = sheet11 supply, p8 = sheet12 flash/SDRAM, p9 = sheet13 PMIC, p10 = sheet14 battery connector, p11 = sheet15 IO connector, p14 = sheet22 display/slider connector, p15 = sheet23 backlight control, p16 = sheet24 slider LED, p17 = sheet27 keypad interface, p18 = sheet35 camera interface, p21 = sheet48 MMC reader, p22 = sheet49 LED flash, p23 = sheet51 Bluetooth |
| 28–37 | "SLIDER MMI SWIFT B2", Q2620-D4, 14.02.2005, version 1 (change 32583, 18.11.2005) | p31 = sheet22 B2B and display connectors, p32 = sheet28 keypad backlight and open/close detection, p33 = sheet29 keypad |

Source column: `p6/sheet10` means PDF page 6, sheet 10 of that board. Ball names are the SGOLD2
(D1000, `PMB8876X-V2.1_J11`) package balls; GPIO numbers are the bsp's
(`third_party/bsp/lib/data/pmb8876.cfg`).

**Confidence** for schematic facts: *schematic* means drawn in the service schematic and not yet
tried; it ranks with *from stock code* in [README.md](README.md). *inference* means concluded from
the drawing.

## Facts

### Keypad, END and side keys

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | The matrix uses KP_IN0–KP_IN4 (balls D2, D1, D5, F5, E3), KP_OUT0–KP_OUT3 (D3, F4, C2, C1) and KP_IN5 (E2) as an extra column named `KP_IN5_OUT6`. KP_IN6 (E1) is not connected. | el71 | p6/sheet10 | schematic |
| 2 | Digit keys are on the base keypad flex: connector X2705 (16 pins) carries KP_OUT0 (pin 4), KP_OUT1 (5), KP_OUT2 (6), KP_IN1 (13), KP_IN2 (12), KP_IN3 (11), KP_IN4 (10), VBOOST (8) and LIGHT_KP (9). The switches themselves are on the flex, not drawn. So the 12 digit keys are KP_OUT0–2 × KP_IN1–4, as in the bsp. | el71 | p17/sheet27 | schematic (switch positions: inference) |
| 3 | The slider board holds the navigation, soft, call and END keys (sheet29, SG29xx). Column KP_OUT3: KP_IN0 NAV_UP (SG2903), KP_IN1 NAV_RIGHT (SG2908), KP_IN2 NAV_CENTER (SG2913), KP_IN3 NAV_LEFT (SG2918), KP_IN4 NAV_DOWN (SG2922). | el71 | p33/sheet29 (slider board) | schematic |
| 4 | Column KP_IN5_OUT6: KP_IN0 SEND (SG2900), KP_IN1 "DIRECT LINE" (SG2904), KP_IN2 MUSIC (SG2909), KP_IN3 SOFT_LEFT (SG2901), KP_IN4 SOFT_RIGHT (SG2902). | el71 | p33/sheet29 | schematic |
| 5 | END (SG2930) connects `KP_ON_OFF` to GND; it is not in the matrix. KP_ON_OFF goes to the PMIC's ON_OFF input (ball M10) with R1303 330K to BATT+; the PMIC's ON_OFF_OUT (M11) drives `KP_IN0`. Test points TP2900 (slider) and TP1301 (main board) are on KP_ON_OFF. | el71 | p33/sheet29; p9/sheet13 | schematic |
| 6 | The bsp names [1,6] (KP_IN1 × KP_IN5_OUT6) MUSIC and [2,6] PLAY_PAUSE; the schematic labels them DIRECT LINE and MUSIC. The positions agree, the names don't. The stock key table settles it: the schematic is right and the bsp's names are shifted by one key ([keypad.md](keypad.md) fact 19). | el71 | p33/sheet29; bsp `siemens-el71.toml:248-249` | schematic |
| 7 | Side keys: KP_IN1–KP_IN4 also go to the camera flex connector X3500 (fact 8); the switches to GND sit on that flex and are not drawn. The bsp's [n,10] keys (CAMERA, PTT, VOLUME_UP, VOLUME_DOWN on KP_IN1–4 to GND) fit this wiring; their names can't be checked in the schematic. | el71 | p18/sheet35 | schematic (names: not in source) |
| 8 | X3500 pins: KP_IN1 23, KP_IN2 24, KP_IN3 17, KP_IN4 18. | el71 | p18/sheet35 | schematic |
| 9 | The slider connector X2201 (main board, 40 pins) carries KP_IN0–4 (pins 27–31), KP_OUT3 (15), KP_IN5_OUT6 (16) and KP_ON_OFF (17), so all slider keys and END are on the slider board. | el71 | p14/sheet22 | schematic |

### Slider

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 10 | The slider board has one hall switch, S3251 (SH248CSP). Its output drives `OPEN_CLOSE_SW1` through R3254 10R, with R3252 100K pull-up to 2.65V; supply through R3253 33R from 2.65V. | el71 | p32/sheet28 "OPEN_CLOSE_DETECTION" (slider board) | schematic |
| 11 | `OPEN_CLOSE_SW1` reaches the SGOLD2 at DIF_HD (ball B4, GPIO 99), through slider connector X2200 pin 21 / X2201 pin 38. | el71 | p6/sheet10; p31; p14/sheet22 | schematic |
| 12 | `OPEN_CLOSE_SW2` is on MMCI_DAT1 (ball D12, GPIO 39) and on X2201 pin 19, but the slider board's X2200 doesn't carry it. Its source (a second sensor on the slider flex, or nothing) is not drawn. No pull-up is drawn on the main board. | el71 | p6/sheet10; p14/sheet22; p31 | schematic |
| 13 | **Discrepancy:** the bsp aliases MMCI_DAT1 = OPEN_CLOSE_SW1 and DIF_HD = OPEN_CLOSE_SW2 (`siemens-el71.toml:228-229`), the reverse of facts 11–12. Its fixed input `OPEN_CLOSE_SW2 = 1` is pin 99, which the schematic calls SW1 (the hall switch). See [../emu-gaps/2026-12-06-el71-board-names.md](../emu-gaps/README.md#fixed-upstream); fixed in bsp 8bf8f314 (FW89 from 43e8e23). | el71 | as above | schematic |
| 14 | Hall switch output polarity is not drawn: whether high means open or closed is still open (as in the slider emulator gap). | el71 | – | – |

### Memory card

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 15 | Socket X4899 ("HINGE", microSD/TransFlash pin-out): 1 DAT2, 2 CD/DAT3, 3 CMD, 4 VDD, 5 CLK, 6 VSS, 7 DAT0, 8 DAT1, 0 shield. | el71 | p21/sheet48 | schematic |
| 16 | Only MMCI_CMD (ball E12), MMCI_DAT0 (C12) and MMCI_CLK (C11) reach the socket, through the IP4051CX11 filter Z4801. DAT1 and DAT2 have only R4809 and R4808 100K pull-ups to MMC_VCC. So the card runs in 1-bit mode. | el71 | p21/sheet48; p6/sheet10 | schematic |
| 17 | The IP4051CX11's supply pins (B2, C2) are on MMC_VCC; its internal resistors pull CMD and DAT0 up to MMC_VCC (inference from the symbol). | el71 | p21/sheet48 | inference |
| 18 | Card power: LP3985ITLX-2.9 (N4800) from BATT+, enable VEN = `MMC_VCC_EN`, output `MMC_VCC` 2.9 V (TP4800). MMC_VCC_EN is CLKOUT0 (ball H1, GPIO 58). | el71 | p21/sheet48; p6/sheet10 | schematic |
| 19 | The SGOLD2's MMC pad supply VDDP_MMC (ball A13) is on the always-on 2.9V rail (PMIC VREG1), not on MMC_VCC. | el71 | p7/sheet11 | schematic |
| 20 | Card detect: socket pin 2 (CD/DAT3) → filter D1/D3 → R4807 360K → `MMCI_CD`, with R4806 470K to GND and C4806 18P. MMCI_CD is FCDP_RB (ball G2, GPIO 77, the bsp's `MMC_CD`). | el71 | p21/sheet48; p6/sheet10 | schematic |
| 21 | So a card pulls MMCI_CD **high** through its own DAT3 pull-up (SD spec: 10–90 kΩ inside the card), and only while MMC_VCC is on; without a card, or with the card unpowered, R4806 holds it low. With a 50 kΩ card pull-up the pin sees about 2.9 × 470 / 880 ≈ 1.5 V. | el71 | as above | inference |
| 22 | **Discrepancy:** the emulator's `sd-slot` drives MMC_CD low with a card and high without, on every board (`qemu/hw/sd/sd-slot.c:64`, audit [../research/emulator-audit.md](../research/emulator-audit.md) "Card detect"). See [../emu-gaps/2026-12-06-el71-card-detect-polarity.md](../emu-gaps/README.md#fixed-upstream). | el71 | as above | schematic |

### Battery, charger and analog inputs

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 23 | Battery voltage: BATT+ → R1022 330K → `VBAT` → R1023 220K → GND, into M_1 (ball W17). The ADC sees 0.4 × BATT+. Matches the bsp `M_1` divider. | el71 | p6/sheet10 | schematic |
| 24 | M_0 (U17) = `TVCXO`, with R1018 15K 1% to GND (TP1013): the VCXO temperature sensor ("Temperature sensor X-tal", sheet4). | el71 | p6/sheet10; p5/sheet4 | schematic |
| 25 | M_7 (W15) = `AKKU_TYP`, battery connector pin 2, clamped by BAV99T V1400 to GND and 2.65V. No pull-up is drawn: the battery's type resistor is measured directly (the bsp models it as a 14.8 kΩ resistor). | el71 | p6/sheet10; p10/sheet14 | schematic |
| 26 | M_9 (V17) = `BREF`, R1021 15K 1% to GND (TP1014): a reference resistor (the bsp's 15000 Ω). M_2, M_8 and M_10 are unconnected. | el71 | p6/sheet10 | schematic |
| 27 | Battery connector XG1400 has three contacts: 1 BATT+, 2 AKKU_TYP, 3 GND. There is no separate temperature contact. | el71 | p10/sheet14 | schematic |
| 28 | The PMIC's TBATT input (D12) is tied to 2.65V, so the PMIC doesn't measure battery temperature. | el71 | p9/sheet13 | schematic |
| 29 | Charger path: IO connector POWER (pin 7) → two SI5933DC P-MOSFETs back to back (V1305-1/-2) → R1344 0R15 → BATT+. The PMIC's SENSE_IN1 (M5) and SENSE_IN2 (M6) sense the current, VDD_CHARGE (P6) is its charger supply; CHARGE_CNTRL (N5) and CHARGE_SOURCE (P5) are PMIC outputs that drive the FET gates. | el71 | p9/sheet13; p11/sheet15 | schematic (gate wiring: inference) |
| 30 | The SGOLD2's only charger pin is `PM_CHARGE_UC` (T_OUT1, ball B16, GPIO 44) → PMIC CHARGE_UC (M9). | el71 | p6/sheet10; p9/sheet13 | schematic |

### PMIC

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 31 | The PMIC is D1300, labelled "MOZART" (block "MOZART / TWIGO"); no Dialog part number is printed. | el71 | p9/sheet13; p4 contents | schematic |
| 32 | Control bus: TWI_CLK (P14) = `I2C_CLK`, TWI_DATA (P13) = `I2C_DAT` (SGOLD2 I2C_SCL C3, I2C_SDA E4, R1024/R1025 3K3 pull-ups to 2.65V). TWI_INT (N13) → `PM_INT` (SGOLD2 ball T13, a dedicated input, not a GPIO). TWI_INT_CTRL (L12) is tied to GND. | el71 | p9/sheet13; p6/sheet10 | schematic |
| 33 | No address-select pin is drawn, so the I2C address (0x31 in the bsp) can't be checked in the schematic. | el71 | p9/sheet13 | schematic |
| 34 | The PMIC's SSC port (SSC_CLK M12, SSC_CS N11, SSC_DATA_IN P11) is tied to GND; SSC_DATA_OUT (P12) is open. | el71 | p9/sheet13 | schematic |
| 35 | Watchdog: `PM_WADOG` (DSPOUT1, ball F2, GPIO 62) → R1308 22K → WDOG (P8), test point SW_TP1302. | el71 | p6/sheet10; p9/sheet13 | schematic |
| 36 | Reset and power: RESET_N (K3) → R1399 4K7 → `PM_RESET_N` (SGOLD2 RESET); RESET2_N (J3) → `FLASH_RESET` (R1320 22K to 1.8V_MEM2); POWER_ON (M8) → `PM_POWER_ON`, which also enables RF3EN (VDD_BT). ON_OFF2 (P10) = `PM_RTC_INT` (RTC alarm start). | el71 | p9/sheet13 | schematic |
| 37 | SLEEP1_N (L3) = `VCXOEN_UC`, SLEEP2_N (M2) = `BT_VCXOEN`; RF2EN (B3) = `PM_RF2_EN` (T_OUT7, GPIO 50); OUTPORT (N14) → `BT_RESET`. | el71 | p9/sheet13 | schematic |
| 38 | Regulators: VREG1 → 2.9V; VREG3 → 2.65V; VREGMEM1 → 1.8V_MEM1 (EBU pads); VREGMEM2 → 1.8V_MEM2 (flash/SDRAM); VREGUSB → VDD_USB; USBHS1 → USB_MODE; VIBRA → VDD_VIBRA; VSIMREGA → VDD_SIM; VLPREG → VDD_RTC; VAUDREGA → VAUDREGA; VRF1/VRF2 → VDD_RF1/VDD_RF2; VRF3 → VDD_BT; VAFC → VDD_AFC; the step-down converter (VBUCK_LX, L1301) makes the 1.5 V core rails. | el71 | p9/sheet13 | schematic |
| 39 | The LCD gets 2.65V and 2.9V (slider connector X2201 pins 2 and 26), both always-on PMIC rails; the card has its own switched LDO (fact 18); audio amplifiers are inside the PMIC (MONO_VDD = BATT+, STEREO_VDD = VAUDREGA). | el71 | p14/sheet22; p9/sheet13 | schematic |
| 65 | VREG2A (M1), VREG2B (P1) and VAUDREGB (A8) go only to their decoupling capacitors (C1329, C1330 near M1/P1; the 2U2 group at A8); no net leaves them. So SUPPLY_ENABLE_1's VREG2B_EN and VAUDREGB_EN (bits 1 and 5, set in the PMIC's reset value 0x2F, cleared by the stock's 0x0D/0x1D) switch regulators with no load: left on they cost only the regulators' own quiescent current. | el71 | p9/sheet13 (render checked) | schematic |
| 40 | SGOLD2 I/O pad rails: VDDP_DIGA/DIGB/DIGC_1/DIGD on 2.65V, VDDP_DIGC_2 on VDD_AFC, VDDP_SIM and VDDP_MMC on 2.9V, VDDP_EBU on 1.8V_MEM1. | el71 | p7/sheet11 | schematic |

### LCD

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 41 | Interface: 8-bit parallel on the SGOLD2's DIF, wired straight to the display: DIF_D0–D7 → DISP_D0–D7, DIF_CS1 (A4) → DISP_CS1, DIF_CD (B5) → DISP_CD, DIF_WR (A3) → DISP_WR, DIF_RD (C5) → DISP_RD, DIF_RESET1 (D6) → DISP_RESET1. DIF_VD (B3) and DIF_RESET2 (C4) both go to `DISP_VD`. DIF_CS2 (E6) is unused. | el71 | p6/sheet10 | schematic |
| 42 | The signals pass the slider connector X2201/X2200 to the display FPC connector X2220 (20 pins): 1 DISP_RESET1, 2 DISP_D1, 3 DISP_D0, 4 GND, 5 DISP_CD, 6 2.9V, 7 2.65V, 8 DISP_CS1, 9 LIGHT_DISP (backlight cathode), 10 VBOOST (backlight anode), 11 DISP_VD, 12 GND, 13 DISP_WR, 14 DISP_RD, 15–20 DISP_D2–D7. | el71 | p31/sheet22 (slider board) | schematic |
| 43 | The controller is inside the display module; the schematic doesn't name it (the bsp says JBT6K71). | el71 | p31 | schematic |

### Audio

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 44 | Digital audio: SGOLD2 I2S2 → PMIC. I2S2_CLK0 (J18) → RXCLO (E2), I2S2_TX (H18) → RXDAO (D3), I2S2_WA0 (J19) → RXWAO (C3): the playback direction. The PMIC's TXCLO (C1), TXDAO (C2), TXWAO (B1) go to I2S2_CLK1 (H17), I2S2_RX (H19), I2S2_WA1 (H16): the capture direction, with its own clock and frame lines. | el71 | p6/sheet10; p9/sheet13 | schematic |
| 45 | Loudspeaker: PMIC MONO1_OUT (A6) / MONO2_OUT (A7), a bridged output, → camera flex X3500 pins 28/27; the speaker is on that flex. Its amplifier is enabled by PMIC registers only (no GPIO). MONO1/2_LP_OUT loop back to MONO1/2_IN through 100N. | el71 | p9/sheet13; p18/sheet35 | schematic |
| 46 | Earpiece: the SGOLD2's own earpiece driver EP_P1/EP_N1 → `EPP1`/`EPN1` → slider connector X2201 pins 21/22. The SGOLD2's EP_PA2 and EPREF go through 100N + 0R to the PMIC's LINEA/LINEB, the analog path into the PMIC amplifiers. Matches the bsp (RECEIVER on DSP:AFE_EP, PMIC LINE on DSP:AFE_EPPA). | el71 | p6/sheet10; p14/sheet22; p9/sheet13 | schematic |
| 47 | Headset: PMIC STEREO1_OUT, STEREO2_OUT and PHANTOM_BUF_OUT (virtual ground) → IO connector pins 12, 10, 11 through 1500R ferrites; headset microphone MICEA/MICEB (pins 9 and via R1508 5K6) into the SGOLD2's MICP2/MICN2 through 33N; MICBIAS_F through R1524/R1525 2K2. There is no headset-detect pin: an accessory is recognised only by the IO connector's serial lines (AC_*), as the bsp models it. The PMIC's own MIC inputs are unused. | el71 | p11/sheet15; p6/sheet10; p9/sheet13 | schematic (detection: inference) |

### Lights, vibra

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 48 | Backlights are three BC846S current sinks: PMIC LIGHT_PWM1 (H14) drives the display backlight `LIGHT_DISP` (V2302, R2311 39R) **and** the slider-top keypad light `LIGHT_KT` (V2350, R2351 150R); LIGHT_PWM2 (G13) drives the base keypad light `LIGHT_KP` (V2330, R2332 75R). Display and navigation-key lights can't be dimmed separately. | el71 | p15/sheet23; p32/sheet28 | schematic |
| 49 | All LED anodes are on `VBOOST`, the output of the LM2733 boost converter N1330 (from BATT+_DCDC). Its SHDN pin is `BOOST_EN` = (NOT (VSIM1CTRL AND LED_FL_OFF)) AND EXTBOOST_EN: D1360 NC7SP00 (NAND of the PMIC's VSIM1CTRL, G3, and `LED_FL_OFF`), D1361 NC7SZ08 (AND with `EXTBOOST_EN`). EXTBOOST_EN is the PMIC's LED2 output (J2), with R1309 100K to GND. | el71 | p9/sheet13 | schematic |
| 50 | So the backlight needs, besides LIGHT_PWM1/2: EXTBOOST_EN high (PMIC LED2 register), and not both VSIM1CTRL and `LED_FL_OFF` (T_OUT0, GPIO 43) high. The PMIC's LED1 (M7) is unused (R1309 is on LED2). | el71 | p9/sheet13 | inference |
| 51 | `LIGHT_PWM3` (USART1_TXD, ball G18, GPIO 17) switches V2404 (SI1902DL/FDG6303N) that pulls the `LED` net through R2417 270R; LED goes to slider connector X2201 pin 25 ("SLI_LED"). | el71 | p16/sheet24; p6/sheet10; p14/sheet22 | schematic |
| 52 | LED flash: FDC633 V4903/V4904 switched by `LED_FL_EN` (DSPIN1, GPIO 63) and `LED_FL_TRIG` (I2S1_CLK1, GPIO 112) through BC846S V4901, cut by `LED_FL_OFF`; cathode `FLASH_LED_K` on camera flex X3500 pins 14/15. | el71 | p22/sheet49; p18/sheet35 | schematic |
| 63 | **Stock rest state of the LED switches on VBOOST** (traced): GPIO 112 `LED_FL_TRIG` manual output low at 0.136 s (PC A04D1774), then at 1.253 s ALT4 at level low (PC A04D1884); GPIO 63 `LED_FL_EN` manual input with pull-down, then manual output low at 1.253 s (PCs A04D1878, A04D1884); GPIO 17 `LIGHT_PWM3` (slider LED, fact 51) manual output low at 0.136 s and again at 1.253 s. Both flash MOSFET gates also have 100K pull-downs (R4902, R4908; the EL71's torch sense resistor R4904 is 75R, the S75's 56R). FW89 (every EL71 build) puts the three pins in manual output low in `hal_light_init()`, before the boost can start; the HAL suite `light` and `ramboot_test.py` check it. | el71 | stock EL71 in the emulator, `--trace-io GPIO,PMIC`, 2026-12-06; p22/sheet49 | from stock code (trace) |
| 113 | **Memory card boot: the lights go off before the hand-over.** The card-boot patch (FW89-hw `vkp/`, EL71 v45) calls the stock's own light-off steps once it has accepted `fw89.img`, as on the S75 ([w2182.md](w2182.md) fact 50): the backlight boost-off 0xA051947C (LIGHT_CONTROL = 0x3A) and the PWM write 0xA04FBA84 for PWM1 and PWM2 with level 0, the same code as the S75 v47's 0xA02107BC and 0xA01F3014 (light state 0xA8E0A95C). In the emulator the three writes land at 5.857 s, 79 ms before the patch's first clock change; FW89 then reads the boost back off, puts GPIO 17, 63 and 112 in output low (6.678 s) and lights its own backlight (7.228 s). `test/emu/sdboot_test.py --board el71` checks this order and that GPIO 17, 63 and 112 are never driven high. | el71 | FW89-hw `vkp/NOTES.md` (capstone over EL71v45 and S75v47); emulator `--trace-io PMIC,GPIO,CGU,USART0`, 2026-12-11 | from stock code; trace (emulator) |
| 64 | VBOOST feeds only LEDs (net index p2; pages 14, 17, 18, 29, 31, 32): the display backlight, the keypad lights, the slider connector and the camera flex (the flash LED's anode; its cathode `FLASH_LED_K` returns to sheet49). Their switches are the PMIC's LIGHT_PWM1/2 sinks and the SGOLD2 pins of fact 63. The other pins the stock drives as outputs in its first 2 s and FW89 leaves alone (18 BT_RTS, 20/21 SSC1, 40/41 MMCI_DAT2/3, 50 PM_RF2_EN, 53 SERIAL_EN, 55 T_OUT12, 90 CIF_RESET, 96 DIF_CS2, 107/109 USIF, 110 BT_TX, 111 IRDA_RX, 113 CIF_PD) switch none of them. | el71 | schematic; the trace of fact 63 compared with FW89's RAM-boot trace | schematic (the other pins: inference from their nets) |
| 53 | Vibra: the PMIC's VIBRA regulator output `VDD_VIBRA` (F1) → slider connector X2201 pin 24; on/off and strength are PMIC registers only. | el71 | p9/sheet13; p14/sheet22 | schematic |

### Serial port, test points, JTAG

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 54 | IO connector X1510 ("Nano_IO_LUMBERG", 12 contacts + shield 13): 1 RTS, 2 CTS, 3 TX, 4 RX, 5 GND, 6 DCD, 7 POWER, 8 GND_MIC, 9 MICEA, 10 STEREO2_OUT, 11 PHANTOM_BUF_OUT, 12 STEREO1_OUT. | el71 | p11/sheet15 | schematic |
| 55 | Test pads "Bootpunkte für Fertigung" (production boot points): TP1550 on TX (pin 3), TP1551 on RX (pin 4), TP1552 on POWER (pin 7), TP1553 BATT+, TP1554 GND. | el71 | p11/sheet15 | schematic |
| 56 | Connector side → phone side through Z1501 (EMIF05MUX02): RTS → AC_RTS, CTS → AC_CTS, TX → AC_TX, RX → AC_RX, DCD → AC_DCD. AC_TX/AC_RX are USART0_TXD (G4, GPIO 12) / USART0_RXD (G1, GPIO 11); AC_CTS is USART0_RTS (H4, GPIO 13) and AC_RTS is USART0_CTS (G3, GPIO 14) (crossed, as in the bsp); AC_DCD is DSPOUT0 (F1, GPIO 15). | el71 | p11/sheet15; p6/sheet10 | schematic |
| 57 | USB shares the RTS/CTS contacts: USB_D+ and USB_D- (SGOLD2 U11/V11) through R1531/R1532 0R, USB_MODE through R1530 1K5. | el71 | p11/sheet15 | schematic |
| 58 | Z1501's EN pin is `SERIAL_EN` (T_OUT10, ball A16, GPIO 53); VCC 2.65V, VBAT BATT+. The serial lines reach the connector only while the switch is enabled; its level for "on" and its state after reset are not drawn. FW89 never drives SERIAL_EN today; the boot ROM's serial boot works on real phones, so the switch passes at least then. | el71 | p11/sheet15; p6/sheet10 | schematic; on/off level: open |
| 114 | The EL71 v45 stock drives `SERIAL_EN` as a manual output, high, at 0.136 s (PC A04D1774) and writes it no more before its memory card boot's hand-over (5.9 s); neither the card-boot patch nor FW89 writes it. So after a card boot the serial switch is as the stock left it, and the console at 115200 ([usart.md](usart.md) fact 7) reaches the connector if high is the switch's "on" level (fact 58). | el71 | emulator `--trace-io GPIO`, card boot, 2026-12-11 | trace (emulator); the on level: open |
| 59 | JTAG: TDI (D19) → `DB_TDI`, TMS (F16) → `DB_TMS`, TCK (E16) → `DB_TCK`, TRST (C19) → `DB_TRST`, each with a pad SW_TP1070/1072/1073/1074; TDO (E17) only on SW_TP1071, RTCK (D18) on SW_TP1075. The DB_* nets end at the top sheet; the debug-connector sheet is EMPTY, so only pads remain. TRIG_IN, MON1, MON2 and the ETM trace pins have pads SW_TP1022–1034. | el71 | p6/sheet10; p4 contents | schematic |
| 60 | Hardware ID straps: only HW_DET_MOB_TYPE4 (TRACEPKT0, R9) has a pull-up (R1044 100K to 2.65V); TYPE1–3, HW_DET_BLUETOOTH and HW_DET_BAND_SEL are pulled down by 100K (R1045–R1047, R1052, R1054). Note "Swift 0001 (1001)". So the ID is 400 + 8 = 408, as `boards/el71.toml` says (the bsp's comment "HWID 407" is a typo; its values give 408). | el71 | p6/sheet10 | schematic |

### Flash and SDRAM

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 61 | One multi-chip package D1250, labelled "512MB/128MB" (512 Mbit flash, 128 Mbit SDRAM = 64 MiB + 16 MiB), no part number printed. F1_CE = CS0_FLASH, F2_CE = CS2_FLASH, F3_CE = CS3_MEMORY, D1_CS = CS1_SDRAM; F_CLK = BFCLKO, WAIT, ADV; F_RST = FLASH_RESET (from PMIC RESET2_N); F_WP via R1252 100K and F_VPP via R1254 10K to 1.8V_MEM2. Consistent with one ST M58PR512LE on CS0 and SDRAM on CS1 ([../research/flash-and-boot.md](../research/flash-and-boot.md), [ebu-sdram.md](ebu-sdram.md)); CS2 and CS3 are routed but unused by the stock firmware. | el71 | p8/sheet12 | schematic |
| 62 | Flash and SDRAM run from 1.8V_MEM2 (FVCC, DVCC, VCCQ); SVCC from 1.8V_MEM1. | el71 | p8/sheet12 | schematic |

## Cross-check with FW89's board data

Pins in `tmp/gen/el71/board.h` (boardgen from `boards/el71.toml` and the bsp), against
p6/sheet10 unless noted.

| GPIO | FW89 name | SGOLD2 pin (ball) | Schematic net | Result |
|---|---|---|---|---|
| 0–4, 7–10 | KP_IN0–4, KP_OUT0–3 | KP_* | same | agrees |
| 5 | KP_IN5_OUT6 | KP_IN5 (E2) | KP_IN5_OUT6 | agrees |
| 11–15 | AC_RX, AC_TX, AC_CTS, AC_RTS, AC_DCD | USART0_RXD, TXD, RTS, CTS, DSPOUT0 | AC_RX, AC_TX, AC_CTS, AC_RTS, AC_DCD | agrees |
| 16–19 | BT_RX, LIGHT_PWM3, BT_RTS, BT_CTS | USART1_RXD, TXD, RTS, CTS | same | agrees |
| 31–34 | I2S_CLK, PM_I2S_ADC, I2S_DAC, I2S_WA0 | I2S2_CLK0, RX, TX, WA0 | I2S2_RXCLO, I2S2_TXDAO, I2S2_RXDAO, I2S2_RXWAO | agrees (named from the PMIC side) |
| 35–38 | BT_PCM_* | I2S1_CLK0, RX, TX, WA0 | same | agrees |
| 39 | OPEN_CLOSE_SW1 | MMCI_DAT1 (D12) | **OPEN_CLOSE_SW2** | **differs** (fact 13) |
| 43 | LED_FL_OFF | T_OUT0 | LED_FL_OFF | agrees; also gates the backlight boost (fact 49) |
| 44–46, 48, 50, 51 | PM_CHARGE_UC, RF_FE_CTR_GSM/DCS, RF_ANT_DET, PM_RF2_EN, RF_BAND_SW | T_OUT1–3, 5, 7, 8 | same | agrees |
| 52, 54 | I2C_2_DAT, I2C_2_CLK | T_OUT9, T_OUT11 | same (camera flex X3500 pins 36/35) | agrees |
| 53 | SERIAL_EN | T_OUT10 | SERIAL_EN | agrees (fact 58) |
| 57 | PM_RINGIN | RF_STR1 | PM_RINGIN | agrees |
| 58 | MMC_VCC_EN | CLKOUT0 (H1) | MMC_VCC_EN | agrees |
| 61 | CLK32 | DSPIN0 | CLK32 | agrees |
| 62 | PM_WADOG | DSPOUT1 | PM_WADOG | agrees |
| 63 | LED_FL_EN | DSPIN1 | LED_FL_EN | agrees |
| 66–70, 72 | HW_DET_* | PIPESTAT0–2, TRACEPKT0, 1, 3 | same | agrees; values give 408 (fact 60) |
| 77 | MMC_CD | FCDP_RB (G2) | MMCI_CD | name agrees; **polarity differs** in the emulator (fact 22) |
| 99 | OPEN_CLOSE_SW2 | DIF_HD (B4) | **OPEN_CLOSE_SW1** | **differs** (fact 13) |
| 110 | BT_TX | IRDA_TX | BT_TX | agrees |
| 112 | LED_FL_TRIG | I2S1_CLK1 | LED_FL_TRIG | agrees |

Other board data:
- **Keys:** every matrix position in `fw89_board_keys` exists in the schematic. Since bsp
  ed6d39f the names agree too (fact 6): [1,6] `BROWSER` (the DIRECT LINE key, the app switcher),
  [2,6] `MUSIC`, [2,10] `PLAY_PAUSE`; before, the bsp called them MUSIC, PLAY_PAUSE and PTT.
  The side keys [1..4,10] are named from the stock key codes in [keypad.md](keypad.md) fact 19.
  FW89 gives play/pause to [2,6] and the music role to the push-to-talk key [2,10] (D20, owner
  2026-12-19), the other way round from the bsp's names.
- **END:** `FW89_BOARD_END_GPIO 0` (KP_IN0 via the PMIC's ON_OFF_OUT) agrees (fact 5).
- **Slider:** `fw89_board_slider_gpio` = {99, 39} (SW1, SW2) lists both pins, so the old name swap
  didn't change FW89's behaviour; only pin 99 is driven by the slider board's hall switch (facts
  10–12).
- **ADC:** `M_1` 330k/220k agrees (fact 23); M_0, M_7 and M_9 agree in kind (facts 24–26).
- **LCD0:** CS = DIF_CS1, CD, WR, RD, RESET = DIF_RESET1 agree (fact 41).
- **PMIC:** address 0x31 and revision 0xED can't be checked (fact 33); `backlight = "pmic"`
  agrees, with the boost condition of fact 50.
- **Flash/SDRAM:** sizes and chip selects agree (fact 61).

## Open questions

- Where `OPEN_CLOSE_SW2` comes from, and which level of SW1 means "open" (facts 12, 14).
- The level of `SERIAL_EN` that enables the serial switch, and its state after reset (fact 58):
  needed by T7.4 before relying on the serial console on hardware.
- What VSIM1CTRL is used for besides the boost gate (fact 49); whether the stock firmware sets it.
