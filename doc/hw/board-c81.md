# C81 board

What FW89 needs to know about the BenQ-Siemens C81, from the stock firmware, emulator traces and the
service schematic. No physical C81 has run FW89: what only a phone can show is listed under "Not
proven on a C81".

## Summary

The C81 is an S75 with the EL71 family's boot and connector:

- **As on the S75:** the W2182 between the CPU, the panel and the camera, the three panels and their
  strap, the radio (HD155153NP) with every value FW89 sends it, the battery's curve and cut-offs,
  charging, the lights, the card slot, the DSP startup stream, the vibrator, the Bluetooth
  controller.
- **As on the EL71 and S68:** the bootcore (BC85), the kept regions, the ELKA file system, the
  position of the stock's header, the accessory codes of the nano connector, and USB, which needs
  none of the S75's extra steps.
- **Its own:** hardware ID 412, the audio script, a keypad without a camera and a play/pause key,
  and flash of two chips with 128 KiB erase blocks that the stock uses in 256 KiB blocks.

FW89's flash map is the S68's, unchanged (`boards/c81.toml`), so one set of install files serves the
S75, S68 and C81.

## Sources

- Stock firmware v51 (12 dumps), v37, v33 and v00 (one dump each), and the C81F's v40; model record
  "C81" at 0x8FC70. Never copied into the repo. Addresses are v51's unless a version is named.
- Function comparison: every function of v51 against S75v52, S68v52 and M81v51, instructions and
  literals, with only code and data addresses masked. 96.5 % of the C81's functions are the S75's,
  byte for byte.
- Emulator traces of the stock firmware on `--device siemens-c81`, compared line by line with the
  same session of S75v52 on `siemens-s75` and S68v52 on `siemens-s68`: T-IO `--trace-io
  EBU,GPIO,PMIC,SCU` (60 s, to the idle screen); T-RF `--trace RF,TPU,DSP` (170 s, on the
  emulator's cell).
- The readers in `tools/re/`: `stock_hwid.py`, `stock_bootsvc.py`, `stock_light.py`, `stock_camera.py`.
- The board data ("the bsp" below): `third_party/hwdb/board/siemens-c81.toml`, which extends
  `include/siemens-sg2-x75.toml` with the mixins `accessory-nano` and `x75-w218x`.
- Service schematic "C81 Diagram Set" (39 pages; reference only). Source `p11` means PDF page 11.

Confidence levels as in [README.md](README.md); *schematic* as in [board-el71.md](board-el71.md).
"Same function" below means byte for byte the same code and constants as in the named stock.

## Facts

### Flash, boot and file system

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **Flash:** two 32 MiB Intel chips on CS0 (0089:880D) and CS2 (0089:881C), as on the S75, with 128 KiB erase blocks. The stock's file system and kept regions use blocks of **256 KiB**, two erase blocks each. The schematic's entry reads "512MB-128MB" (megabits: 64 MiB flash, 16 MiB SDRAM). Whether some C81s have a single 64 MiB chip isn't known. | c81 | bsp `x75` include; p10; fact 4 | verified (emulator) |
| 2 | **Bootcore** "BC85" v0300 at the EL71's offsets (name at 0xC70, version at 0x1200). Kept regions BCORE A0000000 (256 KiB), EELITE A0040000 (256 KiB), EEFULL A3F40000 (512 KiB). The stock's header is at A008FE00, and the bootcore finds its key block in EELITE, as on the S68. | c81 | dumps v00, v33, v37, v51; `stock_bootsvc.py --check` | verified (dumps) |
| 3 | **EXIT** A3FC0000 (256 KiB), the stream in A halves ([exit-crashlog.md](exit-crashlog.md)): in all 14 dumps with a record, bytes 16–31 of every 32 are erased. Its block header is the S68's. | c81 | dumps | verified (dumps) |
| 4 | **Stock volumes,** all in the ELKA layout: FFS_2 A2000000 (32 blocks, 0x2000 ids, 4096-byte pieces, `/config`), FFS_0 A2800000 (71 blocks, 0xC400 ids, 2048, `/data`), FFS_1 A3A00000 (20 blocks, 0x3000 ids, 2048, `/cache`). The id counts are the EL71's. The same in v00, v33, v37, v51, the C81F's v40 and M81v51. | c81 | drive tables at A0419694 (v51), A0419918 (v37), A04195A4 (v33), A0417CD0 (v00) | verified (dumps) |
| 5 | **Hardware ID 412** (the stock's value 0x2C): HW_DET_MOB_TYPE3 and TYPE4 high. v00 and v51 refuse to start on any other. | c81 | `stock_hwid.py --check`; bsp `[gpio.inputs]` | verified (emulator) |
| 6 | **EBU:** the stock's first 170 EBU writes are the S75's, in order and value ([ebu-sdram.md](ebu-sdram.md)). | c81 | T-IO | from stock code (trace) |
| 7 | **Restart record** ([watchdog.md](watchdog.md) fact 31): v51 chooses between SRAM 0x80000 and 0x81000 by the chip revision, as EL71v45 does; v00 knows 0x80000 only. FW89 clears both and, from a RAM boot, writes the EL71's. | c81 | v51 A022F950, bootcore A000A5A4; v00 A022EA48 | from stock code |
| 37 | **Spansion flash:** the stock knows the S75's 16 chips, the S29WS256N (0001:227E:2230) among them (table A1393A00), and its flash library is the S75's word for word but for fact 36 (108 KB from A1390A00). On two such dies v51 starts to its idle screen, with the S75's first 240 EBU writes. It protects all 524 sectors by their DYB, as the S75's does ([nor-flash.md](nor-flash.md) fact 34), then unprotects 260: A0040000–A007FFFF, A2000000–A39BFFFF, A3A00000–A3EFFFFF and A3F40000–A3FFFFFF. The gaps between its volumes stay protected; FW89 unprotects them once its own disk has them ([storage.md](../storage.md#a-chip-that-starts-protected)). No dump tells whether a C81 was sold with such a chip. | c81 | `stock_flash.py`; code comparison with S75v52; `--trace 'FLASH*'` and `--trace-io EBU` on `siemens-c81+spansion-dyb` | verified (emulator) |
| 36 | **Restart:** the stock sets BUSCON0 = 80520600 and BUSAP0 = FFFFFFFF, and the same for CS2 when there is a second die, as the EL71 and S68. The S75's stock, with the same dies, writes BUSAP 88F21000. v51 A139366C, S75v52 A13A80D4, S68v52 A107CD78. v00 has the same routine. | c81, s75, s68 | the restart routine of each | from stock code |

### Pins, clocks and sleep

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 8 | **GPIOs:** every pin gets the S75's writes in the S75's order, except the connector's lines (GPIO 11, 13, 14, 15), which follow the nano connector's codes (fact 21), and the rest state of GPIO 66 and 69. | c81 | T-IO | from stock code (trace) |
| 9 | **Clocks and SCU:** all values the S75's. | c81 | T-IO | from stock code (trace) |
| 10 | **Sleep:** the SCCU's wake-up register gets **0x11700**, the S75's, with the external wake-up line ([clocks.md](clocks.md) fact 34); the S68 has 0x10700. | c81 | literal of the SCCU start function | from stock code |

### PMIC, lights, battery and charging

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 11 | **PMIC start:** 03=0A 04=40 09=FF 0B=12 06=0D 07=09 08=00 0C=07 0D=00 0E=10 12=00 13=00 14=3A 40=39 …, the S75's and S68's image; 07=09 once more after it, as on the S68. | c81 | T-IO | from stock code (trace) |
| 12 | **Keys:** the S75's matrix and codes with SEND [0,6], BROWSER [1,6] and MUSIC [2,6], and one volume rocker: VOLUME_UP [2,10], VOLUME_DOWN [1,10]. There is no camera key and no play/pause key. END is the PMIC's, as on the S75. | c81 | bsp; the stock's key table; p20, p28 | from stock code, schematic |
| 13 | **Vibrator:** the PASIC curves and the ringtone rhythms are the S75's and S68's in v00, v37 and v51; v33 has the same curves. | c81 | [vibra.md](vibra.md)'s tables, by hash | from stock code |
| 14 | **Backlight:** the S75's sequence, 12=40 0C=07 14=3E 0C=05 13=40. VBOOST is switched by the PMIC's LED2 output. The key lights follow the display. | c81 | `stock_light.py`; T-IO | from stock code (trace) |
| 15 | **No flash LED:** the driver and its LED are drawn but not fitted. The W2182's GPIO3, which would switch it, is held as on the S75. The stock has no torch. | c81 | p27; v51 | schematic, from stock code |
| 16 | **Battery curve:** the idle descriptor the stock picks is the S75's, point for point ([battery.md](battery.md) facts 16–19). | c81 | RAM of the running stock (pointer at A8D83784) | verified (emulated) |
| 17 | **Cut-offs and drops in transmit bursts:** the parameter block A0423EAC (0x5C bytes) equals the S75's. | c81 | v51 A0423EAC, S75v52 A0418620 | from stock code |
| 18 | **Battery voltage:** ADC M_1 behind the S75's 330k/220k divider. | c81 | p11; bsp `[analog]` | schematic |
| 19 | **Charging:** the battery rows, supply records and level table are the S75's in v00, v33, v37, v51 and the C81F's v40. The charge control functions are the S68's and M81's, which write CHARGE_CONTROL once per change ([charging.md](charging.md) fact 66), as the S75's do. | c81 | function and table comparison | from stock code |

### Card, connector, USB and Bluetooth

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 20 | **Card slot** as on the S75: MMC_CD is low with a card, powered or not. | c81 | same function as S75v52; bsp `SD_SLOT` | from stock code |
| 21 | **Accessories:** the nano connector's codes, the EL71's and S68's ([accessory.md](accessory.md)). All accessory functions are S68v52's. | c81 | function comparison; bsp mixin `accessory-nano` | from stock code |
| 22 | **USB driver:** all functions are S68v52's: the UART's pins aren't parked and DCD isn't driven, which only the S75 needs. | c81 | function comparison | from stock code |
| 23 | **USB clock:** phase 4 stays at 96 MHz and CLK48M is halved. The function is the same in the C81, S75 and S68. | c81, s75, s68 | v51 A0234040, S75v52 A0234D5C, S68v52 A01FF8B8 | from stock code |
| 24 | **Bluetooth:** a BRF6150 on the S75's pins with the S75's start-up ([bluetooth-stock.md](bluetooth-stock.md)). | c81 | p26; function comparison; T-IO | from stock code |

### Radio

Every value FW89 sends the transceiver or the transmitter was compared with the S75's stock on the
same emulated cell. The S68's column shows that the comparison does tell phones apart.

| What | C81 (v51 and v00) | S75v52 | S68v52 |
|---|---|---|---|
| Transceiver | HD155153NP | HD155153NP | HD155165BP |
| Start telegrams, registers 1, 5, 6, 7 | the S75's | 0; 8; 026060 001151 00F252 0E0004; 0 | its own |
| Register 6, slots 5–7 | EELITE block 27, the phone's own | EELITE block 27, the phone's own | its own |
| 851 channel telegrams (register 1), receive and transmit, all bands | all the S75's | — | differ |
| Start gain (register 2), gain set | 0x8F, the S75's | 0x8F | its own |
| Register 3 | 3F81, 3 bytes | 3F81, 3 bytes | differs |
| TPU functions (burst timing, ramp, transmit window) | same functions as S75v52, constants included | — | differ |
| Layer 1 constants around the transmit templates | 147 KB the same but for addresses (A0D19608; S75 A0CF129C) | — | differ |
| PM_RF2_EN (GPIO 50) | switched per receive window | the same | held high (board-s68.md) |
| Calibration blocks | same ids, versions and sizes | — | no block 27 |

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 25 | The transceiver's start and channel telegrams are the S75's, value for value (table above). | c81 | T-RF, v51 and v00 | from stock code (trace) |
| 26 | Gain control: the S75's start gain and gain set; the AGC and AFC functions are the S75's. | c81 | T-RF; function comparison | from stock code (trace) |
| 27 | Transmit timing, ramps and power control are the S75's functions with the S75's constants. | c81 | function comparison; T-RF | from stock code |
| 28 | **Calibration:** EELITE 27 (version 1, 28 bytes), 52 (0, 290), 55 (16, 56), 56 (16, 648), 58 (16, 720), 65 (6, 24), 66, 67 (1, 500), 71, 76, 285 (16, 88), 306; EEFULL 5005 (1, 68), 5093 (0, 76), 5121 (0, 56), 5122 (0, 6), 5437 (1, 200), 5438 (1, 128), 5439 (1, 92). The S75's set, in every C81 dump and version. The contents are the phone's own and are read, never assumed. | c81 | dumps | verified (dumps) |
| 38 | **The AFC learning** and its save are the S75's: 2,816 bytes of model and learning code around A0B917F4 (S75v52 A0B6D0A8) are the same but for addresses, and A0B91A2A saves block 5439 +0x34, 16 bytes, through the same function (A0B06766). In all 12 raw dumps 5439 is version 1 of 92 bytes with the S75's model constants, and +0x34 holds 2 to 8 samples. | c81 | code comparison; `tools/eeprom.py` on the dumps | from stock code; verified (dumps) |
| 29 | PM_RF2_EN switches the receiver's second supply as on the S75. | c81 | T-IO | from stock code (trace) |

FW89 against the running stock (v51), each registering on the emulated cell: the start telegrams, the
bursts' registers 1, 3 and 4 with their times and the ramps are the same on GSM 900 channel 30 and
DCS 1800 channel 512, at three temperatures of the board (`gsm_rf_test.py`, `tx_power_test.py`).

### Audio, display, camera and SIM

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 30 | **DSP startup stream** for mask ROM 0801: v51 and v37 have S75v40's, v33 has S75v35's, v00 S75v31's, byte for byte ([dsp-boot.md](dsp-boot.md)). | c81 | SHA-256 | verified (dumps) |
| 31 | **Audio script:** the C81's own (version words and addresses in [firmware-versions.md](firmware-versions.md)). For every route FW89 asks for, v33, v37 and v51 write the S75's PMIC values, except register 43 = 22 (S75: 21) on a stereo headset's calls and tones; the DSP's coefficients are the C81's. v00 also differs in calls. No register gets a value the S75's script never writes to it. Loudspeaker steps are the S75's. | c81 | `tools/audio_scripts.py`, both scripts run over the same routes | verified (host tool) |
| 32 | The microphone is on the PMIC's MIC1A/MIC1B, the headset's on MICP1/MICN1, as on the S75. | c81 | p8, p11, p16 | schematic |
| 33 | **Panels:** SSD1286, LR38826A or PCF8882 behind the W2182, chosen by the S75's strap; the set-up functions and tables are the S75's ([s75-s68-panels.md](s75-s68-panels.md)). The panel functions take the PCB numbers 0x20 (S75) and 0x2C (C81) together. The stock's table also names the L2F50333T, which the service documentation lists; as in the S75's stock it belongs to PCB 0x2E, not to the C81's. | c81 | v51 A02B1808; function comparison; T-IO | from stock code |
| 34 | **Camera:** OV9650 or AU70 behind the W2182. The bridge's functions and both sensors' register tables are the S75's ([s75-camera.md](s75-camera.md)) in every version. | c81 | `stock_camera.py`'s hashes on v00, v33, v37, v51, C81F v40 | verified (dumps) |
| 35 | **SIM:** the S75's functions. | c81 | function comparison | from stock code |

## FW89's writes against the stock's

A start to idle, keys and a dialled digit, FW89 and v51 on the emulated C81, FW89 and v52 on the
emulated S75, with every write to PMIC, GPIO, SCU, CGU, SCCU and EBU traced:

- FW89 writes the same values to the same registers on the C81 and the S75.
- Of FW89's values that a phone's own stock didn't write in that run, three are the C81's alone:
  CGU_CON3 = 0x202, a clock state the S75's stock goes through, and 0x8100 on GPIO 66 and 69, where the
  stock writes 0x8300. Both pins are inputs, so the data bit has no effect.

## Not proven on a C81

No C81 has run FW89. These come from another phone or from the stock's code alone:

| What | Value FW89 uses | From |
|---|---|---|
| Flash of one 64 MiB chip | the EL71's burst timing | the S75's rule for a chip its stock doesn't know |
| Spansion flash | the S75's timing and its handling of protected sectors | fact 37; no C81 with such a chip is known |
| When the AFC learning takes a sample | the stock's conditions, as on the S75 | fact 38; the emulator models no AFC |
| Phone volume of a first call | step 3 | the EL71 and S68 (the S75: 4) |
| OBEX packet size | 0x200B | the EL71; the S75's is 0x2010 |
| The W2182 and the panel behind it | the S75's sequence | facts 33–34; seen only on the emulator's W2182 |
| Transmitting on air | the S75's values, the phone's own calibration | facts 25–29 |
| Charging current and end | the S75's rows | fact 19 |
| Restart record after a RAM boot | the EL71's address | fact 7 |
