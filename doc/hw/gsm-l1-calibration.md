# GSM layer 1: calibration, IMEI and SIM

Which calibration blocks the stock's layer 1 reads, their layouts, how it computes gain, modulation
and transmit power from them, and what FW89 does with them; plus the SIM module's basics.

## Summary

A phone's RF calibration lives in its EEPROM (the EELITE and EEFULL partitions of the flash). FW89
keeps it unchanged but for two EEFULL fields that the stock's layer 1 writes too: 5436 +0x12 and
5439 +0x34 ([eefull-write.md](eefull-write.md), D130, D132, D137). The receiver needs four things
from it:

- the gain of each PGA step;
- the corrections for each band, front-end range and channel;
- the AGC thresholds;
- the AFC curve.

The transmitter needs the modulator's words (facts 40–43) and power and ramp tables (facts 18–21,
30–38; FW89's use of them: facts 27–29). The IMEI comes from the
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
| 7 | The per-phone DSP set-up values (MODU_INIT's I/Q offsets, amplitudes and UNK8) come from **EELITE 65** (the modulator, facts 40–43). R6 slots 5–7 come from EELITE 27 (gsm-l1-rf.md fact 25). | el71, s75, s68 | Ghidra `dsp_modu_init` A0A74CAC, `dsp_load_start_parameters_and_boot` A09852CA | verified |

### The modulator (EELITE 65)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 40 | **The block.** `dsp_load_start_parameters_and_boot` A09852CA asks for EELITE block 0x41 (65) with `GetEELiteBlockInfo`: version 6 and size 0x18, else outside service mode the stock stops (pickoff 0xB, 0xC or 0xD; in service mode it keeps the default table). Found: `DAT_a8ea30bc` points at the block, or at the default table A0C499D8 (ten zero words, then 250, 250: the amplitudes). Then it boots the DSP. | el71 | Ghidra A09852CA; bytes A0C499D8 | from stock code |
| 41 | **The words.** `dsp_modu_init(band)` A0A74CAC (command 2, pipe 0) writes, as MODU_INIT's nine parameters: IOFFS, QOFFS = the block's words 2·band + 2 and 2·band + 3 for band 0–2 (GSM 900, DCS 1800, PCS 1900), and for any other band (GSM 850) the words 0 and 1; IAMP, QAMP = words 8, 9; GMSK_FREQ = word 10; DUMMY = 0x15; IQ_SETUP = `dsp_get_iq_setup` A09847F0 (A8EA2F78; 0 at the first MODU_INIT, 1 after the I/Q swaps, as T-EL71-IDLE shows); UNK8 = word 11; and the constant 8. | el71 | Ghidra A0A74CAC, A09847F0 | from stock code; the trace's values match the block |
| 42 | **When.** Band 0 with the set-up (`dsp_initialize_runtime_0801` A0985180 calls it with 0 after the thirteen DEC_INITs, then RF_ADAPT), and again after the I/Q swaps (`dsp_apply_iq_swaps_and_modu_init` A0984738, with IQ_SETUP 1). A dedicated channel's activation (A0BADABA) sets the first INT1's callback: on entry from the cell (and a handover's, A0BB05A2) `dsp_modu_init_for_band` A09847F6, at an assignment from another channel `rf_apply_band_modulator_settings` A0BADF62, which sends the band's I/Q swap 1 before it. The way back to the cell calls A09847F6 too (A0B1999C, A0BAE774); no packet channel's schedule does. A09847F6 sends MODU_INIT again when the byte at A8EF444C + 3 (the band, the same order as fact 18) differs from the one sent last (A8EA2F34). The band's I/Q swap 1 and 2 are A8EA2F70 + band and + 2 + band (`dsp_iq_swap_1_for_band` A09847B8, `dsp_iq_swap_2_for_band` A0984786), 1 for every band. | el71 | Ghidra A098519E, A0984738, A0BADF62, A09847F6, A09847B8 | from stock code |
| 43 | **The blocks in three flashes** (`tools/re/eelite_dump.py`, a port of `eelite.c`; values read, not kept): EL71v45, S75v40lg1 and S68v52 all have EELITE 65 version 6, 24 bytes. EL71v45's three band pairs are equal and are the I/Q offsets of T-EL71-IDLE; the S75's are another, and its UNK8 differs too. So one table can't serve every phone. | el71, s75, s68 | the three flashes | from flash data |

FW89: `third_party/siegsm/platform/gsm-l1/l1_modu_cal.[ch]` holds the block's check
and the word selection (pure, for `test_l1_modu.c`); `l1_dsp.c` reads the block with
`l1_find_blocks()` at the layer's start and refuses to start layer 1 without it (−ENOENT,
−EINVAL; the log says `gsm-l1: EELITE 65 unusable`), as the stock stops. The first two
MODU_INITs carry band 0's pair; after a search `l1_dsp_rearm_modulator(band)` sends the one of
the cell's band. `l1_dsp_modulator_band()` follows the dedicated channel's band and the cell's at INT1, behind the
BB_OFF or IDLE that ended the other, and sends it again when it differs from the last one's; the
channel starts once the DSP has taken it. Host test `test_l1_modu_<board>`: the word selection on a built block, and with
`FW89_FULLFLASH_<BOARD>` the phone's own block (version 6, 24 bytes, found by `eelite_find`).

### MODU_INIT constants by transmitter

Fact 41 describes EL71 v45. The sixth and ninth parameters are
immediate constants in the stock MODU_INIT writer, independent of
EELITE 65 and the selected band. The two addresses below load the
values stored at command offsets +12 and +18 respectively.

| Model | Sixth parameter | Ninth parameter |
| --- | --- | --- |
| EL71 v45 | 21 at A0A74D26 | 8 at A0A74D36 |
| E71 v45 | 24 at A0A6AF7A | 10 at A0A6AF8A |
| S75 v40 | 21 at A0A5AEBE | 10 at A0A5AECE |
| S75 v47 | 21 at A0A5ABE2 | 10 at A0A5ABF2 |
| S75 v52 | 21 at A0A5B7E6 | 10 at A0A5B7F6 |
| S68 v52 | 21 at A0B58E22 | 10 at A0B58E32 |

Select both values with the transmitter layout at startup and on
rearm. The [S68](board-s68.md#tpu-windows) has its own window events and ninth parameter.
The eighth parameter remains the last word of EELITE 65.

### E71 access timing comparison

DCS 512, OsmoBTS-TRX, one stock E71 v45 donor in the emulator. TRXD arrival times are signed units of
1/256 symbol. Each run used the same E71 TPU events, including
CODON at 0x0FE4, and the eight-bit RACH layout of [DSP fact 17](gsm-l1-dsp.md).

| E71 run | Access bursts | Arrival time | Outcome |
| --- | ---: | ---: | --- |
| Stock v45 | 1 | −128 | Registered, AT+CREG? returned 0,1 |
| FW89 with EL71 parameters | 19 | −832 | No grant despite valid access bytes and BSIC |
| FW89 with E71 parameters | 5 | −64 | Registered, full-rate call, normal release, GPRS attach |

The two parameter changes together moved the access burst by three
symbols. The traces do not isolate the effect of the ninth parameter.
No extra offset was added for the remaining quarter-symbol difference.
This comparison tests the virtual air interface, not a physical RF path.

### Receiver gain and the optional DSP reference

This is gain selection, not oscillator tracking; the AFC path is [below](#afc-measurement-path-on-el71).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 44 | A0B2318A calls A8F1E848 to apply a receiver gain. A0B228FC and A0B23B54 both use the supplied state or the indexed gain when the pointer is null, then A0984AC0 dispatches to the RF driver’s gain operation. A8F1E86C computes the reference from the channel, band and this gain. | el71 | Ghidra A0B2318A, A0B228FC, A0B23B54, A0984AC0 | from stock code |
| 45 | The reference for AGC algorithms 2 and 3 comes from A0B23480 and A0B22210 respectively. It includes the gain step, channel correction, band and range terms and twice the monitor offset. Their monitor conversion callbacks subtract twice each reading from this same value (gsm-l1-rf.md fact 35). | el71 | Ghidra A0B23678, A0B22480, A0B23480, A0B22210 | from stock code |
| 46 | A0B22FF0 asks A0787870 about EELITE 77. When the block info result differs from 2 and the first byte is zero, A0A75FB4 disables the optional DSP reference (0xC000). Otherwise A0A75FCA enables it (0x4000). A0A75F66 checks the enable byte at A8EF49FE before writing word 0x57A. The raw index on the four donors has no 77. Keep the observed EL71 and S75 startup value from gsm-l1-dsp.md fact 3. The raw index alone does not resolve stock defaults. | el71, s75 | Ghidra A0B22FF0, A0787870, A0A75FB4, A0A75FCA, A0A75F66 and tools/re/eelite_dump.py | code and startup trace |

### IMEI

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 8 | The emulator finds a fullflash's IMEI in three places, in this order: 15 ASCII digits at a version-dependent offset in the bootcore; EEPROM block 76, encrypted (`imeiCipherDecrypt`); EEPROM block 5009, encrypted (full block). It also writes the IMEI, with the ESN, into the flash's OTP (`otp1`) for the stock firmware. The stock firmware stops (black screen) when the OTP doesn't match the flash's security records. | el71, s75 | emulator `src/siemens/fullflash.cpp:135-299`; [testing.md](../testing.md#emulator-driver) | inference (emulator model) |
| 9 | The stock reads the IMEI it uses from the flash's OTP (the protection register on an Intel/ST die, the Secured Silicon sector on an AMD one), 14 BCD digits and the Luhn digit computed: [imei.md](imei.md). FW89 reads it the same way at boot, falls back to the EEPROM's copy, and gives it to the Osmocom layer 3 (identity requests). Whether the stock also compares it with the bootcore and EEPROM copies of fact 8 is not traced. | el71, s75, s68 | [imei.md](imei.md) | from stock code |

### SIM

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 10 | The SIM module is at 0xF1300000 (IRQs 22–24). Registers: CLC 0x00, CON 0x20 (bit 0 INCON, 1 SIMT0 hardware T=0, 2 SIMIOL, 3 SIMEN, 4 SIMVCC, 5 SIMRST, 6 ERROFF, 7 RPTOFF, 8 APDWN, 9 SIMPDWN, 10 SIMON clock, 11 CLKSEL, 12 CLKHIGH, 13 UARTON, 14 SMCSWACT, 15 SIMT1), BRF 0x24, STAT 0x28, IRQEN 0x2C, RXSPC 0x30, TXSPC 0x34, CHTIMER 0x38, BWT 0x44, TXB 0x50, RXB 0x54, INS 0x58, P3 0x5C, SW1 0x60, SW2, IMSC 0x70, ICR 0x7C, DMAE. | el71, s75 | `pmb8876_regs.h` SIM block; bsp `unit/sim/` | from stock code |
| 11 | The SIM clock is FPI1 / 4 / RMC. One ETU is 4 × BRF SIM clocks. The stock sets CLC RMC = 4: with FPI1 = 52 MHz that is 3.25 MHz. BRF = 0x5D (93, so F/D = 372: 9.6 kbit/s at 3.57 MHz, here 8.7 kbit/s) at the reset, 8 after the PPS (fact 14). | el71 | T-EL71-SIM (1.2558 s, 2.0651 s); bsp `unit/sim/clock.c:12` | verified |
| 12 | Stock order: at 1.2558 s CLC RMC 4, DISR cleared, IRQEN = ENPAR\|ENOVR, ICR cleared, IMSC = ERR\|OK. At 2.0651 s CON SIMEN, BRF 0x5D, CON + SIMIOL, + ERROFF, IRQEN + ENOKINT, CON + SIMON (clock on), + UARTON, then SIMRST high (0x246C, the card answers with its ATR), then SIMT0 (0x246E, hardware T=0), ERROFF cleared (0x242E). Between commands the clock stops: SIMON and UARTON cleared (0x002E). CHTIMER = 0x3E4BA before each command; TXSPC = 2 and RXSPC = 0xFF are written once, after the PPS ([sim.md](sim.md) fact 23). Commands go through INS, P3 and SW1/SW2 (463 times in the run). | el71 | T-EL71-SIM | verified |
| 13 | SIM_CON's SIMVCC (bit 4) is never set: the card's supply does not come from this bit (likely the PMIC: [sim.md](sim.md) facts 1 and 14). | el71 | T-EL71-SIM | inference |
| 14 | After the ATR the stock exchanges a PPS in character mode: it writes FF 10 95 7A (PPS1 = the card's TA1: Fi 512, Di 16, so 32 clocks per ETU; PCK 7A), reads the echo back, then sets BRF = 8 (= Fi / Di / 4), TXSPC = 2, RXSPC = 0xFF. One byte time is then 138 us (12 ETU + TXSPC 2) and the stock paces its TXB writes 137.9 us apart. Between commands the clock stops (SIMON and UARTON cleared, 0x002E). | el71 | T-EL71-SIM 2.0877-2.0987 s | verified |
| 15 | In character mode (SIMT0 clear) every byte sent or received raises STAT UARTOK and RIS OK; ICR OK clears it. The ATR and the PPS run this way, one OK interrupt per byte (IRQEN ENOKINT, IMSC OK). In the T=0 hardware mode (SIMT0 set) a received data byte raises nothing: the stock reads RXB every 118 us (one byte time) after a fixed wait, which only works for a card as fast as the emulator's. That engine takes the five header bytes into TXB (a 16-byte FIFO), INS (the instruction byte, bit 8 INSDIR for receiving) and P3 (the length), and ends with STAT T0END and the status in SW1/SW2; CHTIMER (0x3E4BA ETU) guards the wait for the card's bytes (STAT CHTIMEOUT). FW89 runs T=0 in software on the character mode instead (SieGSM's `platform/sim`). | el71 | T-EL71-SIM; emulator model | verified |
| 16 | The emulator's virtual SIM (`qemu/hw/smartcard/gsm-sim.c`): ATR 3B 10 95 (TA1: Fi 512, Di 16), the PPS echoed, SELECT answered with 9F xx, RUN GSM ALGORITHM (52.8 ms) with 9F 0C and its 12 bytes (SRES, Kc) through GET RESPONSE; a file that isn't gives 94 04, a wrong length 67 nn, INVALIDATE 98 04. A command with data (SELECT, RUN GSM ALGORITHM, VERIFY CHV, ...) whose P3 is 0 expects 256 data bytes: such an instruction is never sent as a case 1 with P3 0. | el71 | emulator | verified |
| 17 | The card presence input STAT SIMDET is not modelled by the emulator and its polarity is not traced: FW89 takes the ATR's arrival as presence. | – | – | open |

### Transmit power, ramps, the AFC model and the other loaders

Facts 18–26 come from a static and dynamic analysis of the EL71 stock firmware in Ghidra and the
emulator ([gist 4207d24b](https://gist.github.com/Azq2/4207d24b705ea1881404cf8cec5cbc76),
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
| 22 | **AMC channels the GSM stack uses** (names from the service menu `DevMenu_AMC_0` A01A7EF0; temperature in 0.1 K, 0xAAA = 0 °C): 0 battery voltage in mV (TX thresholds), 1 battery temperature (charging), 3 board temperature, one sensor for RF and LCD (TX block 15, AGC thresholds in firmware A0C6B77C, LCD compensation), 4 VCXO temperature (AFC: `GetAkku(4,3)`, monitor A0C88C68), which `GetAkku` reads from channel 3's result entries ([gsm-l1-rf.md](gsm-l1-rf.md) fact 30). **AMC conversion calibration**: `amc_load_calibration` A01AE194, EELITE 67, version 1, 0x1F4 bytes (module `amcconv`); without it the stock stops with `Uninitialized Calibration Block` outside service mode. | el71 | Ghidra |
| 23 | **Transceiver AM loop** (HD155153NP / Bright 6): `hd155153np_init_calibration` A0B20BF4, EELITE 27, version 1, 0x1C bytes: four u16 pairs from 0x0C, one per band, into fields 16:11 and 19:17 of register 6's telegram. Without the block the stock stops with `RF-Cal:AmLoop` outside service mode. | el71 | Ghidra |
| 24 | **AFC model**: `afc_load_calibration` A0B21B86 over `load_rf_calibration_blocks` A0B21A7A (fact 1), task AFC_PROCESS; the initial `AFC_AFCVAL` is 0x4800 (`rf_tpu_initialize`). **EEFULL 5439** (0x5C, `afc_load_oscillator_parameters` A0BB2BD8): 0x0C the reference frequency (26 MHz), scale `4 × x / 1000000` (104); 0x10 reference VCXO temperature (used by the learning only); 0x24–0x30 cubic coefficients c0–c3, correction `-(c0 + c1·T + c2·T² + c3·T³) · scale` with T the VCXO temperature in °C (the exact fixed-point rule is [gsm-l1-rf.md](gsm-l1-rf.md) fact 27); 0x34–0x43 the learning accumulators (samples, ΣT, Σdeviation, ΣT², ΣT·deviation, recomputations); 0x46 the last learning temperature; the rest unused by EL71. Learning (A0BB2FCA) takes a sample only when the VCXO temperature moved more than 0.7 K, writes the accumulators back to EEFULL, and after 16 computes a line fit that EL71v45 drops: c0–c3 never change (gsm-l1-rf.md fact 32); in the emulator the temperature is constant, so nothing is written. **EEFULL 5437** (200 bytes, saved AFC state): 0x00 version 1, 0x05 algorithm (default 2), 0x08 output flags, 0x18 output sub-record (0x1A bits 0–1 the output mode: 0 the EELITE 306 curve, 1 the curve at start, 2–3 the fixed value; word 0x3C the fixed `AFC_AFCVAL`), 0x40 algorithm sub-record (algorithm 2: bytes 0x49, 0x4A, 0x4B parameters +0x06, +0x60, +0x62, defaults 0x3F, 4, 2), 0x68 temperature model header, 0x90 RF chip type and algorithm, 0x94 five u16 process parameter overrides (defaults 0x148, 0x140, 0x158, 0x48F, 500; A0B21454). **EELITE 306**: `afc_out_steinke_init` A0BB323E (RF chip type 1; type 2 not implemented). **EELITE 308** (absent): algorithm parameters, `afc_install_tracking_1` A0BB45F4 (0x44 bytes) and `afc_install_tracking_2` A0BB3D2C (0x11C from 0x0C); without it firmware values (A0CB13DC). Blocks 64, 307 and EEFULL 5006, 5436 are loaded but never used by EL71. | el71 | Ghidra; `gsm-ppp` trace |
| 25 | **AGC on EL71**: RF variant (DAT_A8EA2F7A, set by the HD155153NP driver at registration) is always 0, so the variant-1 blocks (16–26, 156, 157) are never requested; facts 3–5 describe variant 0 (format version 0x10; versions 10–15 are the old CX75 format). The AGC temperature compensation uses AMC channel 3 with thresholds in firmware, not EEPROM. **EELITE 299** (absent): the band mask, default 0x1B; bits 0 and 1 are checked in the AGC (`rf_load_band_mask` A0982340). On GSM 850 the EL71 neither registers nor transmits (no ramp build in 240 s): the band is switched off by the band settings, so without APC block 4 nothing is transmitted. | el71 | `gsm-creg` on GSM 900, DCS 1800, PCS 1900, GSM 850 |
| 26 | **Not calibration**: EELITE 65 (version 6, 0x18) the DSP start parameters (A09852CA, MODEM clock client); EELITE 143 `MON_CR1..4` and the PCL routes (`pcl_monitor_initialize`); EEFULL 5005, 5028, 5029, 5037, 5038, 5079, 5097, 5417 protocol-stack data (module `pmdata`, A0940D8E). While in a network (`gsm-ppp`) the GSM stack wrote no calibration block; every EEFULL write came from other modules. The emulator's stock run `e2e/gsm-ppp` (`tools/unit.py -d siemens-el71 -f EL71.bin -u e2e/gsm-ppp`: AT over the serial port, GPRS attach, PPP, ping, HTTP 200) passes on the built-in cell at ARFCN 512: 153 ramp builds, one PDCH. | el71 | Ghidra; emulator e2e |

### The stock's transmit power chain

How the stock turns a power control level into each burst's ramp, traced in Ghidra
and in the emulator with `--trace-io TPU,RF --trace-time` on the built-in cell (EL71v45
on DCS 512 and GSM 900 ARFCN 30, S75v40 on DCS 512; both at MS_TXPWR_MAX_CCH 5, the cell's fixed
value, pmb887x-emu `gsm-bts.c`). The loader A0A76784 is not a function in the Ghidra program; it
was read from the flash with objdump (Thumb). Layouts and rules only; the values are each phone's.

| # | Fact | Where | Source |
|---|---|---|---|
| 30 | **The loader's checks** (A0A76784, state at 0xA8EF4A8C; block ids from table A0C6B5A0, variant 0: 5, 6, 7, …, 15). APC blocks 1–4: 0x334 (GMSK and 8-PSK) or 0x19A (GMSK only), pointers at +0x44…+0x50; a band without one has no table and its ramp build stops (`FUN_a0a76e78`, a fatal pickoff: the stock never transmits there, fact 25). Block 5: 0x100, 0x200 or 0x400, 0x400 marking two sets (+0x34). Block 6: any multiple of 32. Block 7: 0x3CC, 0x798 or 0xF30; two sets with a block 7 that isn't 0xF30 give a non-fatal pickoff and set 0 only. Blocks 8–11 0x180 or 0xC0, 12–14 the multislot weights (fact 20). Block 15 (fact 33), block 28 (absent in every flash looked at). The flashes have: EL71v45 1–3 0x334, no 4, 5 0x400, 6 0x5800, 7 0xF30, 12–14, 15, 27; S75v40 and v47 1–3 0x334, no 4, 5 0x200, 6 0x2C00, 7 0x798, 8–10 0x180, 12–14, 15, 27; S68v52 1–3 0x19A, 5 0x100, 6 0x18E0, 7 0x798, 8–10, no 13 or 14, no 27 (its chip is the HD155165BP, board-s68.md facts 73–77). Map flags seen: none, bit 15, bits 15 and 14, bits 15, 14 and 12; no profile index above 193 of 205. | EL71v45, S75v40/v47, S68v52 | objdump of A0A76784; the EELITE indexes of the four flashes (sizes and flags only) | from stock code |
| 31 | **The level the burst takes** (`FUN_a0b1ec72`): the ordered PCL through table A0C82D06 [band × 32 + (PCL & 31)], then the ramp build (fact 37) for slot 0. The table is the band's class limits: GSM 900 and GSM 850 0–5 → 5, 6–18 as they are, 19–31 → 19; DCS 1800 0–15 as they are, 16–28 → 15, 29–31 → 0; PCS 1900 0–15 as they are, 16–21 → 15, 22–31 → 0. Callers: the access burst with MS_TXPWR_MAX_CCH (`FUN_a0bae8ec`, DAT_A8F435CE), the dedicated channel's start (`FUN_a0bad9c0`), `FUN_a0badc00`, the traffic channel's start (`FUN_a0baeebc`) and A0BAEC3E; GPRS through A0BB0FB6, A0BB135A, A0BB13D2. | el71 | Ghidra | from stock code |
| 32 | **The channel's correction** (`FUN_a0a7742c`, hook 0x31A0, from A0984CF6 for every transmit packet): block 7 byte [set × 0x798 + modulation × 0x3CC + channel index] (fact 34), its high nibble when RF_ANT_DET is high, else the low one; sign and magnitude (bit 3 the sign, bits 2:0 DAC index steps). Only for a map entry with bit 12 (fact 33) and a profile top ≠ 0: the top DAC value becomes APC[modulation × 205 + top + correction], written over rise[15] (TPU 0x13C0 for slot 0, `FUN_a0a727e4`). | el71 | Ghidra | from stock code |
| 33 | **The profile** (`FUN_a0a76f50`): v = block 5 u16 [set × 0x200 + modulation × 0x100 + band × 0x40 + PCL × 2]; profile = (v & 0xFFF) + shift, the shift by bits 15:14: 0 none, bit 15 alone the temperature state, bit 14 alone the battery state, both 3 × battery + temperature. The states come from block 15 (six u16: temperature low, high, step in 0.1 K; battery low, high, step in mV; defaults 2830/3180/10 and 3600/3900/50) through the AMC monitor A01AEE50 (channel 3, callback A0A76776 → +0x10; channel 0, callback A0A76768 → +0x14), each clamped to 2. The monitor (`FUN_a01af13c`), with B = 2·low − high, W = high − low, h = step and v = max(reading, B): lower = W × state + B − h; v < lower → state = (v − B + h) / W; v > lower + W + 2h → state = (v − B + h − 1) / W; else unchanged. It starts at 0. State 0 is below the low threshold, 1 between the two, 2 above the high one (the flashes' block 15 differ from the firmware defaults quoted here). The reading is AMC result entry 0x13, the cycle's mean of channel 3 converted to 0.1 K ([battery.md](battery.md) facts 31–34). Profile: block 6 + 32 × profile: 16 rising DAC indices, 16 falling; byte 15 the top. | el71 | Ghidra | from stock code |
| 34 | **The stock's channel index** (the order of `bright6pl_channel_telegram_table` A0CAFCDA, 972 entries, and of block 7): 0–124 GSM 900 0–124, 125 ARFCN 0 again, 126–174 E-GSM 975–1023, 175–548 DCS 512–885, 549–847 PCS 512–810, 848–971 GSM 850 128–251. The stock's own look-up (`rr_arfcn_to_channel_index` A0CE5200 with the ranges at A0FED0EC, the same bytes in the S75, S68 and E71 dumps) gives ARFCN 0 the index **125**; index 0 is never looked up. | el71 | Ghidra table A0CAFCDA, function A0CE5200 | from stock code |
| 35 | **The set** (with two sets and no block 28): 1 when the slider's state (DAT_A8D86EE0, `FUN_a04b8590`; keypad.md fact 15) is 1 and RF_ANT_DET (GPIO 48, `gpio_resource_read_level` resource 0x6D, `FUN_a0a743ba`) is 0; otherwise 0. The emulator's slider is state 1, so its EL71 uses set 1 (fact 21). | el71 | Ghidra | from stock code |
| 36 | **The ramp RAM.** `FUN_a0a72638` (hook PTR 0x319C, installed by A0A726E6, run in `tpu_frame_irq_callback`, LR A0984EDB) writes each slot whose rise[15] ≠ 0 at TPU 0xF6401380 + slot × 0xD8: +0 a zero word, +4…+0x40 the 16 rising values, +0x44 and +0x48 zero, +0x4C…+0x88 the 16 falling values, +0x8C zero, then a transition run for slots 0–2 in multislot. One u32 word per value. It runs at the frame start of the frame whose window transmits: EL71 DCS 512 first at 8.0905 s, the burst's R1 0x008BDE at 8.0923 s, R3 0x003F81 170 µs after it and R4 = 0 554 µs after it; again for every transmitting frame (8.2936 s, …). The RF triggers 48 and 49 of the transmit window (gsm-l1.md fact 17), its only events past the 40 telegram slots, are taken to send the two runs (inference; the emulator ignores them, [../emu-gaps/2026-12-06-tpu-tx-decoders.md](../emu-gaps/2026-12-06-tpu-tx-decoders.md)). `FUN_a0a76f18` only queues trace messages (0x4030). | el71, s75 | T-G6-EL71 (`TPU_RAM+0x380`…`+0x408`, PC A0A72652–A0A72674); T-G6-S75 7.864 s (PC A0A5878E, LR A09A2313) | verified (trace) |
| 37 | **The build** (`FUN_a0a76fc8`, from A0984CB6): clears 11 windows × 16 u16 at DAT_A8EF4B04; per slot window 3·slot the rising DAC values and 3·slot + 1 the falling, each APC[modulation × 205 + profile index]; multislot adds window 3k + 2 through blocks 12–14. A0984CB6 keeps each slot's top index (byte 15) at TCM 0x31AF. | el71 | Ghidra | from stock code |
| 38 | **The model against the traces** (FW89's `l1_txpwr.c` on the flash's own blocks): the stock's ramp RAM equals FW89's ramp for EL71 DCS 512 PCL 5 (set 1, map flag bit 15 only), EL71 GSM 900 ARFCN 30 PCL 5 (set 1, flags 15 and 14 and 12: the channel's correction changes the top; set 0 would give another top value) and S75 DCS 512 PCL 5 (one set), always with **temperature state 0** and on GSM 900 battery state 1 or 2 (the same profile there). State 0 there comes from the stock's reading of 243.0 K in that emulator build; at the emulator's default input a correct reading is about 22 °C, state 1. `tx_power_test.py` therefore sets the input to what the stock reads. | el71, s75 | T-G6-EL71, T-G6-EL71-G30, T-G6-S75 | verified (trace) |
| 47 | **Power change boundary.** [TS 45.008 §§4.7 and 8.4.1](https://www.etsi.org/deliver/etsi_ts/145000_145099/145008/09.02.00_60/ts_145008v090200p.pdf#page=54) starts the SDCCH/4 report at FN modulo 102 = 37 and SDCCH/8 at 12 regardless of subchannel. TCH/F uses 13 × TN modulo 104. The nominal step is 2 dB per 60 ms. See the [stock preparation frames](gsm-l1.md#sacch-power-and-timing-orders-on-el71) for the per-channel timing in the driver. A new channel takes its ordered level immediately. On the Osmocom test network the EL71 got successive levels 7 through 15 in SACCH, and the uplink headers followed. This verifies the orders and signalling only. | el71 | TS 45.008; serial trace | standard and serial trace |
| 48 | **Block 28 (0x1C) replaces the sensors.** `tx_power_load_calibration` (A0A76E5C) keeps its address (A8EF4B00) without looking at its version or size. When it is there, byte 1 is the set (fact 35; for the map and the profiles only with two sets, A0A76FE2) and byte 0 other than 0 takes the high nibble of block 7's correction, 0 the low one (fact 32, A0A77446); neither the slider nor RF_ANT_DET is read. None of the flashes seen has the block. FW89 (`l1_txpwr.c`) reads it the same way; with only one set it stays with set 0, and it doesn't transmit when byte 1 is above 1 or the block is shorter than two bytes, where the stock would read past block 7. | el71 | Ghidra, the addresses given | from stock code |

Traces (not kept; rerun with `tools/emu/emu.py start <name> --device siemens-<board> --flash <flash>
--accessory data-cable --trace-io TPU,RF --trace-time [--gsm-arfcn 30]`): T-G6-EL71 (EL71v45, DCS
512), T-G6-EL71-G30 (GSM 900 30), T-G6-S75 (S75v40lg1, DCS 512). `test/emu/tx_power_test.py`
makes the stock's trace again for every comparison.

### FW89's transmitter

What FW89's layer 1 sends when it transmits, and where each value comes from. When a block below
fails its check, the phone doesn't transmit and `fw89 radio tx on` is refused; nothing falls back to
fixed values.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 27 | **The level.** `L1CTL_PARAM_REQ` (after its `l1ctl_info_ul` header) gives the ordered PCL. An access burst takes the level layer23 requests, MS_TXPWR_MAX_CCH (fact 31). The packet channel has a level of its own ([below](#packet-uplink-power)). A dedicated channel starts at the last ordered level. During dedicated operation the [EL71 SACCH schedules](gsm-l1.md#sacch-power-and-timing-orders-on-el71) determine when to accept a new target, take a power step and capture the level for the uplink report. The [built-in cell](../emu-gaps/2026-12-11-no-power-control-orders.md) never orders a change. The band's limits are the stock's table (fact 31). `fw89 telephony report` prints the level the bursts take (`power=`). | el71, s75 | SieGSM `src/l1.c`; `platform/gsm-l1/l1_txpower.c`, `l1_txpwr.c` | from FW89 code; verified (emulator, access burst) |
| 28 | **The ramp.** For every transmitting frame layer 1 computes the stock's ramp from the phone's blocks 1–7 and 15 (facts 30–35: profile by level, set, temperature and battery state, the channel's correction of the top) and writes it to TPU RAM 0x380 at the frame's start, as the stock's slot 0 (fact 36; `hal_tpu_ramp()`). The set: slider state 1 (pins 99 high, 39 low) and RF_ANT_DET low. The battery state: the stock's monitor (fact 33) on `power_battery_read()` every 10 s, from state 0. **The temperature state**: the stock's monitor on the board temperature in 0.1 K, read every 30 s (the stock's AMC cycle) from AMC channel 3's sensor with the phone's EELITE 67 type 3 entry and the stock's NTC table ([battery.md](battery.md) facts 28–36, `power_temperature_read()`), from state 0. It is held at 0, and `fw89 telephony report` says why (`telephony: l1 tx temperature=… state=0 <why>`), when block 67 has no usable type 3 entry, no NTC table with the accepted hash is found (stock region; in a RAM boot the stock firmware), block 15's temperature thresholds are refused as the stock's registration refuses them (high ≤ low, or high − low ≤ 2 × step), or the first conversion fails. A band without an APC table (GSM 850 on all three phones) gets no transmit window. R3 stays 0x3F81 (gsm-l1-rf.md fact 26), and R6 sub-registers 4–7 carry the block 27 pairs (gsm-l1-rf.md fact 25). Only GMSK, one timeslot: blocks 8–14 (multislot) are not used. | el71, s75 | `platform/gsm-l1/l1_txpower.c`, `l1_txpwr.c`; `hal/src/tpu/tpu.c`, `hal/src/rf/rf.c`; `test/emu/tx_power_test.py` | verified (emulator: ramp RAM, R1, R3, R4 and their times equal the stock's, EL71 and S75 on DCS 512 and GSM 900 30) |
| 29 | **The check** (`l1_tx_cal_check()`, the switch's condition): blocks 1–3 (0x334 or 0x19A), 4 optional, 5, 6, 7 version 'K' with the stock's sizes (fact 30), every band-0–2 map entry's profile within block 6, 15 (0x0C), and 27 version 1 (0x1C) on the HD155153NP and Bright. The [S68](board-s68.md#power-and-gain) skips 27 and 28, allows one calibration set and checks the sensor thresholds and each reachable profile and DAC index before enabling transmit. Its HD155165BP has no AM loop callbacks that send telegrams. FW89 also reads EELITE 55, 56, 58 and 285 for its AGC and 67 for the battery and the board temperature (types 0 and 3). | el71, s75, s68 | `platform/gsm-l1/l1_txpwr.c`; `test/host/platform/test_l1_agc.c` | from FW89 code |

### AFC measurement path on EL71

Oscillator tracking is separate from the receive gain of facts 44–46. The loop itself is in
[gsm-l1-rf.md](gsm-l1-rf.md) facts 36–52.

* `afc_load_calibration` (A0B21B86) calls `afc_load_oscillator_parameters`
  (A0BB2BD8, EEFULL 5439). The selector from fact 24 defaults to 2 and
  indexes the installers at A0C88CD0. `afc_install_tracking_1` (A0BB45F4)
  and `afc_install_tracking_2` (A0BB3D2C) request EELITE 308 with sizes 0x44
  and 0x11C respectively. Each installs the update at offset 8 of A8F1D6D0,
  respectively `afc_tracking_1_update` (A0BB429C) or
  `afc_tracking_2_update` (A0BB3964).
* With `tools/re/eelite_dump.py`, EL71v45, S75v40, S68v52 and E71v45 all
  lack EELITE 299 and 308. EEFULL 5437 byte 5 is zero on each donor.
  The saved selector therefore leaves the default algorithm in effect.
* The SCH result handler at A0A6BC22 calls `l1_submit_sync_frequency_error`
  (A0A6BFD4) with the outcome. It reads the signed error at offset 0x10
  of the record pointed to by A8EF3960. `afc_accumulate_sync_sample`
  (A0B214D8) adds it to A8F1D66C, increments the sample count at A8F1D670,
  records a successful sync at A8F1D69C and posts bit 1 at A8F1D6C2.
* `afc_process_events` (A0B2110A) drains four groups through
  `afc_take_measurements` (A0B21788), which checks the generation at A8F1D6A2
  and computes signed means for nonempty groups. For bit 1 the indirect
  call at A0B212C2 gives the correction passed to
  `afc_apply_frequency_correction` at A0B212C6. A raw frequency word alone
  does not establish the DAC correction.

## Enabled monitor bands (EL71, Ghidra)

`rf_load_band_mask` (A0982340) uses the first little-endian halfword of
EELITE 299 at A8EA27BE, or 0x1B if absent. `rf_get_band_mask` (A0982378)
returns that value. `l1mon_finalize_enabled_bands` (A0B23C60) walks it
low bit first using `rf_band_first_index` (A09823DA) and
`rf_band_last_index` (A09823E2). With the index mapping in fact 34,
bits 0, 1, 3, 4 and 5 select P-GSM, E-GSM (including ARFCN 0), DCS,
PCS and GSM 850 respectively. Index 0 is also the range of bit 2.
`rf_band_mask_bit0` (A098237E) and `rf_band_mask_bit1` (A0982388)
are called by the AGC loader. The monitor mask alone does not establish
transmit calibration or whether the stock sends the same classmark.

### Band mask on S75, S68 and E71

Ghidra identifies `rf_load_band_mask` on S75v47 at A099F46C and
S68v52 at A0B21E78. Both request block 299, read the first halfword
on success and derive the adjacent halfword from bit 0 and bits 3 up.
When the lookup fails they store 0x1B and 7, as on EL71. The lookup
and address thunks lead to A01E6640 and A01E5CB4 on S75v47 and
A01A8FF4 and A01A8668 on S68v52.

Using `tools/re/locate.py` on EL71 A0982340–A0982378 and checking
the branches with `tools/re/dis.sh` gives the same loader on S75v40
at A099FAAC, S75v52 at A099FF3C and E71v45 at A09785BC. Only the
two call targets differ in the 28 halfwords. Each missing-record
path loads 0x1B and 7. None enables GSM 850 by default. A present
mask can still enable that band explicitly.

## Levels of the received bursts

From the EL71 v45's code (Ghidra), in FW89's `l1_level.c`, `l1_camp.c`, `l1_tch.c` and `l1_pdch.c`:

- A burst's level is DSP word 0x8A with the gain of the window it came in; it is read once and
  marked. A word above 0x96A changes nothing ([DSP facts 15 and 63](gsm-l1-dsp.md)).
- **Gains.** A dedicated channel has two: the serving carrier's, which is that channel's own state, and
  one for all other assigned carriers. The second starts from the first, moved once at the reference
  level so that only the two calibrations differ (A0BEC302, A0B22248). At the fourteenth burst each moves by
  the mean of the levels since the last move, its own included (A0BEC37C), by the monitors' rule (A0BEC336,
  A0B21FA8). The monitors of the serving carrier count in its mean, but don't move it
  ([RF fact 53](gsm-l1-rf.md)). Only levels taken at the current gain count. On the packet channel a move waits for the
  next block, and only blocks the DSP decoded count (A0BB4EF8, A0BB52A0).
- **Neighbours in a call** are measured at their own channel's gain, which each reading moves
  (A0BB4CD8).
- **RXLEV of a traffic channel**, over the 104 frames of a SACCH period: the subset is the SACCH and SID
  bursts, always counted; the full set adds the others. With DTX a burst off the BCCH carrier may not have
  been sent, so there it counts only from quality 0x17C up (word 0x8F × 0x7777 >> 16; A0BAE12E). A
  burst below it stays out of the gain's mean too, but still counts towards the fourteen. An
  SDCCH block has one RXLEV for both (A0BAE330).
- **PWRC.** Where the cell options say PWRC (`l1_set_pwrc_mask` A0BAE11C, mask A8F43588) and the
  channel's carrier list holds two or more (mask A8F43586, set at the start A0BADA48 and at an
  assignment A0BADC6C), the bursts on the BCCH carrier stay out of both totals, SDCCH and traffic
  channel alike: that carrier keeps its full power. The gain, the timing and the frequency still get them
  (A0BAE12E). FW89 takes PWRC from the SI3 layer 1 reads, and on a channel from its SI6.

FW89 differs from the stock here:

- A hopping channel's second gain uses the correction of the carrier just received, not the hopping
  list's average. The gain is the same within the spread of the channel corrections.
- The S68 uses its two calibrated ranges and stepped gain rule ([board-s68.md](board-s68.md#power-and-gain)).

## Packet uplink power

A0BB0FB6 and A0BB0F2A, in FW89's `l1_pktpwr.c`, for the four bursts of each block and for access bursts
on the channel:

- P = Γ0 − Γ − α × (C + 48 dB), in dBm, cut to whole dB and to 0–39. Γ0 is 39 dBm for GSM 900 and
  850, 36 for DCS and PCS (A0E06696). Γ is the timeslot's field × 2 dB, 0 without one. α is the
  assignment's, else the cell's (A0E10CDA), at most 1.
- The level is the one at or just above P: (43 − P) / 2 from 5 to 19, or (30 − P) / 2 from 0 to 15 on
  DCS and PCS. It is never stronger than MS_TXPWR_MAX_CCH (A0BB0F60), then the class limit (fact 31).
- Without α, or before C has two samples (A0B1B6B8), it is MS_TXPWR_MAX_CCH.
- MS_TXPWR_MAX_CCH is the RACH parameters' (A0D3AB84). GPRS_MS_TXPWR_MAX_CCH replaces it only where a
  PBCCH gives it (A0D3AADC); LB_MS_TXPWR_MAX_CCH is not used.
- **C while camped** (A0B1BB78, A0B1B75C): one sample per own paging block, a running mean over
  T_AVG_W (2^(k/2) / 6 multiframes) but at least five samples.
- **C in transfer:** with PC_MEAS_CHAN 0 every second block on the BCCH carrier, weight 2^(−T_AVG_T/2)
  (A0B1B80E). With 1 every block, half the weight, less Pb off the BCCH carrier (A0B1B86C). It goes
  on from the camp's and starts anew on another cell.

FW89 differs from the stock here:

- P0 and PR_MODE are not read: a cell using downlink power control would look weaker than it is with
  PC_MEAS_CHAN 1, and the phone would send too loud, still within MS_TXPWR_MAX_CCH.
- With PC_MEAS_CHAN 0 a channel off the BCCH carrier gives no sample, as FW89 doesn't measure the BCCH
  carrier separately in transfer. C keeps its last value.
- If the receive calibration can't be read (`fw89 telephony report`), there is no C.

None of this has been seen on the air.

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

1. Transmit power: the multislot transition run (blocks 12–14) and 8-PSK; the board temperature's state on hardware against the stock's (the emulator can't show the stock's, [battery.md](battery.md) fact 36).
2. MODU_INIT (facts 40–43): what UNK8 and IQ_SETUP do in the DSP, and which callback A0BADABA is (no static caller: it is reached through a table).
3. Whether the stock compares the OTP's IMEI with the bootcore and EEPROM copies (fact 9).
