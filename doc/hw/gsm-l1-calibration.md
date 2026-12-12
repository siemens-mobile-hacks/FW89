# GSM layer 1: calibration, IMEI and SIM

## Summary

A phone's RF calibration lives in its EEPROM (the EELITE and EEFULL partitions of the flash; FW89
keeps them unchanged, [nor-flash.md](nor-flash.md)). The receiver needs four things from it:

- the gain of each PGA step;
- the corrections for each band, front-end range and channel;
- the AGC thresholds;
- the AFC curve.

The transmitter needs power and ramp tables (facts 18–21: the stock's loaders and block layouts
are mapped; FW89's own use of them is G6, hardware only). The IMEI comes from the
bootcore or from encrypted EEPROM blocks, and the flash's OTP holds it too. The SIM is a T=0 smart
card on the SIM module at 0xF1300000, clocked at FPI1 / 4 / RMC.

This file gives layouts only. **No values are recorded, and no value may be committed.**

Trace names are defined in [gsm-l1.md](gsm-l1.md#summary).

## Facts

### Calibration blocks

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | `load_rf_calibration_blocks` (A0B21A7A) reads EELITE blocks 64, 306, 307, 308 (table at A0C88C98) and EEFULL blocks 5006, 5436, 5437, 5439 (table at A0C88CA8). It reads EEFULL blocks under 0x167 bytes into RAM. | el71 | Ghidra A0B21A7A; bytes at A0C88C98 | from stock code |
| 2 | The AGC loaders are `load_agc_calibration` A0A77A04, `load_agc_threshold_calibration` A0A77BB6, `load_agc_band_calibration` A0A781C0 and `load_agc_gain_steps_calibration` A0A78436. The bsp reads the same data from EELITE 55, 56, 58 and 285 (facts 3–5), each with version 16 and format word 1. | el71 | Ghidra names; bsp `unit/dsp/hle/gsm-l1/board/siemens-x85.c:24-41,226-245` | from stock code |
| 3 | **EELITE 55** (AGC, bsp layout): u16 format (1), 12 bytes, u16 range count (3), 8 bytes, then for each of 4 bands (GSM900, DCS1800, PCS1900, GSM850): s16 offset per range × 3 and an s16 band offset. **EELITE 58** (gain steps): u16 format, 10 bytes, 11 rows × 64 s8, u32 table size. Row 4 is the nominal row: gain of step s = 16·s + row[s] (in dB × 8). | el71, s75 | bsp `siemens-x85.c:50-61,75-80,417-433` | from stock code |
| 4 | **EELITE 56** (channel corrections), 648 bytes: 4 bands × 156 bytes. Each band: 24 bytes, then 3 range records. A record is u16 point count (2–12), u16, 12 × u16 ARFCN, 12 × s16 correction. The points run from the band's first channel to its last, in channel order (GSM900 starts at 975). Between points the correction is interpolated linearly, rounded down. | el71, s75 | bsp `siemens-x85.c:63-73,279-415` | from stock code |
| 5 | **EELITE 285** (thresholds): u16 format, 8 bytes, u16 monitor offset (≥ 800; offset − 800 is the monitor reference), u16 range count, u16, then for each band ranges 0 and 2 as (s16, s16) enter/leave pairs, then 40 bytes. | el71, s75 | bsp `siemens-x85.c:82-96,435-464` | from stock code |
| 6 | **EELITE 306** (AFC, version 1): u16 format (1), 16 bytes, u16 point count (6), 2 bytes, s16 first frequency / 64 (its PNM value is 0), then 5 × (u16 PNM value, s16 frequency / 64), then 176 bytes. Both columns increase strictly. The stock's per-phone AFC start value (gsm-l1-rf.md fact 4) is consistent with a value from this curve or from the learned value in EEFULL 5437 (the bsp names 5437 "learned AFC state"). | el71, s75 | bsp `siemens-x85.c:98-106,466-502,516` | from stock code (layout); inference (5437) |
| 7 | The per-phone DSP and RF set-up values (MODU_INIT IOFFS/QOFFS/UNK8, [gsm-l1-dsp.md](gsm-l1-dsp.md) fact 3; R6 slots 5–7, [gsm-l1-rf.md](gsm-l1-rf.md) fact 8) differ between the EL71 and S75 images. They must come from these blocks; which block and offset is not found yet. | el71, s75 | T-EL71-IDLE, T-S75-IDLE | inference |

### IMEI

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 8 | The emulator finds a fullflash's IMEI in three places, in this order: 15 ASCII digits at a version-dependent offset in the bootcore; EEPROM block 76, encrypted (`imeiCipherDecrypt`); EEPROM block 5009, encrypted (full block). It also writes the IMEI, with the ESN, into the flash's OTP (`otp1`) for the stock firmware. The stock firmware stops (black screen) when the OTP doesn't match the flash's security records. | el71, s75 | emulator `src/siemens/fullflash.cpp:135-299`; [../research/emulator-audit.md](../research/emulator-audit.md#esn) | inference (emulator model) |
| 9 | The stock reads the IMEI it uses from the flash's OTP (the protection register on an Intel/ST die, the Secured Silicon sector on an AMD one), 14 BCD digits and the Luhn digit computed: [imei.md](imei.md). FW89 reads it the same way at boot and gives it to the Osmocom layer 3 (identity requests). Whether the stock also compares it with the bootcore and EEPROM copies of fact 8 is not traced. | el71, s75, s68 | [imei.md](imei.md) | from stock code |

### SIM

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 10 | The SIM module is at 0xF1300000 (IRQs 22–24). Registers: CLC 0x00, CON 0x20 (bit 0 INCON, 1 SIMT0 hardware T=0, 2 SIMIOL, 3 SIMEN, 4 SIMVCC, 5 SIMRST, 6 ERROFF, 7 RPTOFF, 8 APDWN, 9 SIMPDWN, 10 SIMON clock, 11 CLKSEL, 12 CLKHIGH, 13 UARTON, 14 SMCSWACT, 15 SIMT1), BRF 0x24, STAT 0x28, IRQEN 0x2C, RXSPC 0x30, TXSPC 0x34, CHTIMER 0x38, BWT 0x44, TXB 0x50, RXB 0x54, INS 0x58, P3 0x5C, SW1 0x60, SW2, IMSC 0x70, ICR 0x7C, DMAE. | el71, s75 | `pmb8876_regs.h` SIM block; bsp `unit/sim/` | from stock code |
| 11 | The SIM clock is FPI1 / 4 / RMC. One ETU is 4 × BRF SIM clocks. The stock sets CLC RMC = 4: with FPI1 = 52 MHz that is 3.25 MHz. BRF = 0x5D (93, so F/D = 372: 9.6 kbit/s at 3.57 MHz, here 8.7 kbit/s) at the reset, 8 after the PPS (fact 14). | el71 | T-EL71-SIM (1.2558 s, 2.0651 s); bsp `unit/sim/clock.c:12` | verified |
| 12 | Stock order: at 1.2558 s CLC RMC 4, DISR cleared, IRQEN = ENPAR\|ENOVR, ICR cleared, IMSC = ERR\|OK. At 2.0651 s CON SIMEN, BRF 0x5D, CON + SIMIOL, + ERROFF, IRQEN + ENOKINT, CON + SIMON (clock on), + UARTON, then SIMRST high (0x246C, the card answers with its ATR), then SIMT0 (0x246E, hardware T=0), ERROFF cleared (0x242E). Between commands the clock stops: SIMON and UARTON cleared (0x002E). TXSPC = 2, RXSPC = 0xFF, CHTIMER = 0x3E4BA before each command. Commands go through INS, P3 and SW1/SW2 (463 times in the run). | el71 | T-EL71-SIM | verified |
| 13 | SIM_CON's SIMVCC (bit 4) is never set: the card's supply does not come from this bit (likely the PMIC). | el71 | T-EL71-SIM | inference |
| 14 | After the ATR the stock exchanges a PPS in character mode: it writes FF 10 95 7A (PPS1 = the card's TA1: Fi 512, Di 16, so 32 clocks per ETU; PCK 7A), reads the echo back, then sets BRF = 8 (= Fi / Di / 4), TXSPC = 2, RXSPC = 0xFF. One byte time is then 138 us (12 ETU + TXSPC 2) and the stock paces its TXB writes 137.9 us apart. Between commands the clock stops (SIMON and UARTON cleared, 0x002E). | el71 | T-EL71-SIM 2.0877-2.0987 s | verified |
| 15 | In character mode (SIMT0 clear) every byte sent or received raises STAT UARTOK and RIS OK; ICR OK clears it. The ATR and the PPS run this way, one OK interrupt per byte (IRQEN ENOKINT, IMSC OK). In the T=0 hardware mode (SIMT0 set) a received data byte raises nothing: the stock reads RXB every 118 us (one byte time) after a fixed wait, which only works for a card as fast as the emulator's. That engine takes the five header bytes into TXB (a 16-byte FIFO), INS (the instruction byte, bit 8 INSDIR for receiving) and P3 (the length), and ends with STAT T0END and the status in SW1/SW2; CHTIMER (0x3E4BA ETU) guards the wait for the card's bytes (STAT CHTIMEOUT). FW89 runs T=0 in software on the character mode instead (platform/sim). | el71 | T-EL71-SIM; emulator model | verified |
| 16 | The emulator's virtual SIM (`qemu/hw/smartcard/gsm-sim.c`): ATR 3B 10 95 (TA1: Fi 512, Di 16), the PPS echoed, SELECT answered with 9F xx, RUN GSM ALGORITHM (52.8 ms) with 9F 0C and its 12 bytes (SRES, Kc) through GET RESPONSE; a file that isn't gives 94 04, a wrong length 67 nn, INVALIDATE 98 04. A command with data (SELECT, RUN GSM ALGORITHM, VERIFY CHV, ...) whose P3 is 0 expects 256 data bytes: such an instruction is never sent as a case 1 with P3 0. | el71 | emulator | verified |
| 17 | The card presence input STAT SIMDET is not modelled by the emulator and its polarity is not traced: FW89 takes the ATR's arrival as presence. | – | – | open |

### Transmit power, ramps, the AFC model and the other loaders

Facts 18–26 come from the owner's static and dynamic analysis of the EL71 stock firmware in
Ghidra and the emulator ([gist 4207d24b](https://gist.github.com/Azq2/4207d24b705ea1881404cf8cec5cbc76),
"EL71: GSM stack calibrations"): every loader and consumer disassembled, the blocks present
in the phone taken from the EELITE table at A007F400 (32-byte slots: flags, id | version << 24,
size, offset; flag C0FFFFFF marks the live entry), and the accesses confirmed in emulator runs
(boot, `gsm-ppp`, `gsm-creg` on three bands). Layouts and addresses only, no values.

| # | Fact | Where | Source |
|---|---|---|---|
| 18 | **Transmit power and ramps**: `tx_power_load_calibration` A0A76784, all blocks version 'K' (0x4B). Band index in layer 1: 0 GSM 900, 1 DCS 1800, 2 PCS 1900, 3 GSM 850 (the APC DAC table block 1–4 of that index; EL71 has 1–3 of 0x334 bytes: 205 u16 per modulation, GMSK and 8-PSK). Blocks 5–15 or 16–26 by RF variant (table A0C6B5A0); every block found adds to a checksum (A0C1BF34). | el71 | Ghidra A0A76784; `tx_power_build_ramp_tables` runs |
| 19 | **Block 5** (0x400): PCL → ramp profile map, u16 per [set][modulation][band 0..3][PCL 0..31]: bits 0–11 profile number, bit 12 a flag, bits 14–15 allow the temperature and the battery-voltage correction. 0x100 one modulation, 0x200 two, 0x400 two sets. **Block 6** (0x5800): ramp profiles of 32 bytes: 16 rising DAC indices, 16 falling, byte 0x0F the final level. **Block 7** (0xF30): per-channel power correction, 972 bytes per modulation (0x3CC one set, 0x798 two): a signed nibble (±7 DAC steps), the nibble and the set chosen by bytes 0 and 1 of block 28 (absent in EL71). `tx_power_apply_channel_correction` runs for every transmit packet (5622 calls in `gsm-ppp`). | el71 | Ghidra |
| 20 | **Multislot** blocks 8–14 are absent in EL71: 8–11 power reduction per [modulation][slots][PCL] by band, 12 sixteen inter-slot ramp weights (read through a null pointer when absent), 13 and 14 (0x11 each) the weights at a modulation change (byte 0x10 the intermediate level). The stock ran a two-slot uplink (PCU TS 6 and 7, 30 KB in 15.8 s) without them. | el71 | Osmocom-network runs |
| 21 | **Block 15** (0x0C): six words, low/high threshold and hysteresis step for AMC channel 3 (board temperature, default 10/45/1 °C) and channel 0 (battery, default 3600/3900/50 mV); the three states of each shift the ramp profile (bits 14–15 of block 5). **TX set selection** without block 28: set 1 when the slider sensor reads state 1 and `RF_ANT_DET` (GPIO48 T_OUT5, resource 0x6D in `portmgr_rf_tpu_resources`) is 0; otherwise set 0. In the emulator the default is set 1 (24 of 24 calls). The board file `siemens-el71.toml` swaps the two slider sensors: by the schematic `DIF_HD` (PIN 99) is `OPEN_CLOSE_SW1` and `MMCI_DAT1` (PIN 39) is `OPEN_CLOSE_SW2`. | el71 | `gsm-creg` runs with three board descriptions; service manual sheets 6, 14, 32 |
| 22 | **AMC channels the GSM stack uses** (names from the service menu `DevMenu_AMC_0` A01A7EF0; temperature in 0.1 K, 0xAAA = 0 °C): 0 battery voltage in mV (TX thresholds), 1 battery temperature (charging), 3 board temperature, one sensor for RF and LCD (TX block 15, AGC thresholds in firmware A0C6B77C, LCD compensation), 4 VCXO temperature (AFC: `GetAkku(4,3)`, monitor A0C88C68). **AMC conversion calibration**: `amc_load_calibration` A01AE194, EELITE 67, version 1, 0x1F4 bytes (module `amcconv`); without it the stock stops with `Uninitialized Calibration Block` outside service mode. | el71 | Ghidra |
| 23 | **Transceiver AM loop** (HD155153NP / Bright 6): `hd155153np_init_calibration` A0B20BF4, EELITE 27, version 1, 0x1C bytes: four u16 pairs from 0x0C, one per band, into fields 16:11 and 19:17 of register 6's telegram. Without the block the stock stops with `RF-Cal:AmLoop` outside service mode. | el71 | Ghidra |
| 24 | **AFC model**: `afc_load_calibration` A0B21B86 over `load_rf_calibration_blocks` A0B21A7A (fact 1), task AFC_PROCESS; the initial `AFC_AFCVAL` is 0x4800 (`rf_tpu_initialize`). **EEFULL 5439** (0x5C, `afc_load_oscillator_parameters` A0BB2BD8): 0x0C control slope, scale `1000000 / (4 × x)` from ppm to AFC DAC steps; 0x10 reference VCXO temperature; 0x24–0x30 cubic coefficients c0–c3, correction `-(c0 + c1·T + c2·T² + c3·T³) · scale` with T the VCXO temperature offset; 0x34–0x43 the learning accumulators (samples, ΣT, Σdeviation, ΣT², ΣT·deviation, recomputations); 0x46 the last learning temperature; the rest unused by EL71. Learning (A0BB2FCA) takes a sample only when the VCXO temperature moved more than 0.7 K and fits a line after 16; in the emulator the temperature is constant, so nothing is written. **EEFULL 5437** (200 bytes, saved AFC state): 0x00 version 1, 0x05 algorithm (2), 0x08 output flags, 0x18 output sub-record (0x1A bits 0–1 the output mode: 0 the EELITE 306 curve, 1–3 fixed values; word 0x3C the fixed `AFC_AFCVAL`), 0x40 algorithm sub-record (algorithm 2: bytes 0x49, 0x4A, 0x4B parameters +0x06, +0x60, +0x62, defaults 0x3F, 4, 2), 0x68 temperature model header, 0x90 RF chip type and algorithm, 0x94 five u16 process parameter overrides (defaults 0x148, 0x140, 0x158, 0x48F, 500; A0B21454). **EELITE 306**: `afc_out_steinke_init` A0BB323E (RF chip type 1; type 2 not implemented). **EELITE 308** (absent): algorithm parameters, `afc_algorithm1_initialize` A0BB45F4 (0x44 bytes) and `afc_algorithm2_initialize` A0BB3D2C (0x11C from 0x0C); without it firmware values (A0CB13DC). Blocks 64, 307 and EEFULL 5006, 5436 are loaded but never used by EL71. | el71 | Ghidra; `gsm-ppp` trace |
| 25 | **AGC on EL71**: RF variant (DAT_A8EA2F7A, set by the HD155153NP driver at registration) is always 0, so the variant-1 blocks (16–26, 156, 157) are never requested; facts 3–5 describe variant 0 (format version 0x10; versions 10–15 are the old CX75 format). The AGC temperature compensation uses AMC channel 3 with thresholds in firmware, not EEPROM. **EELITE 299** (absent): the band mask, default 0x1B; bits 0 and 1 are checked in the AGC (`rf_load_band_mask` A0982340). On GSM 850 the EL71 neither registers nor transmits (no ramp build in 240 s): the band is switched off by the band settings, so without APC block 4 nothing is transmitted. | el71 | `gsm-creg` on GSM 900, DCS 1800, PCS 1900, GSM 850 |
| 26 | **Not calibration**: EELITE 65 (version 6, 0x18) the DSP start parameters (A09852CA, MODEM clock client); EELITE 143 `MON_CR1..4` and the PCL routes (`pcl_monitor_initialize`); EEFULL 5005, 5028, 5029, 5037, 5038, 5079, 5097, 5417 protocol-stack data (module `pmdata`, A0940D8E). While in a network (`gsm-ppp`) the GSM stack wrote no calibration block; every EEFULL write came from other modules. The emulator's stock run `e2e/gsm-ppp` (`tools/unit.py -d siemens-el71 -f EL71.bin -u e2e/gsm-ppp`: AT over the serial port, GPRS attach, PPP, ping, HTTP 200) passes on the built-in cell at ARFCN 512: 153 ramp builds, one PDCH. | el71 | Ghidra; emulator e2e |

### FW89's transmitter (2026-12-10)

What FW89's layer 1 sends when it transmits, and where each value comes from. Checked for the
radio in RAM boot (D38, amended 2026-12-10): **none of it comes from the phone's own calibration,
so RAM-boot images receive only** ([../ramboot.md](../ramboot.md), "SIM and radio").

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 27 | **Power level:** the network's commanded power (L1CTL_PARAM_REQ `tx_power`, the SACCH's ordered level) reaches layer 1 as `GSM_L1_PARAM_REQ` and is stored in `l1.dm_power`; since 2026-12-11 `fw89 telephony report` prints it with the timing advance (`telephony: l1 tx <on|off> power=<pcl> ta=<ta>`), but no PCL is turned into a ramp or an APC level, and no band limit is applied. The blocks it would need are checked for presence and consistency (`l1_tx_cal_check()`, the transmit switch's condition, decisions D38 proposal of 2026-12-11). | el71, s75, s68 | `platform/gsm-l1/l1_sched.c` (`GSM_L1_PARAM_REQ`), `l1_internal.h` (`dm_power`) | from FW89 code |
| 28 | **The PA level and ramp:** every transmit window sends one fixed telegram R3 = 0x3F81 (three bytes; the S68 R3 alone, one byte), the value seen in the emulator trace T-EL71-IDLE with every transmit channel telegram ([gsm-l1-rf.md](gsm-l1-rf.md) facts 7, 9), and the TPU's ramp strobes (decoder 10, RF triggers 48 and 49, decoder 22 at fixed ticks). No APC DAC table or ramp profile (blocks 1–7 of version 'K', facts 18–19) is read or written to the DSP or the TPU; where the ramp shape and the PA level come from on the phone is open ([gsm-l1-rf.md](gsm-l1-rf.md) open question 1). The emulator's RF model has no PA, so it accepts any of this. | el71, s75, s68 | `hal/src/rf/rf.c` (`hal_rf_transmit_aux()`), `platform/gsm-l1/l1_windows.c` (`tx_events()`) | from FW89 code |
| 29 | **Receive calibration:** since 2026-12-11 FW89 reads EELITE 55, 56, 58 and 285 for its AGC on the EL71 and S75 ([gsm-l1-rf.md](gsm-l1-rf.md) fact 22); the AFC start value is still fixed (0x4800, gsm-l1-rf.md fact 23). It also checks (doesn't use) the transmit blocks 1-3, 5, 6, 7, 15 and 27, and reads the battery's 67 (`platform/power/power.c`). | el71, s75, s68 | `platform/gsm-l1/l1_agc.c`, `l1_agc_cal.c` | from FW89 code |

## Sequence

Receive calibration, as the bsp applies it:

1. Read EELITE 55, 56, 58, 285 and 306. Check each block's version (16; 1 for 306), size and format
   word.
2. Gain of a gain state: gain_steps[step] + channel_correction[range][channel] + range_offset[band]
   [range] + band_offset[band] + 2 × monitor reference (dB × 8).
3. Received level: gain − 2 × monitor value (dB × 8), clamped to 0–1000. The level in dBm is that
   value × −1/8.
4. AFC: the measured frequency offset is mapped through the EELITE 306 curve
   ([gsm-l1-rf.md](gsm-l1-rf.md) fact 15).

## Open questions

1. Transmit power control in FW89: the stock's blocks and loaders are known (facts 18–21), the
   ramp the stock builds from them (11 windows of 16 DAC values in DAT_A8EF4B04, sent to TPU and
   DSP by A0A76F18) is not traced burst by burst yet. Hardware, G6.
2. The block and offset of MODU_INIT's I/Q offsets and of R6 slots 5–7 (fact 7).
3. Whether the stock compares the OTP's IMEI with the bootcore and EEPROM copies (fact 9).
4. The SIM supply voltage (1.8/3 V class selection) and its PMIC register.
