# GSM layer 1: calibration, IMEI and SIM

## Summary

A phone's RF calibration lives in its EEPROM (the EELITE and EEFULL partitions of the flash; FW89
keeps them unchanged, [nor-flash.md](nor-flash.md)). The receiver needs four things from it:

- the gain of each PGA step;
- the corrections for each band, front-end range and channel;
- the AGC thresholds;
- the AFC curve.

The transmitter needs power and ramp tables, which are not mapped yet. The IMEI comes from the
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
| 9 | Which of these the stock layer 3 reads for the IMEI it sends to the network is not traced yet. FW89 needs the IMEI only for identity requests (layer 3, Osmocom). | – | – | open |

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

1. Transmit power control, ramp tables and their blocks (EELITE 307/308 and EEFULL 5006/5436/5439
   are the candidates from fact 1).
2. The block and offset of MODU_INIT's I/Q offsets and of R6 slots 5–7 (fact 7).
3. The IMEI source the stock layer 3 uses (fact 9).
4. The SIM supply voltage (1.8/3 V class selection) and its PMIC register.
