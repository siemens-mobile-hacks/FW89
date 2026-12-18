# S68 board (stock firmware, emulator traces and the service schematic)

## Summary

What FW89 needs to know to run on the BenQ-Siemens S68, the third phone ([../decisions.md](../decisions.md)
D2, D69). The S68 is an ELKA phone like the EL71: the same bootcore, kept regions,
EBU sequence (but for its burst timing), PMIC and direct DIF panel path. What sets it apart:

- **The flash is two 32 MiB dies,** CS0 at 0xA0000000 and CS2 at 0xA2000000, on the owner's S68
  (fact 82, hardware), not the EL71's one 64 MiB chip the bsp models (emu gap); their IDs come
  from RAM boot's ID probe (fact 83).

- **The panel** is an Epson L2F50333T at 132x176, the S75's size, with a command set of its own
  (MIPI-like: CASET, PASET, RAMWR, MADCTL, COLMOD) and the stock firmware's own set-up tables
  (facts 5–11).
- **No memory card slot.** Since bsp 5f31191 the S68 has no `SD_SLOT`
  ([../emu-gaps/2026-12-06-s68-sd-slot.md](../emu-gaps/2026-12-06-s68-sd-slot.md), fixed); FW89's
  board overlay has no `[card]` and never probes a card (facts 19, 60).
- **Its software is the S75's generation on ELKA hardware:** the DSP startup stream is byte for
  byte the S75's (fact 18) and its FFS drive table has the S75's id counts, while the FFS volumes
  are in the ELKA layout (fact 3).

Facts 1–18, 71 and 73–77 come from the stock S68v52 firmware: its bytes, and traces of it in
pmb887x-emu (`--device siemens-s68`); facts 19 and 72 are FW89's answers; facts 78–81 come from
the owner's S68 (v31) and its first RAM boot. Facts 20–70 come from the
service schematic, checked by a separate reading of its sheets.

From the schematic, beyond the stock facts:
- **No keys at [1,6] and [2,6]** (OPERATOR, TASK, CUSTOMER not fitted, fact 23), so the S68 has no
  music key; the side keys are two rockers (facts 25–26, 71).
- **Many ELKA-include names are unconnected on the S68:** `LIGHT_PWM3`, `LED_FL_EN`,
  `LED_FL_TRIG`, `I2C_2_DAT`/`I2C_2_CLK`, `MMC_VCC_EN`, `MMC_CD` (facts 59–60).
- **The backlight boost** has the EL71's gate (EXTBOOST_EN and not both VSIM1CTRL and
  `LED_FL_OFF`); with no LED flash, `LED_FL_OFF` only gates the boost (facts 52–54).
- **The radio** is the HD155165BP, with its own init telegrams, TX_OFFSET ranges and gain use
  (facts 73–77); FW89's hal/rf takes the stock S68's values.
- The PMIC is the "Plus" D1094ED, with its SSC port wired as on the S75 (facts 27, 35);
  DIF_VD carries the panel's tearing-effect output (fact 43).

## Sources

- Stock firmware: `/workspace/es89/S68v52.bin` (SHA-256 e4294886…5a514, model record "S68" at
  0x8FC70) and `S68v52_en.bin` (the same firmware with another language pack; every address
  below is the same in both). Never copied into the repo.
- Emulator traces of the stock firmware, 2026-12-10, pmb887x-emu `--device siemens-s68`, with
  `tools/emu/emu.py start … --flash /workspace/es89/S68v52.bin --trace-time` and:
  T-IO `--trace-io DIF,PMIC,GPIO` (25 s, to the idle screen); T-LCD `--trace-log LCD0` (6 s);
  T-DMA `--trace-io DMAC,SCU` (4 s); T-RF `--trace RF,DSP` (30 s, facts 73–77); T-EBU `--trace-io EBU` (2 s); T-FLASH `--trace-log 'FLASH*'`
  (2 s); RAM-20 a `pmemsave` of the 16 MiB SDRAM at 20 s (the idle screen).
- The owner's own S68 fullflash (S68v31, langpack 7; given 2026-12-10, never committed or named
  here) and the owner's first RAM boot on the phone, 2026-12-10 (main 0d08520, facts 78–81).
- `tools/fw89img/fw89img inspect` (the stock partition table through `@sie-js/fw`), the sieffs
  image tool `build/tools/mksieffs` (`info`, `ls`, on a copy) and a scan for DSP stream record
  chains as the former `dsp_stream_search()` did it.
- The bsp: `third_party/bsp/lib/data/board/siemens-s68.toml`, which extends
  `include/siemens-sg2-elka.toml`.
- Service schematic `/workspace/reference/schematic/S68_schem/TD_Repair_S68 Diagram Set_R1.0.pdf`
  and the service manuals in `/workspace/pmb887x-emu/new-doc/siemens_service_docs/S68 (Polaris)/`
  (facts 20–70; reference only, never copied into the repo), read with `pdftotext -layout` and
  200 dpi renders of the sheet regions. Source `p6/sheet10` means PDF page 6, sheet 10 of the main
  board ("Polaris B2+ Board", pages 1–26); pages 27–32 are the keypad board. Ball names are the
  SGOLD2's (D1000, PMB8876), GPIO numbers the bsp's; "ToO" is the theory-of-operation manual
  `TD_Repair_L3_Theory of Operation_S68_R1.0.pdf`.

Confidence levels as in [README.md](README.md); *schematic* as in [board-el71.md](board-el71.md).

## Facts

### Flash, boot and file system

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | One 64 MiB flash with 256 KiB blocks on CS0, the bsp's ELKA `FLASH0` (CFI 0x0020/0x8819, ST M58PR512LE); bootcore "BC85" v0300 at the EL71's offsets (name at 0xC70, version at 0x1200); kept regions BCORE A0000000 (256 KiB), EELITE A0040000 (256 KiB), EEFULL A3F40000 (512 KiB), as on the EL71. The stock firmware's slot entry is A0090000 (the pointer at 0x38), with `CJKT` at 0x3C. | s68 | `fw89img inspect`; bsp `siemens-sg2-elka.toml` `[peripheral.FLASH0]` | verified (emulator) |
| 2 | **EBU:** the stock S68 writes the EL71's EBU sequence (doc/hw/boot-handover.assets/ebu-writes-el71.txt, 150 writes, same order and values) except two values of the burst set-up: BUSAP0 = **0x8D221222** (EL71 0x8CE11222) and BFCON = **0x00004D43** (EL71 0x00004D03: adds EBSE0). The flash's read configuration register is programmed with **0x2803** (EL71 0x5003). | s68 | T-EBU (1073 EBU writes, the first 150 compared); T-FLASH (`program read configuration register: 2803` at 0.1204 s) | verified (emulator) |
| 3 | **Stock partitions:** FFS_2 A1C00000 (5.75 MiB, 23 blocks), FFS_0 A21C0000 (26.75 MiB, 107 blocks = the bootcore descriptor's 0x6B), FFS_1 A3C80000 (2.5 MiB, 10 blocks), EXIT A3FC0000. All three volumes are in the **ELKA** layout (sieffs reads them with `ELKA`, not with `SGOLD2`): FFS_0 12,094 records (2048-byte pieces), FFS_1 475 (2048), FFS_2 2,132 (4096). The FFS drive table at A03D3530 gives the **S75's** id counts: FFS_0 0xFFFA, FFS_1 0xC00, FFS_2 0x1800 (EL71 0xC400, 0x3000, 0x2000). | s68 | `fw89img inspect`; `mksieffs … ELKA FFS_n … info` and `ls` on a copy; drive table entries (drive letter, name, ACount 1, ASize, piece size) read at A03D3530 (EL71v45 A0823614, S75v40 A040E408) | verified (host tool) |
| 4 | **Hardware ID 404:** the bsp straps only HW_DET_MOB_TYPE3 high (`# HWID 404`); FW89's bare first light reads `hwid=404` in the emulator and the stock firmware runs on those straps. | s68 | bsp `siemens-s68.toml` `[gpio.inputs]`; `test/emu/bare_hello.py --board s68` | verified (emulator) |

### Display: L2F50333T on the DIF

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 5 | **DIF set-up** as on the EL71 ([display.md](display.md) facts 1–4): pins at 0.835 s (PCs A018DF1C–A018DF34; CD, CS1, WR, RD ALT0 with DATA high, D0–D7 ALT0, D1–D7 with pull-down), CLC RMC 1, TXFIFO_CFG **0x00010203** (TXBS 8 words, as the EL71), PERREG parallel, CSREG 1x8BIT, PBCCON 0, set-up timing LCDTIM1 0x00030500, LCDTIM2 0x04020501 (PC A0282720, 0.9009 s). | s68 | T-IO | from stock code (trace) |
| 6 | **Bus timing for panel access:** LCDTIM1 **0x00010600**, LCDTIM2 **0x05010602** (EL71 0x400/0x02000400, S75 0x1000/0x08010900), written before every command batch and frame (PC A0282C94). Commands: CSREG 0x13 (CS1 \| CD \| 1x8BIT) for the command byte, 0x12 for each parameter byte, RUNCTRL toggled around each change. | s68 | T-IO (0.9037 s, 0.9163 s, every frame) | from stock code (trace) |
| 7 | **Panel reset:** DIF_RESET1 (GPIO 27) manual output low at 0.9037 s (PC A030C8DC), released at 0.9147 s (11 ms; PC A01D1E34); the first command follows 1.6 ms later. | s68 | T-IO, T-LCD | from stock code (trace) |
| 8 | **Initialisation**, all at 0.9163 s (PCs A030C9E4 onwards, the parameter tables written from A030CA78–A030CB38): DISCTL 0xB0 with 15 parameter bytes; the gray-scale tables 0xB1, 0xB2 (60 bytes each, non-zero), 0xBA and 0xBF (60 zero bytes each); RGBSET 0x2D with 128 bytes (32 red levels 0x00, 0x02 … 0x3C, 0x3F; 64 green 0x00–0x3F; 32 blue as red); MADCTL 0x36 = **0x09**; GAMSET 0x26 = 0x01; IFMOD 0xC2 = 0x00; COLMOD 0x3A = **0x05** (16-bit RGB565); CASET 0x2A = 0, 0x83 (columns 0–131); PASET 0x2B = 0, 0xAF (rows 0–175); then **SLPOUT 0x11**. The exact parameter bytes are in the trace (T-LCD) and are sent unchanged by FW89's driver. | s68 | T-LCD; T-IO | from stock code (trace) |
| 9 | **Contrast:** VOLCNT 0xBE = 0x9D three times, 23 ms apart (0.961, 0.984, 1.007 s), after SLPOUT. | s68 | T-LCD | from stock code (trace) |
| 10 | **Frames:** every update sends COLMOD 0x05, CASET, PASET (the window, inclusive, high byte first), RAMWR 0x2C, then the pixels. **DISPON 0x29** comes only after several frames, at 5.91 s, between two updates. No panel read (RDDID and the like) appears in the trace. | s68 | T-LCD (frames at 1.077, 3.227, 5.421 … s) | from stock code (trace) |
| 11 | **Pixel DMA** as on the EL71 ([display.md](display.md) facts 9–11): CSREG 0x72 with the byte-swapping bit map; DMA channel 1 CONTROL **0x9F491000** (SB 4, DB 8), CONFIG 0xE900 then 0xE901, destination DIF_TXD (PCs A01FA45C–A01FA49C, A018D6D0–A018DB34); TPS_CTRL packets of **0xFFF** words, 0xFFF, 0xD62 for a full frame (11,616 words, the S75's sizes), smaller ones (0xCDE, 0x39C, 0xA08) for partial updates. | s68 | T-IO; T-DMA | from stock code (trace) |
| 12 | In the emulator's model (`qemu/hw/lcd/l2f50333t`), MADCTL bit 0 turns the picture by 180 degrees and bit 3 selects BGR; with the stock's 0x09 and the board's rotation 180 the stock idle screen shows upright. | s68 | pmb887x-emu `l2f50333t.c` (`l2f50333t_update_state`); stock screenshot at 25 s | verified (emulator) |

### Lights

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 13 | **Rest state of the ELKA LED pins:** GPIO 17 (`LIGHT_PWM3` in the bsp) and GPIO 112 (`LED_FL_TRIG`) manual output low at 0.135 s (PC A018DE24); GPIO 63 (`LED_FL_EN`) is never written in 25 s; GPIO 43 (`LED_FL_OFF`, T_OUT0) becomes ALT0 (timer output) at 1.100 s (PC A018DF34). FW89 sets 17 and 112 low and 43 low in `hal_light_init()` and leaves 63 alone. | s68 | T-IO | from stock code (trace) |
| 14 | **Backlight PMIC values** in the first 25 s: LIGHT_ENABLE 0x07 and 0x05, LIGHT_CONTROL 0x3A and 0x3E, LIGHT_PWM1 and LIGHT_PWM2 0x00, 0x28, 0x40: the EL71's values. | s68 | T-IO (PMIC) | from stock code (trace) |

### PMIC and audio

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 15 | **PMIC writes of the stock boot** (25 s, to the idle screen; D1094XX at 0x31): IRQ masks 0x0A/0x40; SUPPLY_ENABLE_1 0x0D then 0x1D; SUPPLY_ENABLE_2 0x09; SUPPLY_MODE 0x06; RF_ENABLE 0x00/0x01/0x03; RF_VOLTAGE 0x12/0x1A; POWER 0x10; CHARGE_CONTROL 0x00/0x08; the audio block cleared, then the switch-on melody: SAMPLE_RATE 0x60, I2S_RX_CONTROL 0x72, DAC_CONTROL 0x72, MONO_CONTROL 0x02 (I2S to the loudspeaker, as the EL71), AMPLIFIER_GAIN_4_5 0x92 then 0xB9; MONO_CONTROL 0x04 (RINGIN) with GAIN_0 0x1C and 0x24; SWITCH_MUX_4 0x03; OUTPORT_CONTROL 0x02. The whole-session S68 column (backlight fade, playback with every loudspeaker step, switch-off) is in [pmic-stock-writes.md](pmic-stock-writes.md) (trace S-S68): loudspeaker steps 2–16 are AMPLIFIER_GAIN_4_5 0xA0 down to 0x84 in steps of 2 (FW89's `platform/pmic/route.c` S68 table), SAMPLE_RATE 0x70 and 0x80 for 44.1 and 48 kHz WAVs written into a copy's FFS (stereo too, DAC_CONTROL stays 0x72: the loudspeaker path is mono), headset values only from two boot tones before the emulator's sleep stall, POWER 0x14 at switch-off as the EL71. | s68 | T-IO (PMIC); S-S68 | from stock code (trace) |

### Battery

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 16 | The stock S68 holds the same battery curve descriptors as the EL71 and S75 ([battery.md](battery.md) facts 15–16; flash A03FCD88 onwards) and, in the emulator, picks idle descriptor A03FCF54 and loaded A03FCF2C (pointers at RAM A8D03784 and A8D03788, the S75's addresses). Idle: 3205→1000, 3407→988, 3509→976, 3632→951, 3672→939, 3684→927, 3703→866, 3730→817, 3767→707, 3786→598, 3810→500, 3861→402, 3967→207, 4015→146, 4064→122, 4150→0 (RAM A8E85738). Loaded: the S75's 3129→1000 … 4028→0 (17 points). | s68 | RAM-20; flash descriptors (count and RAM pointer at +0x24/+0x28) | verified (emulated) |
| 17 | **Cut-off defaults** from the battery parameter block A03E05CC (pointer at RAM A8D0379C): idle **3485 mV** (+0x36), loaded 3345 mV (+0x38); limits idle 3245–4050 (+0x2A/+0x2C), loaded 3180–3640 (+0x2E/+0x30). Adapted in the emulator: 3529 and 3388 mV (RAM A8D03798). | s68 | RAM-20; flash A03E05CC | verified (emulated) |

### DSP

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 18 | The 0801 DSP startup stream is at **0xA0DBD9C4** in S68v52 and S68v52_en: 36 records, 14,752 bytes, BRANCH P:0020, SHA-256 c7e5cd6a…49977b, **byte for byte the S75's** ([dsp-boot.md](dsp-boot.md)). The scan of the fw area finds no other chain. Which command values the stock S68 player sends (the EL71's or the S75's personality) is not traced yet; FW89 uses the S75's with it. | s68 | scan of 0xA0080000 + 15 MiB for PLOAD P:0000 chains (as the former `dsp_stream_search()`), the same scan finding the EL71's at 0xA0C83C18 | verified (host scan) |

### Memory card

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 19 | Before bsp 5f31191 the emulator gave the S68 a card slot (`sd-slot` with detect on MMC_CD) because the bsp's ELKA include defined one ([../emu-gaps/2026-12-06-s68-sd-slot.md](../emu-gaps/2026-12-06-s68-sd-slot.md), fixed); since then the board has none. FW89's S68 overlay has no `[card]`: `FW89_BOARD_HAS_CARD` 0, no `CONFIG_FW89_HAVE_CARD`, `sd_init()` returns `-ENODEV`, no `/dev/mmcsd0`, and storaged reports `no card`. | s68 | `boards/s68.toml`; `tools/boardgen/overlay.py` | verified (emulator) |

### Keypad, END and side keys (schematic)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 20 | The matrix uses KP_IN0–KP_IN4 (balls D2, D1, D5, F5, E3), KP_OUT0–KP_OUT3 (D3, F4, C2, C1) and KP_IN5 (E2) as the extra column `KP_IN5_OUT6`. KP_IN6 (E1) is `BT_WAKEUP_GSM`, which goes nowhere else (fact 57). | s68 | p6/sheet10 | schematic |
| 21 | The keypad board connects through X2705 (14-pin board-to-board, the S75's part "14-POL. X75"): 1 VCC_LIGHT (= VBOOST through R2705 0R on the main board), 2 GND, 3 KP_OUT2, 4 KP_OUT1, 5 KP_OUT0, 6–10 KP_IN0–KP_IN4, 11 KB_ON_OFF, 12 LIGHT_KP, 13 KP_OUT3, 14 KP_IN5_OUT6. Each line has a 470P EMC capacitor on the main board. The keypad board's XG2901 has the same order. | s68 | p18/sheet27; p30 | schematic |
| 22 | Switch positions on the keypad board, as [out, in] = [KP_INn, KP_OUTn] (in6 = KP_IN5_OUT6): digits KP_OUT0 × KP_IN1–4 = 1, 4, 7, * (SG2905, SG2910, SG2915, SG2919); KP_OUT1 × KP_IN1–4 = 2, 5, 8, 0 (SG2906, SG2911, SG2916, SG2920); KP_OUT2 × KP_IN1–4 = 3, 6, 9, # (SG2907, SG2912, SG2917, SG2921). Column KP_OUT3: KP_IN0 NAV_UP (SG2903), KP_IN1 NAV_RIGHT (SG2908), KP_IN2 NAV_CENTER (SG2913), KP_IN3 NAV_LEFT (SG2918), KP_IN4 NAV_DOWN (SG2922). Column KP_IN5_OUT6: KP_IN0 SEND (SG2900), KP_IN3 SOFT_LEFT (SG2901), KP_IN4 SOFT_RIGHT (SG2902). All agree with the ELKA include's positions. | s68 | p30 (keypad board) | schematic |
| 23 | **No switch is drawn at [1,6] or [2,6].** The sheet's key-variant table marks 0–9, *, #, SEND, END, both soft keys, the five NAVI keys and SIDE1/SIDE2, SIDE3/SIDE4 with X and leaves OPERATOR, TASK and CUSTOMER blank: on this board those three keys are not fitted. The ToO agrees: the keypad is 0–9, *, #, two soft keys, a 5-way key, SEND and END, plus four side keys on the main board. So the bsp's MUSIC [1,6] and PLAY_PAUSE [2,6] can never be pressed on an S68. | s68 | p30; ToO §12.1 p34 | schematic |
| 24 | END (SG2930 on the keypad board) connects `KB_ON_OFF` to GND; it is not in the matrix. KB_ON_OFF (X2705 pin 11) goes to the PMIC's ON_OFF (ball M10, pad DB_TP1301) with R1303 330K to **VDD_RTC** (the EL71 pulls it to BATT+); the PMIC's ON_OFF_OUT (M11, SW_TP1322) drives `KP_IN0`. The ToO says the same: the key idles at the RTC voltage, pulling it to 0 V starts the phone, and while on it reads as a normal key. | s68 | p30; p9/sheet13; ToO §12.1 | schematic |
| 25 | Side keys are two 3-contact rockers on the main board, common to GND: "LEFT" SG2702 UP → R2706 0R → KP_IN3, DOWN → R2707 0R → KP_IN4; "RIGHT" SG2701 UP → R2708 100R → KP_IN2, DOWN → R2709 100R → KP_IN1 (120P C2720/C2721 to GND on the right one). Same wiring as the S75. | s68 | p18/sheet27 | schematic |
| 26 | So in the bsp's [n,10] convention: [1,10] = right rocker down, [2,10] = right rocker up, [3,10] = left rocker up, [4,10] = left rocker down. The bsp's VOLUME_DOWN [1,10] and VOLUME_UP [2,10] are the right rocker, CAMERA [3,10] and PTT [4,10] the left. Positions agree; the schematic doesn't say which rocker is volume. The stock key codes do (fact 71): the right rocker is volume, the left sends the S75's camera and play/pause codes. | s68 | as above; bsp `siemens-s68.toml`; fact 71 | schematic; names from stock code |

### PMIC (schematic)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 27 | D1300 is drawn as "MOZART+/TWIGO4+" (contents: "MOZART / TWIGO"); the ToO parts list names it D1094ED "MOZART+ TWIGO4+". The bsp's `d1094xx` fits. No address pin is drawn, so 0x31 can't be checked. | s68 | p9/sheet13; ToO p5 | schematic |
| 28 | Control bus as on the EL71: TWI_CLK (P14) = I2C_CLK, TWI_DATA (P13) = I2C_DAT (SGOLD2 I2C_SCL C3 / I2C_SDA E4, R1025/R1024 3K3 to 2.65V); TWI_INT (N13) → PM_INT (SGOLD2 T13, SW_TP1012); TWI_INT_CTRL (L12) to GND. | s68 | p9/sheet13; p6/sheet10 | schematic |
| 29 | Reset and power: RESET_N (K3) → R1399 4K7 → PM_RESET_N (TP1334, SGOLD2 RESET U14); RESET2_N (J3) → FLASH_RESET (R1320 22K to 1.8V_MEM2); POWER_ON (M8) → PM_POWER_ON (SW_TP1303), which also drives RF3EN (C4, the VDD_BT regulator); ON_OFF2 (P10) = PM_RTC_INT (SGOLD2 RTC_OUT V12). | s68 | p9/sheet13; p6/sheet10 | schematic |
| 30 | SLEEP1_N (L3) = VCXOEN_UC (SGOLD2 VCXO_EN K19), SLEEP2_N (M2) = BT_VCXOEN (from the BRF6150's clock request); RF2EN (B3) = PM_RF2_EN (T_OUT7); OUTPORT (N14) → BT_RESET (BRF6150 NSHUT_DOWN); VSIM1CTRL (G3) → the boost gate (fact 53); VSIM2CTRL (F3) only on SW_TP1344. | s68 | p9/sheet13; p20/sheet51 | schematic |
| 31 | Regulators: VREG1 → 2.9V; VREG3 → 2.65V; VREGMEM1/2 → 1.8V_MEM1/2; VREGUSB → VDD_USB; USBHS1 → USB_MODE; VIBRA → VDD_VIBRA; VSIMREGA → VDD_SIM; VLPREG → VDD_RTC; VAUDREGA → VAUDREGA; VRF1/2/3 → VDD_RF1/VDD_RF2/VDD_BT; VAFC → VDD_AFC; the step-down (VBUCK_LX, L1301 10U) gives VBUCK, which feeds 1.5V_UC and 1.5V_DSP through R1332/R1333 0R. The ToO says the S68 runs the core rails straight from the step-down, with VREG2A/B off, which is why it uses the "Plus" PMIC (step-down at 1.5 V from start-up). | s68 | p9/sheet13; ToO §10.1.1 | schematic |
| 32 | The PMIC's own step-up (BOOST_OUT H12, VBOOST_FB G12, IBOOST_SENSE_P F12) is not connected; notes on the sheet ("Mozart ED: XG1392 open / Mozart BOOST PLUS: XG1392 closed", "XG1390/XG1391") describe a variant with the PMIC's boost, but those jumpers aren't drawn and the "non switchable VBOOST" box holds only TP1355. VBOOST comes from the external LM2733 (fact 53). | s68 | p9/sheet13 | schematic (variant notes: inference) |
| 33 | Watchdog: `PM_WADOG` (DSPOUT1, ball F2, GPIO 62) → **R1308 0R** → WDOG (P8, TP1302). A second stub `PM_WADOG2` joins the PMIC side of R1308 and goes nowhere else on the main sheets (net index p2 lists it on p9 and the placement page only). | s68 | p9/sheet13; p6/sheet10 | schematic |
| 34 | Charger as on the EL71: IO connector POWER → SI5933DC V1305-1/-2 → R1344 0R15 → BATT+; SENSE_IN1/2 (M5/M6), VDD_CHARGE (P6); CHARGE_CNTRL (N5), CHARGE_SOURCE (P5) drive the FETs. The SGOLD2's only charger pin is PM_CHARGE_UC (T_OUT1, B16, GPIO 44) → CHARGE_UC (M9, SW_TP1305). TBATT (D12) is tied to 2.65V through XG1398. | s68 | p9/sheet13 | schematic |
| 35 | **The PMIC's SSC port is wired**, as on the S75: SSC_CLK (M12) = PM_SSC_SCLK (SGOLD2 SSC1_SCLK H15, SW_TP1090), SSC_DATA_IN (P11) = PM_SSC_MTSR (SSC1_MTSR K18, SW_TP1089), SSC_DATA_OUT (P12) = PM_SSC_MRST (SSC1_MRST J17, SW_TP1088), SSC_CS (N11) = `PM_SSC_CS` (T_OUT6, D15, GPIO 49, SW_TP1087). | s68 | p9/sheet13; p6/sheet10 | schematic |

### Battery and analog inputs (schematic)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 36 | Battery voltage: BATT+ → R1022 330K → `VBAT` → R1023 220K → GND, into M_1 (W17): 0.4 × BATT+. Matches the bsp `M_1` divider. | s68 | p6/sheet10 | schematic |
| 37 | M_0 (U17) = `TVCXO`, R1018 15K to GND (TP1013), the VCXO temperature sensor (hit points: "Temperature sensor X-tal"; R4055 22K NTC on sheet71). M_7 (W15) = `AKKU_TYP`. M_9 (V17) = `BREF`, R1021 15K to GND (TP1014). M_10 (W18) has R1039 100K to GND, labelled "HW_DET". M_2 (W16) and M_8 (V16) are tied to GND. IREF (M16) R1014 22K 1% to GND. | s68 | p6/sheet10; p5/sheet4; p21/sheet71 | schematic |
| 38 | Battery connector X1400 ("BC-X85-POLARIS", parts list "BATTERY 3-POL X85"): 1 GND, 2 AKKU_TYP, 3 BATT+; the symbol's fourth pin is unconnected. Only spark gaps SP1400/SP1401 and EMC capacitors; **no BAV99T clamp** on AKKU_TYP (the EL71 and S75 have one). No temperature contact. | s68 | p10/sheet14; ToO §13.2 | schematic |

### LCD (schematic)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 39 | Interface: 8-bit parallel on the SGOLD2's DIF, straight to the display connector: DIF_D0–D7 (A6, C7, B6, D8, E7, A5, D7, C6) → DISP_D0–D7, DIF_CS1 (A4) → DISP_CS1, DIF_CD (B5) → DISP_CD, DIF_WR (A3) → DISP_WR, DIF_RD (C5) → DISP_RD, DIF_RESET1 (D6) → DISP_RESET1, DIF_VD (B3) → DISP_VD. | s68 | p6/sheet10 | schematic |
| 40 | DIF_HD (B4), DIF_CS2 (E6) and DIF_RESET2 (C4) are unconnected. (The hit-point sheet has a loose "DIF_RESET2" text next to XG452, a 2.9V test point; it is not a net.) | s68 | p6/sheet10; p5/sheet4 | schematic |
| 41 | Display connector X2201 (20 pins, "BOARD TO BOARD 20-POL"): 1 DISP_D4, 2 DISP_D3, 3 DISP_D2, 4 DISP_D1, 5 DISP_D0, 6 GND, 7 VBOOST (LED anode), 8 LIGHT_DISP (LED cathode), 9 GND, 10 and 11 2.9V, 12 DISP_RESET1, 13 DISP_RD, 14 DISP_VD, 15 DISP_WR, 16 DISP_CD, 17 DISP_CS1, 18 DISP_D7, 19 DISP_D6, 20 DISP_D5. WR, CD and CS1 have 100R series resistors R2200/R2201/R2202; pin 15 has C2206 18P to GND. | s68 | p16/sheet22 | schematic |
| 42 | The ToO's pin table gives the panel-side names: 12 XRES (reset, active low), 13 XRD, 14 "TD (VE)", 15 XWR, 16 A0 (CD), 17 XCS, 10 VDD. It calls pin 11 GND, while the schematic ties 11 to 2.9V with 10 (the ToO also misprints pin 20 as D4). | s68 | ToO §13.6 p40; p16/sheet22 | schematic |
| 43 | DISP_VD is the panel's **tearing-effect output** ("synch pin to avoid tearing effect"), into the SGOLD2's DIF_VD (GPIO 100). The bsp's LCD0 doesn't use it. | s68 | ToO §13.6; p6/sheet10 | schematic (direction: from the ToO) |
| 44 | The logic supply is 2.9V only (no 2.65V; the ToO: "supplied only with 2.9 V VDD"). The panel: "APUS" module, 132x176, 262k colours (18-bit), TFD active matrix, controller chip-on-glass, read-back supported; backlight 4 white LEDs in series, about 18 V at up to 15 mA. **No controller part number** is printed anywhere (the bsp says L2F50333T; TFD is Epson's technology, which fits, inference). | s68 | p16/sheet22; ToO §8 p23 | schematic (controller: inference) |

### Audio (schematic)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 45 | Digital audio goes **straight from the SGOLD2 to the PMIC**, with crossed net names: SGOLD2 I2S2_CLK0 (J18) → net `I2S2_CLK1_RX` → PMIC RXCLO (E2); I2S2_TX (H18) → net `I2S2_RX` → RXDAO (D3); I2S2_WA0 (J19) → net `I2S2_WA1_RX` → RXWAO (C3). Back: PMIC TXCLO (C1) → net `I2S2_CLK0_TX` → I2S2_CLK1 (H17); TXDAO (C2) → net `I2S2_TX` → I2S2_RX (H19); TXWAO (B1) → net `I2S2_WA0_TX` → I2S2_WA1 (H16). Electrically the EL71's wiring (playback SGOLD2 TX → PMIC RXDAO); the net names are from the PMIC's point of view. Each PMIC pin has an SW_TP (1336–1338, 1312/1341/1313). | s68 | p6/sheet10; p9/sheet13 | schematic |
| 46 | "TWO SPEAKER SOLUTION" (sheet17): loudspeaker = PMIC MONO1_OUT (A6) / MONO2_OUT (A7), bridged, → R1701/R1702 0R → pads XG1702/XG1703; earpiece ("RECEIVER") = the SGOLD2's own driver: EP_P1-1/EP_P1-2 joined = `REC_OUT1_SGOLD2`, EP_N1-1/EP_N1-2 = `REC_OUT2_SGOLD2`, → R1751/R1752 0R → pads XG1750. Matches the bsp (LOUDSPEAKER on PMIC:MONO, RECEIVER on DSP:AFE_EP). MONO1/2_LP_OUT loop back to MONO1/2_IN through C1381/C1382 100N. | s68 | p13/sheet17; p6/sheet10; p9/sheet13 | schematic |
| 47 | Line path into the PMIC: SGOLD2 EP_PA1-1/-2 → C1073 100N → `VAFL` → R1336 0R → LINEB (C11); EP_PA2 → C1072 100N → `VAFR` → R1335 0R → LINEA (B10). EPREF-1 only on SW_TP1043. Matches the bsp's `LINE = DSP:AFE_EPPA`. RINGIN (N9) = PM_RINGIN (RF_STR1, GPIO 57); SHAPER_IN (P9) ← PM_SIN26M through 47P. | s68 | p6/sheet10; p9/sheet13 | schematic |
| 48 | Microphones go into the SGOLD2, not the PMIC: handset mic (pads XG1901, sheet19) MIC1A/MIC1B → 33N → MICP1/MICN1; headset MICEA/MICEB → 33N → MICP2/MICN2. Bias: SGOLD2 VMICP → R1930 470R → `MICBIAS_F` (C1931 2U2), then R1926/R1927 2K2 to the handset mic and R1524/R1525 2K2 to MICEB/MICEA. VMICN = GND_MIC. The PMIC's MIC1A/B, MICEA/B and MICBIAS are only on test pads. | s68 | p14/sheet19; p6/sheet10; p11/sheet15; p9/sheet13 | schematic |
| 49 | Headset on the IO connector: PMIC STEREO1_OUT (A1) → L1503 1500R → pin 10, PHANTOM_BUF_OUT (A3) → L1591 → pin 11, STEREO2_OUT (A4) → L1504 → pin 12; MICEA pin 9; MICEB = GND_MIC (pin 8) through R1508 5K6. No headset-detect pin; accessories are told apart by the serial lines (AC_*), as the bsp models it. The ToO calls 10 AUDIO_R, 11 AUDIO_REF, 12 AUDIO_L. | s68 | p11/sheet15; ToO §13.5 | schematic (detection: inference) |

### Lights, vibra (schematic)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 50 | Display backlight: PMIC LIGHT_PWM1 (H14) → R2310 4K7 → BC846S V2302 current sink → `LIGHT_DISP` (TP2302), R2311 39R (I ≈ 0.6 V / 39 Ω ≈ 15 mA, the ToO's figure). | s68 | p17/sheet23; p9/sheet13; ToO §10.1.7 | schematic |
| 51 | Keypad light: PMIC LIGHT_PWM2 (G13) → R2856 4K7 → V2801 (BC847BS/BC846S, R2858 10K base pull-down, R2859 68R emitter) → `LIGHT_KP` (X2705 pin 12). The keypad board has eight white LEDs V11–V18 in two strings of four (V11/V16/V13/V18 with R11 330R, V15/V12/V17/V14 with R12 330R) from VCC_LIGHT. The ToO describes an older stage (a FET, LEDs on the battery directly); the schematic has VCC_LIGHT on VBOOST through R2705 0R, which four LEDs in series need. | s68 | p19/sheet28; p30; p18/sheet27; ToO §10.1.7, §11 | schematic (ToO conflict resolved for the schematic: inference) |
| 52 | VBOOST is the output of the LM2733 N1330 from BATT_DCDC (L1302 10U, BAT760 V1303, C1355/C1363 2U2). Feedback R1341 619K / R1340 39K: about 1.23 V × 16.9 ≈ 21 V (the ToO says 19.5 V). VBOOST feeds only the display LEDs (X2201 pin 7) and the keypad LEDs (X2705 pin 1); net index lists it on p9, p16, p18 only. | s68 | p9/sheet13; p2 index; ToO §10.1.6 | schematic (voltage: inference) |
| 53 | Boost gate, the same as the EL71's: N1330 SHDN = D1302 NC7SZ08 (AND) of `EXTBOOST_EN` and the output of D1301 NC7SP00 (NAND) of VSIM1CTRL (PMIC G3) and `LED_FL_OFF` (T_OUT0, B17, GPIO 43). EXTBOOST_EN is the PMIC's LED2 (J2, SW_TP1314) with R1398 100K to GND; LED1 (M7) only on SW_TP1310. | s68 | p9/sheet13; p6/sheet10 | schematic |
| 54 | So the backlights need EXTBOOST_EN high (PMIC LED2) and not both VSIM1CTRL and LED_FL_OFF high. On the S68 `LED_FL_OFF` has no other load (net index: p6, p9 only), so FW89 can simply keep it low. | s68 | p9/sheet13; p2 index | inference |
| 55 | Vibra: PMIC VIBRA → `VDD_VIBRA` → spring pads XG2100 (2 pads; the motor is in the lower case), C2100 27P, RB548W V2100 clamping to GND and BATT+. On/off and strength are PMIC registers only. | s68 | p15/sheet21; ToO §7.6 | schematic |
| 56 | No LED flash, no slider/status LED: nets LED_FL_EN, LED_FL_TRIG, LIGHT_PWM3 don't exist in the schematic (fact 59). | s68 | p2 index; p4 contents | schematic |

### Bluetooth, RF, other interfaces (schematic)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 57 | Bluetooth: TI BRF6150 (D5100, sheet51 "BLUETOOTH Solution 2"): HCI_RX ← `BT_TX` (SGOLD2 IRDA_TX A2, GPIO 110), HCI_TX → `BT_RX` (USART1_RXD F17), HCI_RTS → BT_CTS (USART1_CTS F15), HCI_CTS ← BT_RTS (USART1_RTS E19); AUD_* = BT_PCM_* on I2S1_CLK0/RX/TX/WA0; NSHUT_DOWN = BT_RESET (PMIC OUTPORT); SLOW_CLK_IN = CLK32 (DSPIN0); IO0 clock request → BT_VCXOEN; supply VDD_BT (PMIC VRF3). The BRF6150's IO pins are unconnected: `BT_WAKEUP_GSM` (KP_IN6) reaches no BT pin; "KP_IN6" appears on the BT sheet only as loose text. | s68 | p20/sheet51; p6/sheet10; p5/sheet4 | schematic |
| 58 | No camera (all CIF_* balls, CLKOUT2 and CIF_PD unconnected), no IrDA (IRDA_RX B2 only on SW_TP1046, no IrDA sheet), no USIF use (A7, B7, D9 unconnected). | s68 | p6/sheet10; p4 | schematic |
| 59 | Unconnected or test-pad-only SGOLD2 pins the ELKA include names: USART1_TXD (G18) unconnected; DSPIN1 (G5) only SW_TP1098; I2S1_CLK1 (G16) only SW_TP1094; T_OUT9 (C14) unconnected; T_OUT11 (C13) only SW_TP1085; T_OUT12 (D17) only SW_TP1084; CLKOUT0 (H1) unconnected; FCDP_RB (G2) only SW_TP1045. | s68 | p6/sheet10 | schematic |
| 60 | No memory card: MMCI_CMD/DAT0–3/CLK (E12, C12, D12, B12, A12, C11) unconnected, no MMC sheet, no card LDO; CLKOUT0 (the EL71's MMC_VCC_EN) and FCDP_RB (MMC_CD) as in fact 59. This confirms [s68-sd-slot](../emu-gaps/2026-12-06-s68-sd-slot.md). | s68 | p6/sheet10; p4 | schematic |
| 61 | RF: transceiver HD155165BP-LF (D4003, sheet71 "BRIGHT 6E"; bsp `hd155165bp` agrees), front-end module HWXQ521 (D4002; LAM variant HWXQ522), PA module PF08143B (N4001). `RF_TXONPA` (T_OUT4, B14, GPIO 47) → R4007 1K5 → the PA's VTXB (TX enable), TP4000; `RF_RAMP1` (PAOUT1) → VRAMP; `RF_BAND_SW` (T_OUT8) → VBAND; `RF_FE_CTR_GSM`/`_DCS` (T_OUT2/3) → the FEM's switch inputs; `RF_ANT_DET` (T_OUT5, C18) is the switched coax socket's detect (R4090 22K / R4091 220K from VDD_RF1, sheet72). RF_STR0/RF_DATA/RF_CLK = RF_STR/RF_DAT/RF_CLK. | s68 | p21/sheet71; p22/sheet72; p6/sheet10; ToO p5 | schematic |
| 62 | SIM: X1605 ("SIM CARD READER R65"), CC_IO/CC_CLK/CC_RST (L18, J16, M19) through IP4044CX8 Z1601, VDD_SIM from the PMIC. | s68 | p12/sheet16; p6/sheet10 | schematic |

### Serial port, test points, JTAG, hardware ID (schematic)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 63 | IO connector X1504 ("Nano_IO_LUMBERG", 12 contacts + shield 13), pin for pin the EL71's: 1 RTS, 2 CTS, 3 TX, 4 RX, 5 GND, 6 DCD, 7 POWER (trace fuse, C1504 100N, R1512 100K to GND), 8 GND_MIC, 9 MICEA, 10 STEREO1_OUT, 11 PHANTOM_BUF_OUT, 12 STEREO2_OUT. | s68 | p11/sheet15; ToO §13.5 | schematic |
| 64 | Z1501 (EMIF05MUX02-LF): RTS → AC_RTS (SW_TP1504), CTS → AC_CTS (SW_TP1503), TX ← AC_TX (SW_TP1502), RX → AC_RX (SW_TP1500), DCD → AC_DCD (SW_TP1501); EN (B10) = `SERIAL_EN` (T_OUT10, A16, GPIO 53; no test pad), VCC 2.65V, VBAT BATT+_F. AC_RX/AC_TX are USART0_RXD (G1) / TXD (G4); USART0_RTS (H4) is AC_CTS and USART0_CTS (G3) is AC_RTS (crossed, as in the bsp); AC_DCD is DSPOUT0 (F1). The EN level is not drawn, as on the EL71. | s68 | p11/sheet15; p6/sheet10 | schematic |
| 65 | USB shares the RTS/CTS contacts: USB_D+ (U11) through XG1531 and USB_MODE through R1530 1K5 on RTS, USB_D- (V11) through XG1532 on CTS. | s68 | p11/sheet15 | schematic |
| 66 | Unlike the EL71, the S68 IO sheet has **no connector-side "Bootpunkte" pads** (TP1550–1554); only the phone-side SW_TP1500–1504 on the AC_* lines. The EBU address/data lines have SW_TP1200–1284 with the note "SW-TESTPUNKTE must be available without opening the mobile case!". | s68 | p11/sheet15; p8/sheet12 | schematic |
| 67 | JTAG: TDI (D19) DB_TP1016, TDO (E17) DB_TP1017, TMS (F16) DB_TP1018, TCK (E16) DB_TP1019, TRST (C19) DB_TP1020, RTCK (D18) DB_TP1021; TRIG_IN/MON1/MON2 on SW_TP1024–1026; ETM sync/clock and TRACEPKT2/4–7 on SW_TP1022–1034. The debug-connector sheet is "EMPTY". | s68 | p6/sheet10; p4 | schematic |
| 68 | Hardware ID straps: HW_DET_MOB_TYPE1 (PIPESTAT0, T9) R1045 100K to GND; TYPE2 (PIPESTAT1, U9) R1010 100K to GND; **TYPE3 (PIPESTAT2, W8) R1053 100K to 2.65V**; TYPE4 (TRACEPKT0, R9) to GND through XG1012; HW_DET_BLUETOOTH (TRACEPKT1, W9) R1055 and HW_DET_BAND_SEL (TRACEPKT3, V9) R1052 100K to GND. So ID = 400 + 4 = **404**, as the bsp's `siemens-s68.toml` and `boards/s68.toml` say. | s68 | p6/sheet10 | schematic |

### Flash and SDRAM (schematic)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 69 | One multi-chip package D1250, labelled "512MB/1x128M" (512 Mbit flash, one 128 Mbit SDRAM = 64 MiB + 16 MiB); no part number printed, none in the ToO's parts list. F1_CE (G3) = CS0_FLASH, F2_CE (G2) = CS2_FLASH, **F3_CE (H3) unconnected**, D1_CS (F2) = CS1_SDRAM, D2_CS (E3) unconnected; EBU_CS3 (P3) is unconnected on the SGOLD2 (no CS3_MEMORY net). F_CLK = BFCLKO via R1251 22R, WAIT, ADV; F_RST = FLASH_RESET; F_DPD to GND through R1280 0R; **F1_WP/F2_WP tied straight to 1.8V_MEM2_F** (the EL71 has R1252 100K; here R1252 100K pulls WAIT up); F_VPP is a separate net with test point. The ToO: flash 512 Mbit, 16-bit bus. Consistent with the bsp's ST M58PR512 (0x0020/0x8819) on CS0; whether a die answers on CS2 can't be told from the drawing; on the owner's S68 one does, and CS0's die is 32 MiB (fact 82). | s68 | p8/sheet12; p6/sheet10; ToO §7.4; fact 82 | schematic; CS2 die verified (hardware) |
| 70 | Flash/SDRAM supplies: FVCC/DVCC/VCCQ from 1.8V_MEM2_F (1.8V_MEM2 through XG1252), SVCC from 1.8V_MEM1; EBU pads (VDDP_EBU) on 1.8V_MEM1. | s68 | p8/sheet12; p7/sheet11 | schematic |

### Cross-check with the bsp's S68 board data

Every pin the bsp names for the S68 (`siemens-s68.toml` + `include/siemens-sg2-elka.toml`), and
SGOLD2 pins the schematic names that the bsp doesn't, against p6/sheet10 unless noted.

| GPIO | bsp name | SGOLD2 pin (ball) | Schematic net | Result |
|---|---|---|---|---|
| 0–4, 7–10 | KP_IN0–4, KP_OUT0–3 | KP_* | same | agrees |
| 24 | KP_IN5_OUT6 | KP_IN5 (E2) | KP_IN5_OUT6 | agrees |
| 25 | (none) | KP_IN6 (E1) | BT_WAKEUP_GSM (to no other part) | missing in the bsp; harmless (fact 57) |
| 11–15 | AC_RX, AC_TX, AC_CTS, AC_RTS, AC_DCD | USART0_RXD, TXD, RTS, CTS, DSPOUT0 | same | agrees |
| 35 | BT_RX | USART1_RXD (F17) | BT_RX | agrees |
| 36 | LIGHT_PWM3 | USART1_TXD (G18) | **unconnected** | **differs** (fact 59) |
| 18, 19 | BT_RTS, BT_CTS | USART1_RTS, CTS | same | agrees |
| 20–22 | (none) | SSC1_SCLK, MTSR, MRST | PM_SSC_SCLK, PM_SSC_MTSR, PM_SSC_MRST | **missing** in the bsp (fact 35) |
| 23–27, 30, 91–98 | LCD0 on DIF (CS1, CD, WR, RD, RESET1, D0–7) | DIF_* | DISP_* | agrees (fact 39) |
| 28, 29 | I2C (pull-ups) | I2C_SCL, I2C_SDA | I2C_CLK, I2C_DAT, 3K3 pull-ups | agrees |
| 31–34, 102, 103 | PMIC `I2S_RX = DSP:I2S2_TX`, `I2S_TX = DSP:I2S2_RX` | I2S2_CLK0, RX, TX, WA0, CLK1, WA1 | direct to the PMIC, crossed net names | agrees (fact 45) |
| 35–38 | BT_PCM_CLK, OUT, IN, SYNC | I2S1_CLK0, RX, TX, WA0 | same | agrees |
| 39–41, 104–106 | SD_SLOT (`MCI:CARD`) | MMCI_* | unconnected | **differs**: no slot (fact 60) |
| 62 | LED_FL_OFF | T_OUT0 (B17) | LED_FL_OFF | agrees; gates only the boost (fact 54) |
| 63 | PM_CHARGE_UC | T_OUT1 | same | agrees |
| 45, 46 | RF_FE_CTR_GSM, RF_FE_CTR_DCS | T_OUT2, T_OUT3 | same | agrees |
| 66 | (none) | T_OUT4 (B14) | RF_TXONPA | missing in the bsp (fact 61) |
| 67 | RF_ANT_DET | T_OUT5 (C18) | same | agrees |
| 68 | (none) | T_OUT6 (D15) | **PM_SSC_CS** | **missing** in the bsp (fact 35) |
| 50, 51 | PM_RF2_EN, RF_BAND_SW | T_OUT7, T_OUT8 | same | agrees |
| 71 | I2C_2_DAT | T_OUT9 (C14) | **unconnected** | **differs** (fact 59) |
| 72 | SERIAL_EN | T_OUT10 (A16) | SERIAL_EN | agrees (fact 64) |
| 73 | I2C_2_CLK | T_OUT11 (C13) | **SW_TP1085 only** | **differs** (fact 59) |
| 74 | (none) | T_OUT12 (D17) | SW_TP1084 only | – |
| 56, 59 | (none) | RF_STR0, RF_CLK | RF_STR, RF_CLK | – (RF, bsp `TPU:RFSSC0`) |
| 76 | PM_RINGIN | RF_STR1 (A17) | PM_RINGIN | agrees |
| 77 | MMC_VCC_EN | CLKOUT0 (H1) | **unconnected** | **differs** (fact 60) |
| 80 | CLK32 | DSPIN0 (F3) | CLK32 (SW_TP1095) | agrees |
| 81 | PM_WADOG | DSPOUT1 (F2) | PM_WADOG | agrees (R1308 0R, fact 33) |
| 82 | LED_FL_EN | DSPIN1 (G5) | **SW_TP1098 only** | **differs** (fact 59) |
| 66–70, 72 | HW_DET_MOB_TYPE3..1, TYPE4, BLUETOOTH, BAND_SEL | PIPESTAT2..0, TRACEPKT0, 1, 3 | same; only TYPE3 pulled up | agrees; ID 404 (fact 68) |
| 96 | MMC_CD | FCDP_RB (G2) | **SW_TP1045 only** | **differs** (fact 60) |
| 78–90, 113 | (none) | CIF_*, CLKOUT2, CIF_PD | unconnected | – (no camera) |
| 96, 99, 101 | (none) | DIF_CS2, DIF_HD, DIF_RESET2 | unconnected | agrees (nothing named) |
| 119 | (none; LCD0 has no VD) | DIF_VD (B3) | DISP_VD = panel tearing-effect output | missing in the bsp (fact 43) |
| 107–109 | (none) | USIF_* | unconnected | – |
| 129 | BT_TX | IRDA_TX (A2) | BT_TX | agrees |
| 130 | (none) | IRDA_RX (B2) | SW_TP1046 only | – (no IrDA) |
| 131 | LED_FL_TRIG | I2S1_CLK1 (G16) | **SW_TP1094 only** | **differs** (fact 59) |

Other board data:
- **Keys:** every position in the ELKA include exists on the keypad board (fact 22). The S68 file
  had MUSIC [1,6] and PLAY_PAUSE [2,6], which have **no switch** (fact 23); bsp ed6d39f removed
  them ([../emu-gaps/2026-12-10-s68-keypad-unfitted-keys.md](../emu-gaps/2026-12-10-s68-keypad-unfitted-keys.md), fixed).
  The side keys [1..4,10] agree in position (facts 25–26) and in stock code (fact 71).
- **END:** `PMIC ON_OFF_OUT = KP_IN0` and `END_KEY → PMIC:ON_OFF` agree (fact 24).
- **ADC:** `M_1` 330k/220k agrees (fact 36); M_0 (TVCXO), M_7 (AKKU_TYP) and M_9 (BREF 15K) agree
  in kind (fact 37). M_10's 100K "HW_DET" resistor isn't modelled.
- **LCD0:** `l2f50333t` on DIF with CS1/CD/WR/RD/RESET1 agrees in wiring (fact 39); the controller
  name isn't printed (fact 44); `rotation = 180` can't be checked.
- **PMIC:** `d1094xx` agrees with the parts list (fact 27); address 0x31 and revision 0xED can't be
  checked. The SSC link (fact 35) isn't modelled.
- **Audio:** LOUDSPEAKER on PMIC:MONO, RECEIVER on DSP:AFE_EP, LINE on DSP:AFE_EPPA all agree
  (facts 46–47).
- **RF:** `hd155165bp` agrees (fact 61).
- **Flash/SDRAM:** FLASH0 on CS0, SDRAM 16 MiB on CS1 agree (fact 69); CS2_FLASH is routed.
- **SD_SLOT:** the include gives the S68 a slot it doesn't have (fact 60; known gap).

### Keypad (stock key table and FW89's roles)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 71 | The stock S68 picks its key-code table by hardware ID, as the EL71 and S75 do ([keypad.md](keypad.md) fact 16): in the emulator RAM A8D076F8 points to the table at **A03B8060** (S68v52), entries {inverted bit mask, code}. It has the S75's codes: digits, `*`, `#` and the navigation keys as on both phones; column 6, KP_IN0–4: 0x0B (SEND), 0x11, 0x1D, 0x01, 0x04 (soft keys); the side keys KP_IN0–4 of column 8: 0x0C (END), 0x0E, 0x0D, 0x14, 0x15. So [1,10] sends volume down (0x0E), [2,10] volume up (0x0D), [3,10] the S75's camera code (0x14) and [4,10] the S75's play/pause code (0x15). Codes 0x11 and 0x1D (the S75's OPERATOR and TASK keys) are in the table, but the S68 has no switches there (fact 23). Four more tables of the same format follow it (A03B8158, A03B8250, A03B8348, A03B8440), for other IDs. | s68 | flash A03B8060 (pointer at A0175AC8); RAM-20 A8D076F8 | from stock code (data) |
| 72 | **FW89's roles** (`boards/s68.toml`, D20, D69): by the stock codes, as on the other phones. play/pause = [4,10] (bsp PTT, code 0x15); the app switcher = [3,10] (bsp CAMERA, code 0x14; the S68 has no camera); volume up/down = [2,10]/[1,10]. There is no music key: the `music` role is optional in boardgen and unset on the S68, so `FW89_KEY_ROLE_MUSIC` is `FW89_KEY_NONE`. | s68 | `boards/s68.toml`; generated `board.h` | design |

### Radio: HD155165BP (stock trace)

T-RF: the stock S68v52 in pmb887x-emu, `tools/emu/emu.py start … --trace RF,DSP --trace-time` on a
copy of the fullflash, 30 s; it camps on the emulator's built-in cell (DCS 1800 ARFCN 512; the idle
screen shows network 001 01). Values below are register values as the emulator's decoder prints
them (the telegram is value << 3 | address, [gsm-l1-rf.md](gsm-l1-rf.md) fact 5).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 73 | The S68's transceiver is the HD155165BP (schematic, fact 61), not the EL71's and S75's HD155153NP. The emulator models both with the same telegram format and tuning; they differ in the receive gain: on the HD155165BP model a set FRONT_END bit for the band (bit 0 low bands, bit 1 high bands) **removes** the front-end stage (29 dB in DCS/PCS, 38 dB in the low bands), where on the HD155153NP the bits are the two mixers' low-gain switches. FW89's EL71/S75 start-up gain (R2 0x8F, front end 2) therefore receives about 29 dB too little on the S68 in DCS: its FCCH search failed until fact 76 was applied. | s68 | pmb887x-emu `qemu/hw/gsm/hd15515x/hd15515x.c` (`hd155155npeb_receiver_gain_db`, used for `hd155165bp`); bsp `siemens-s68.toml` `[peripheral.RF]` | verified (emulator) |
| 74 | **RF init telegrams** (80 times in 30 s, each the same, 46 µs apart = 0x64 TPU ticks): R4 = 0x01 (one byte), R5 = 0x000000, R5 = 0x000A01, R6 = 0x000000, 0x1F8989, 0x00221A, 0x000003, R0 = 0x000021 (three bytes each), first at 3.2556 s. The EL71's are R1 = 0, R5 = 0x000008, four R6 values and R7 = 0 ([gsm-l1-rf.md](gsm-l1-rf.md) fact 8). | s68 | T-RF | from stock code (trace) |
| 75 | **TX_OFFSET** in receive telegrams (848 distinct channel telegrams): GSM900 ARFCN 0–5 and E-GSM 975–1023; every DCS 1800 channel (512–885); PCS 1900 552–570, 652–670 and 752–770; clear elsewhere. The stock S68 never tunes GSM850. The one transmit telegram seen (33 times, DCS 512) is R1 = 0x048C06: RECEIVE clear, TX_OFFSET set, the synthesiser at 1792.2 MHz = the uplink 1710.2 MHz + 82 MHz (the EL71 uses + 80 MHz there). | s68 | T-RF | from stock code (trace) |
| 76 | **Gain telegrams:** the front-end bits are always 0. The power scan and the first search on DCS 512 use R2 = 0x16 (PGA 22); camped, the stock's AGC moves between 0x14 and 0x18 on the cell; its neighbour monitors use 0x2D (PGA 45, as on the EL71). FW89's S68 start-up gain is therefore range 2, step 22 (R2 0x16, front end 0 as in FW89's range 2). | s68 | T-RF (5,466 R2 telegrams: 0x2D 4,039, 0x16 983, 0x15 211, 0x18 146, 0x14 64, 0x17 23) | from stock code (trace) |
| 77 | With the uplink burst the stock S68 sends **R3 = 0x00 as one byte** (33 times), where the EL71 sends R3 = 0x3F81 (three bytes). R4 = 0x00 (one byte) ends every receive and transmit window, as on the EL71. | s68 | T-RF | from stock code (trace) |

### The owner's S68: firmware v31 and the first RAM boot

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 78 | **The owner's S68 runs S68 v31**, not v52. The firmware info table at **A0081098** (found as `@sie-js/fw` finds it: the 0x000000FF, 5 × 0xFFFFFFFF pattern at A008FCE8, the table pointer at A008FD04) holds, as (field, string pointer) pairs: database `mch_x75idbi05`, baseline `m75i05#main_1.0_V79.21.2`, release `M_x75plat_MP_main_1.0`, project `M_polaremea_TH`, OFFICIAL, reconfigured 20060330T051312+0200, linked 20060329T174254+0200, **svn 31**, SIEMENS, S68, langpack 7. S68v52's table is at the same address: `mch_x75idbi14`, `m75i14#main_1.0_V79.28.4`, linked 20060322T080835+0200, svn 52, langpack 1. Both have bootcore BC85 `main_1.0_V8` svn 05 (table A001998C) and the partition table of fact 3. | s68 | the owner's fullflash; S68v52; `fw89img inspect` | from stock data |
| 79 | **v31's 0801 DSP stream is at 0xA0DB92FC**: 35 records, 14,066 bytes, PLOAD P:0000–190E and P:1FC0 (6,479 words), DLOAD 447 words (D:61E6 169 words where v52 has 174; the other seven DLOADs as v52), BRANCH P:0020, SHA-256 **bd3e715d…9ce7ef4**. It is the only chain of more than four records in the fw area; v52's stream isn't in v31. An older build of the S75v40/S68v52 stream ([dsp-boot.md](dsp-boot.md) fact 25). | s68 | the owner's fullflash, the bsp's `extract_dsp_firmware.pl` on a copy; a scan as the former `dsp_stream_search()` | from stock data |
| 80 | **First RAM boot (owner, main 0d08520):** FFS_2 at A1C00000 (below 32 MiB) mounted with **1938 records**, exactly the owner's fullflash's count; FFS_0 at A21C0000 and FFS_1 at A3C80000, both above **0xA2000000**, read as no volume ("0 records … READ ONLY (damaged)"). The fullflash itself is sound: the host's `mksieffs … ELKA … info` (on a copy) mounts FFS_0 with 8,597 records, FFS_1 475, FFS_2 1,938; so does FW89 in the emulator's one-chip S68. With a two-die model of the S68 (32 MiB on CS0, 32 MiB on CS2, the emulator reading 0 above the CS0 chip; [../emu-gaps/2026-12-10-s68-flash-second-die.md](../emu-gaps/2026-12-10-s68-flash-second-die.md)), FW89 0d08520's mapping (CS0 only, 64 MiB) prints the owner's three sieffs lines and `midp FAIL -30`. With fact 69 (F2_CE = CS2_FLASH) and the S75 platform's second chip on CS2 ([ebu-sdram.md](ebu-sdram.md) facts 18, 20): the S68's package most likely has **two 32 MiB dies, the second on CS2 at 0xA2000000**. Confirmed by the next RAM boot (fact 82); the IDs come from the ID probe (fact 83). | s68 | the owner's log; the owner's fullflash; emulator runs `s68hw-2die` | inference, confirmed (fact 82) |
| 81 | **FW89's RAM boot finds the second die by reads** (`hal/src/boot/ebu.c` `map_second_die()`, EL71 and S68): with CS0's 64 MiB window it compares 64 samples of 4 words from A0090000 (code in every version) with the same offsets +32 MiB. If the upper half repeats the lower (a 32 MiB die ignores A25) or reads one value other than erased (an undriven bus), CS0 becomes 32 MiB (ADDRSEL0 0xA0000021) and CS2 is mapped at 0xA2000000, 32 MiB, write-protected, with CS0's asynchronous timing; if CS2 then shows no die of its own, the 64 MiB window comes back. The line after the banner says which: `flash: cs0 64 MiB`, `flash: cs0 32 MiB, cs2 32 MiB at 0xa2000000` or `flash: cs0 64 MiB, no die on cs2`, with the first sample's word at +0, at +32 MiB and on CS2. Expected on the owner's S68 if the die repeats: `(e59f00f8 e59f00f8 ffffffff)`. In the emulator: the bsp's S68 with S68v52 `cs0 64 MiB (e59f00f8 50ee26e1 00000000)`; the two-die model with v31 `cs0 32 MiB, cs2 32 MiB at 0xa2000000 (e59f00f8 00000000 ffffffff)` and all three volumes mounted. | s68, el71 | emulator runs; the hardware answer is pending | design; verified (emulator model) |
| 82 | **Hardware result (owner, S68 v31, payload aefed43, `./s68.sh fw89-cs2`):** `flash: cs0 32 MiB, cs2 32 MiB at 0xa2000000 (e59f00f8 e59f00f8 ffffffff)`. CS0's upper 32 MiB repeats the lower at all 64 samples, so **the die on CS0 is 32 MiB** (it ignores A25), and **a second die answers on CS2 at 0xA2000000**: with it mapped, all three FFS volumes mount (`sieffs: 107 blocks … 8611 records`, `10 blocks … 475 records`, `23 blocks … 1938 records`, 0 repaired; FFS_0 has 14 records more than the owner's older fullflash), `fw89_main: midp 329 KiB in /data/java/lib`, and the DSP boots from v31's stream (`dsp: stream found at 0xa0db92fc … booted mask 0x0801 stream 14066 bytes sha256 bd3e715d`, fact 79). This settles fact 69's open point (F2_CE = CS2_FLASH carries a die) and fact 80's inference. The word at CS2+0x90000 is erased (0xFFFFFFFF). The dies' IDs are not known yet (fact 83). | s68 | the owner's log (coordinator, 2026-12-10) | verified (hardware) |
| 83 | **The ID probe** (D38 amended 2026-12-10, [nor-flash.md](nor-flash.md) fact 26) prints the dies' IDs after the banner; the CFI sizes then decide the mapping (`by id`), the reads of fact 81 only without an answer (`by reads`). By fact 82 the owner's S68 should print `flash: cs0 32 MiB, cs2 32 MiB at 0xa2000000 by id (e59f00f8 e59f00f8 ffffffff)` and `flash id: cs0 VVVV:DDDD cfi CCCC 32 MiB, cs2 VVVV:DDDD cfi CCCC 32 MiB`. The stock S68's table (nor-flash.md facts 20, 24) accepts a second 32 MiB chip only after 0089:880D or 0020:880D on CS0 (indices 7, 0xC), so the IDs are most likely 0020:880D (ST, 0x0200) or 0089:880D/881C (Intel, 0x0001) on each. In the emulator: the bsp's one-chip S68 with S68v52 `cs0 64 MiB by id (e59f00f8 50ee26e1 00000000)`, `cs0 0020:8819 cfi 0200 64 MiB, cs2 none`; a two-die model (0089:880D on CS0, 0089:881C on CS2, [../emu-gaps/2026-12-10-s68-flash-second-die.md](../emu-gaps/2026-12-10-s68-flash-second-die.md)) with a copy of the owner's v31 `cs0 32 MiB, cs2 32 MiB at 0xa2000000 by id (e59f00f8 00000000 ffffffff)`, `cs0 0089:880d cfi 0001 32 MiB, cs2 0089:881c cfi 0001 32 MiB`, FFS 8597/475/1938 records, the DSP booted, the flash byte-identical. | s68 | FW89 source; emulator runs | design; verified (emulator model); hardware pending |
| 84 | **What REG1 (2.9V) supplies:** the net index lists 2.9V on sheets 4, 11, 13 and 22 (sheets 12 and 51 appear beside it in the index's column, but neither drawing has a 2.9V label: flash and SDRAM are on 1.8V_MEM1/1.8V_MEM2_F, fact 70; the BRF6150 on 2.65V, VDD_BT and VDD_BT_RF2). Sheet 11: the SGOLD2's **VDDP_SIM (L19) and VDDP_MMC (A13)**, with C1134/C1125; sheet 22: the **display module's only supply**, X2201 pins 10 and 11 (fact 44); sheet 13: the PMIC's VREG1 output (TP1306). Not on 2.9V: the CPU core (1.5V_UC and 1.5V_DSP from the step-down, fact 31), the memories, the other SGOLD2 pad rails (2.65V, 1.8V_MEM1), the backlights (VBOOST from BATT_DCDC, fact 52). The S68 has no card (fact 60), so VDDP_MMC carries no load. FW89 puts the panel to sleep only at switch-off (`power_off()`); screen-off turns the backlight off only. | s68 | p2 net index; p7/sheet11; p8/sheet12; p16/sheet22; p20/sheet51; p25 test points | schematic |

| 85 | **VSIM1CTRL is not the SIM's supply control.** The PMIC's VSIM1CTRL (G3) goes only to test pad SW_TP1343 and to the boost gate's NAND (fact 53); VSIM2CTRL (F3) only to SW_TP1344. The card's supply is VSIMREGA (H1) → XG1305 → VDD_SIM (C1332-1 2U2), switched by SUPPLY_ENABLE_1 bit 4 in the stock ([sim.md](sim.md) facts 14, 18); VSIMREGB (G2) has only C1327 1U0. The SIM lines go straight from the SGOLD2 to the card (p6 → p12), not through the PMIC. Which register drives VSIM1CTRL is not known: the stock's SIM driver writes only 0x06 and 0x0A ([sim.md](sim.md) facts 1, 17). The SIM and the backlight can't fight over it in FW89: FW89 keeps `LED_FL_OFF` low (fact 13), so the NAND's output is high whatever VSIM1CTRL does, and the boost follows EXTBOOST_EN alone. | s68 | p9/sheet13 (rendered crop of the regulator and control pins), p12/sheet16; ToO §10.1.1, §13.4 | schematic; FW89's pin state from fact 13 |

## Charging and Bluetooth in the stock (2026-12-15)

| # | Fact | Source | Confidence |
|---|---|---|---|
| 132 | **Charging:** the S68v52 stock carries the EL71's battery rows (A03E2A0C), supply records (A03BD3AC) and profile (A03BD5A0) unchanged, and its state machine is the EL71's logic; `PASIC_SetChargeCurrent` (A01B57C8) is the S75v47's (216 of 222 halfwords), with the EL71's codes and bits and one whole-value write of CHARGE_CONTROL. Details: [charging.md](charging.md) facts 62-66. FW89 charges on the S68 with that one-write form. | raw bytes of S68v52 against `/es89/EL71` and S75v47 | verified (fullflash bytes) |
| 133 | **Bluetooth's start is not in the stock's trace:** S68v52 in the emulator never starts the controller (12 s `--gsm off`, 25 s on the default cell): PMIC 0x58 = 02 once in `pasic_init`'s burst at 0.267 s, `CLK32K_EN` never set, the BT pins at their start-up table's values. The "02, 06" of [pmic-stock-writes.md](pmic-stock-writes.md) was not seen in these runs. FW89 drives the S68 with the EL71's sequence; unverified ([bluetooth.md](bluetooth.md); [emu gap](../emu-gaps/2026-12-15-s75-s68-no-brf6150.md)). | stock trace | verified (emulated); FW89's sequence: inference |

## Corrections to the earlier survey

[../research/schematics.md](../research/schematics.md) "Later targets", S68 column:
- "DISP_CS1 with 100R series": WR and CD have 100R too (R2200–R2202, fact 41); the logic supply
  is on two pins (10, 11).
- "labels SEND, OPERATOR, TASK, CUSTOMER": OPERATOR, TASK and CUSTOMER are in the variant table
  but **not fitted** and have no switches (fact 23).
- "the same PMIC ('MOZART / TWIGO')": the S68's is the "Plus" part, D1094ED MOZART+/TWIGO4+ (fact
  8). The rest (no card, direct DIF, two speakers, direct I2S2, SSC on T_OUT6, ID 404, HD155165BP,
  KP_IN6 = BT_WAKEUP_GSM, T_OUT4 = RF_TXONPA, no camera) checks out.

## Open questions

- Which DSP personality the stock S68's player follows (fact 18): a trace of the stock player
  (MP3 from FFS_0) would show its DCONF values.
- Whether the real panel needs DISPON before the first frame (fact 10): the stock sends it late;
  FW89 follows the stock order but sends it once its first frame is out.
- Whether the stock firmware reads the panel's tearing-effect line on DIF_VD (fact 43).
- The `SERIAL_EN` level that enables Z1501 (as on the EL71 and S75).
- What drives VSIM1CTRL (fact 85): no load besides the boost gate and a test pad; not the SIM's
  supply. A meter on SW_TP1343 would show whether it ever changes.
- Why the owner's S68 gives no ATR ([sim.md](sim.md) fact 16 and "Diagnostics").

## Installed boot on the Intel pair (2026-12-16)

The owner's flasher reports device 880D and, in order, 255 × 128 KiB,
4 × 32 KiB, 4 × 32 KiB, 255 × 128 KiB. Together with fact 82 this
matches the Intel 880D top-boot and 881C bottom-boot pair. The flasher
line does not give the vendor or second ID. Select by probing both dies.

The owner's S68 serial log from the 2d421490 kit confirms both IDs.
The 240×320 image printed the following probe before rejecting the board.

```text
chip 1b00 rev 10, flash cs0 0089:880d 32M cs2 0089:881c 32M cs3 none, hwid 404, bootcore BC85 0300
```

This confirms the pair inferred from the geometry. The S68 uses the
132×176 image, which includes the Intel pair startup path from 05095e97.
The rejected boot only verifies identification. Cold boot with that
image still needs a separate result.

Ghidra S68v52 A01F8260 (FLASH_DetectChipLayout) probes CS0 at A01F830C,
assigns 32 MiB for type 07 at A01F8368 and probes CS2 at A01F83AC.
It places type 09 after 07 at A2000000 (A01F8470). See the
[shared type table](s75-flash-boot.md), S68v52 first vendor A107D110.
Other paths include single 64 MiB types 0B and 0E. Fact 83's inference
about all possible first types was incomplete. A01F8260 also handles
types 12 and 14. The size alone cannot select burst timing.

With the same 0089:880D + 0089:881C model as fact 83, stock v31 and v52
both select the [S75 Intel profile](ebu-sdram.md) (FLASH*,EBU traces,
pmb887x-emu 9c9b5764b5). BUSAP0 literals at A028E4C4 / A028FE88 are
89221222. BUSAP2 at A028E840 / A0290204 is 48D05211. CS0 receives
20C3, BFCON ends at 4F43, and CS2 stays asynchronous. FW89 a6dabccb
instead sent 2803 to CS0, left a single 64 MiB window and failed the
flash probe in emulation. The emulator cannot establish the exact
hardware failure point. The change only selects the Intel pair on an
exact match. Keep S68 restart timings and RAM boot independent.

### Charger removal during startup

On an S68 running FW89 `2d421490-dirty` (logs supplied 2026-12-16), the last
`powerd-charge.log` entry at uptime 7176 s recorded active pulsed charging,
100% duty and two samples spanning 3951–3953 mV against a 4200 mV target.
There is no orderly shutdown in the captured logs. On the next boot the Dialog
PMIC reported last turn-off `0x01` (VBATT overvoltage). The logs do not cover
the instant of power loss and cannot confirm a voltage spike or establish its cause.

On that boot the platform recorded a charger start at 0 ms and removal at
580 ms. Powerd measured 3789 mV with no charger at 820 ms but selected charge-only
at 850 ms using the latched start reason. Its first charger sample was already
“none”, so there was no later change to trigger shutdown. The emulator regression
in `test/emu/powerd_test.py` injects this state and checks the PMIC power-off write.
It does not simulate the preceding loss of power or validate the charging circuit.
