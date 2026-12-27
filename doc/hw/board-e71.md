# E71 board

What FW89 needs to know about the BenQ-Siemens E71, an ELKA phone like the EL71
([board-el71.md](board-el71.md)) without the slider and with an FM radio. Both phones run the
`sgold2-240x320` image; the board descriptor selected at start holds the differences
(`boards/e71.toml`).

Confidence levels as in [README.md](README.md). "Schematic" sources are
`TD_Repair_E71 Diagram Set_R1.0.pdf`; the stock firmware is E71v45.

## Detection and storage

- **Hardware ID 413:** the board straps are 1101 in MOB_TYPE4 to MOB_TYPE1 order (fact 9). The EL71
  is 408.
- **Flash:** one 64 MiB die on CS0. The clean backup's is the ST 0020:8819. FW89's detection takes
  any 64 MiB die, or two of 32 MiB, that its NOR driver programs (`[detect]` in `boards/e71.toml`).
  The burst timing is for the ST and for the Intel 0089:887E found on an EL71
  (`hal_board_flash_timing()` in `hal/src/board/board_match.c`), which the stock's flash driver
  treats with the same descriptor (chip type 0x0E, [imei.md](imei.md) fact 6). The hardware kit's
  `e71.sh` accepts both.
- **Bootcore:** BC85 version 0300, with the name at file offset 0xC70 and the version, followed by
  `LS`, at 0x1200.
- **Install:** the E71 is flashed, never RAM booted.

The [EL71 flash map](../architecture.md#el71-flash-map) applies to the E71 too. The volume labels,
32 bytes before the end of each 256 KiB block of the clean E71v45 image, give these runs (offsets in
the backup):

| Offset | Volume | Blocks | Stock mount |
|---|---|---:|---|
| 0x2040000 | FFS_2 | 32 | /config |
| 0x2840000 | FFS_0 | 71 | /data |
| 0x3A00000 | FFS_1 | 20 | /cache |

## Display, keys and audio

- The JBT6K71 panel is mounted at 180 degrees, as on the EL71.
- The matrix has contacts for MUSIC and PLAY_PAUSE, which FW89 leaves out (the phone has no such
  keys: END opens the switcher), and both volume keys. There is no slider,
  push-to-talk key or separate camera key in the board data. DIF_HD, the EL71's slider input, is a
  strap that detects the FM hardware.
- The stock's mask 0801 DSP stream is the EL71's, at CPU address 0xA0C77414. Its own routing script
  starts at 0xA080A686; the length entry at file offset 0x12D64FC gives 0x3343 words.
  `boards/e71.toml` pins the SHA-256 of both.
- The DSP's AFE_EP and the FM chip feed the PMIC's line input. FW89 has no FM driver.

## Backlight

The E71 has neither the EL71's external LM2733 boost converter nor its EXTBOOST_EN gate.

| # | Fact | Source |
|---|---|---|
| 1 | VBOOST comes from the D1094's own DC-DC step-up: BOOST_OUT (H12) drives FET V1376 (FDFMA3N109) from BATT_DCDC through L1302, with feedback on BOOST_FB and BOOST_IFB_P/N. LED1 (M7) is SLI_LED. LED2 (J2) is unconnected. LIGHT_PWM1 (H14) is LCD_BCKLT_PWM and LIGHT_PWM2 (G13) is KPD_BCKLT_PWM. | `TD_Repair_E71 Diagram Set_R1.0.pdf` p10 (sheet13), schematic |
| 2 | The stock E71v45 switches the step-up with SUPPLY_ENABLE_2 bit 2 (VBOOST_EN). On: 0C = 07, 07 = 0D, 0C = 05, then 12 and 13 = 40, later 50. Off: PWM1 and PWM2 fade to 00, then 07 = 09. LIGHT_CONTROL (14) is written once at start (BA with the emulator's PMIC) and never during on or off. | stock E71v45, `emu.py start --device siemens-e71 --trace-io PMIC --trace-time`, 30 s of boot and fade, from stock code (trace) |
| 3 | The EL71's sequence (LIGHT_CONTROL LED2) lights nothing on the E71: no PMIC error is reported and the screen stays dark. FW89 uses the stock sequence of fact 2, with the keypad light (PWM2) at the display's level ([backlight.md](backlight.md)). | seen on an E71 (hardware); `hal/src/light/light.c` |

## Flash and model record

| # | Fact | Source |
|---|---|---|
| 4 | Not every E71 has the BC85 model tag at 0x3E000: a tester's E71 (BC85 v0300, stock firmware model record `E71` / `BENQ-SIEMENS` at 0x8FC70) has 0xFF there; the clean E71v45 backup has `E71`. fw89img accepts such a base by its model record. | tester's backup `E71_(Password_Boot)_2026-12-14_23-55-17_From_00.bin` (not committed) |
| 5 | On the tester's E71 a 16-byte buffered program (0xE9) over an A half that already held data timed out: closing a sieffs journal (`3333 0400 4c450000` at 0x393C2E0, `3333` to `0000`) logged `data: program at 0x213c2f0: timeout` twice. A directory entry next to one already in its A half was lost the same way. Whether the set-up or the program timed out isn't known. FW89 changes such words with single-word programs, as the stock does (nor-flash.md fact 37). | log of the E71 (hardware) |

## Charging

The E71v45's charging is the EL71v45's code and tables, function for function
([charging.md](charging.md) fact 61). FW89 charges on the E71 as on the EL71 (D98). **Open safety
issue:** an E71 charging under FW89 with the radio on was switched off by its PMIC for battery
overvoltage ([charging-overvoltage.md](charging-overvoltage.md#e71-with-gsm-on)).

## Bluetooth

The E71 has the EL71's BRF6150, wired the same way, and FW89 drives it with the EL71's sequence
([bluetooth.md](bluetooth.md)); the local name is `FW89 E71`. Not run on an E71.

| # | Fact | Source |
|---|---|---|
| 6 | Sheet51 "BLUETOOTH Solution 2" (5100-5199): BRF6150 D5100. HCI_RX (E4) = BT_TX from USART1 TXD, HCI_TX (E5) = BT_RX to USART1_RXD, HCI_RTS (E7) = BT_CTS to USART1_CTS, HCI_CTS (E8) = BT_RTS from USART1_RTS. NSHUT_DOWN (E3) = BT_RESET. SLOW_CLK_IN (F6) = CLK32. XTALP_FAST_CLK_IN (E2) = BT_SIN26M through C5122/R5122. IO0_EXT_CLK_REQ_OUT (D7) = BT_VCXOEN. PCM: AUD_IN/OUT/CLK/FSYNC = BT_PCM_IN/OUT/CLK/SYNC on I2S1_TX/RX/CLK0/WA0. Supplies VDD_BT and VDD_BT_RF2, I/O at 2.65V. TX_DEBUG goes to SW_TP5114. | `TD_Repair_E71 Diagram Set_R1.0.pdf` p25 (sheet51), schematic |
| 7 | PMIC D1300 ("MOZART"): OUTPORT (N14) drives BT_RESET; VRF3 (C14) gives VDD_BT through XG1335; BT_VCXOEN goes to SLEEP2_N (M2). On sheet10 CLK32 is DSPIN0 (F3), as the shared ELKA include says. | same PDF p10 (sheet13) and p7 (sheet10), schematic |
| 8 | Stock E71v45 starts the controller as the EL71 does ([bluetooth.md](bluetooth.md), "Stock EL71 v45 start"): at 2.4108 s `CGU_CON2` 2000E123 → 2100E123 (`CLK32K_EN`), PMIC 0x58 = 02, USART1 CLC 0x200, BG 9, FDV 0x16B (115200 baud) with RTS/CTS (FCCON 0x713), then 0x58 = 02, 06. If CTS never comes (an emulator board without the controller), the stock retries at 2.6195 s and 2.8224 s, then leaves reset low. USART1 code at PCs A04BCC34–A04BD15C, A04BA0B8–A04BA1C4. | stock E71v45, `emu.py start --device siemens-e71 --trace-io USART1,PMIC,CGU --trace-time`, from stock code (trace) |
| 9 | Hardware ID straps (sheet10): MOB_TYPE1 R1041, TYPE3 R1053 and TYPE4 R1046 100K to 2.65V; TYPE2 R1049, HW_DET_BLUETOOTH R1055 and HW_DET_BAND_SEL R1052 100K to GND. ID 400 + 13 = 413, as the bsp says; the Bluetooth strap is 0, as on the EL71 (board-el71.md fact 60). HW_DET_FM-Radio (DIF_HD) has R1015 100K to 2.65V. Whether the stock gates Bluetooth on the strap was not checked; the prototype's own strap reading is unknown (FW89 reads only TYPE1–4). | same PDF p7 (sheet10), schematic |
| 10 | A prototype E71 (hwid 413) has stock firmware with Bluetooth: its sw45 backup matches the clean E71v45 everywhere from 0x20000 to 0x2000000 except 0x30000–0x8FFFF (per-phone blocks), so it runs the code of fact 8; its sw37 backup has the Bluetooth menu strings too. Neither backup's FFS (Data, Cache, Config) holds a Bluetooth pairing or settings file, so they don't show whether Bluetooth was ever used. | `tmp/E71 prototype  351776010757029_sw45.bin`, `…_sw37.bin` (not committed), compared by 64 KiB block; `sieffs IMAGE tree` on copies |

## PMIC start-up image

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 11 | **An unknown identification (type 0xF): the stock E71v45 writes its own start-up image, not the EL71's "nothing"** (pmic.md fact 35). Traced to 2.9 s: IRQ_MASK_1 0A, IRQ_MASK_2 40 (0.270 s); SUPPLY_ENABLE_1 05, later 15 with the audio regulator (2.010 s); RF_VOLTAGE 12, then 1A between RF_ENABLE 01 and 03 (1.252 s); LIGHT_ENABLE 07; LIGHT_CONTROL BA once at start; SUPPLY_ENABLE_2 09 (0.319 s), LIGHT_ENABLE 07 then 05 with 07 = 0D (2.212 s, fact 2); SUPPLY_MODE 06; CHARGE_CONTROL 00, 08, 00 with the data cable (0.843-1.063 s); OUTPORT 02. `boards/e71.toml`'s unknown-identification block holds these values. For types 0–5 see fact 12. | e71 | stock E71v45, `emu.py start --device siemens-e71 --trace-io PMIC --trace-time`, from stock code (trace) | verified (emulated) |
| 12 | **The E71v45's per-type start-up image for types 0–5 is the EL71v45's** (pmic.md fact 25), with one difference: `pasic_init_registers` E71 A057A558 (EL71 A057C960) stores the same shadows for types 0 and 1 (06 = 0D, 07 = 01, 09 = B7, 0A = 0E, 0B = 01, 0C = 06, 10 = 00, 14 = 01) and writes 07, 06, 08, 09, 14 in that order (A057A63C–A057A6C4), but **RF_ENABLE (08) = 0x20 where the EL71 stores 0x00** (A057A590–A057A594: bit 5, none of the bsp's VRF enables); for types 2–5 the same as the EL71 (06 = 0D, 08 = 00, 09 = FF, 0A = 06, 0B = 12, 0C = 07, 14 = 3A, 4 and 5: 14 = BA and 15–19 = 00 written in one transfer, writes 06, 0B, 0C, 14, A057A6C8–A057A76C); type 0xF no write. The EL71's hardware-ID 0x2D case (pmic.md fact 26) is absent. So LIGHT_CONTROL off/on 01/05, 3A/3E, BA/BE; RF_VOLTAGE 00/08 and 12/1A; SUPPLY_CONTROL_1 B7 for types 0 and 1: `boards/e71.toml`'s blocks for types 0–5 are the E71's own. `PASIC_SetVoltage` (E71 A04F47D0, 194 of 200 halfwords), `PASIC_SwitchMux` (A04F5B98, 173 of 180) and the LIGHT_CONTROL mask (A04F5060, 107 of 112) are the EL71's too; `sli_init` differs (A051A868, 48 of 144) and was not read: FW89 has no SLI. FW89 writes the 0x20 at start, as the stock; the radio's start then writes 01 and 03 whole (pmic.md fact 28). Which identification a physical E71 answers is not known. | e71 | raw bytes of E71v45 against `/es89/EL71`: `tools/re/locate.py`, `tools/re/dis.sh` A057A558–A057A7AC | verified (fullflash bytes); RF_ENABLE bit 5: meaning unknown |

## Not established

- The shared ELKA bus timings, the card detect's polarity and the battery thresholds are the EL71's;
  none was checked on an E71. That the stock temperature table matches the supported hash doesn't
  show how a battery is calibrated.
- Which PMIC identification a physical E71 answers. The emulator's 0xAA selects the unknown-type
  defaults (fact 11).
- Whether the stock gates Bluetooth on the strap HW_DET_BLUETOOTH (fact 9).
