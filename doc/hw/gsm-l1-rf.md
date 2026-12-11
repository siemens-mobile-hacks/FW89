# GSM layer 1: RF (HD155153NP, front end, AGC, AFC)

## Summary

Both phones have a Renesas HD155153NP transceiver. (The S68 has the HD155165BP, with the same
telegram format and its own init values, TX_OFFSET ranges and gain use:
[board-s68.md](board-s68.md) facts 73–77.) The TPU programs it with 24-bit telegrams over the
RF SSC (strobe RF_STR0). FW89 computes the channel telegram from the band and ARFCN with one
formula. That formula matches all 971 entries of the stock's table, so the table itself is not
needed. The gain telegram comes from a gain state (front-end range and PGA step) that the AGC
updates after every measurement. The front-end and band-switch lines are TPU outputs (T_OUT pins)
that the event windows switch ([gsm-l1.md](gsm-l1.md) facts 12–17). The PMIC's VRF1 and VRF2
supply the radio. The AFC is a 15-bit pulse-number-modulation output that pulls the 26 MHz
reference.

Trace names are defined in [gsm-l1.md](gsm-l1.md#summary).

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | RF pins. Both phones: GPIO 45 T_OUT2 = RF_FE_CTR_GSM, 46 T_OUT3 = RF_FE_CTR_DCS, 48 T_OUT5 = RF_ANT_DET, 50 T_OUT7 = PM_RF2_EN, 51 T_OUT8 = RF_BAND_SW, 56 = RF_STR0 (ALT0 = TPU RFSTR0). S75 only: 47 T_OUT4 = RF_FE_CTR_RX and 101 DIF_RESET2 = RF_TPA_DIG. | el71, s75 | bsp `lib/data/board/include/siemens-sg2-elka.toml`, `siemens-sg2-x75.toml`; `lib/data/pmb8876.cfg:162-176` | from stock code |
| 2 | Stock pin set-up at 1.0990 s (PC A01CBBE0/A01CBBEC): pins 45, 46, 51 and 56 become ALT0 outputs (TPU-driven), 48 a GPIO input, 50 a GPIO output low. At 1.8225 s pin 50 (PM_RF2_EN) goes high (PC A01CBF00). Pin 101 (RF_TPA_DIG) stays an input (pull-down at 0.133 s, none from 0.831 s). The bsp sets the same four pins to ALT0 and PM_RF2_EN high. | s75 (el71 per bsp) | T-S75-IDLE (`GPIO`); bsp `unit/dsp/hle/gsm-l1/board/siemens-x85.c:203-209` | verified (s75) |
| 3 | RF supply: the stock writes the D1094xx's RF_VOLTAGE (0x0B) = 0x12 (VRF1 2.85 V, VRF3 level 1) at 0.270 s. At 1.268 s it writes 0x12 again, RF_ENABLE (0x08) = 0x01 (VRF1), RF_VOLTAGE = 0x1A (VRF2 2.85 V too), RF_ENABLE = 0x03 (VRF1 + VRF2). The S75 and S68 write the same four values (1.105 s), with or without a network ([pmic-stock-writes.md](pmic-stock-writes.md), S-RF). FW89 writes the same four whole values, then waits 1 ms (bsp); its earlier read-modify-write of RF_VOLTAGE (the bsp's) could give a value the stock never writes, such as 0x0A with VRF3's bits read as 0. | el71, s75, s68 | T-EL71-PMIC; S-RF; bsp `siemens-x85.c:211-218` | verified |
| 4 | AFC at 0xF6300000: CLC 0x00, AFCVAL 0x10 (bits 14:0 pulse-number-modulation value, bit 15 ENAFC output enable). The stock writes CLC = 0x100 and AFCVAL = 0x4800 (no ENAFC) at 1.262 s (PC A0A743B0/A0A743B6). At 2.064 s it writes a per-phone value with ENAFC, before the first telegram. That value comes from the calibration (gsm-l1-calibration.md fact 6). | el71 | T-EL71-IDLE (`AFC`); `pmb8876_regs.h` AFC block | verified |
| 5 | Telegram format: 24 bits (or 16 or 8), register address in bits 2:0, value = telegram >> 3, sent MSB first. R1 CHANNEL_PLL: bits 1:0 band (0 GSM850, 1 GSM900, 2 DCS1800, 3 PCS1900); bits 15:2 divider; bit 16 RECEIVE; bit 18 TX_OFFSET (0 = 80 MHz, 1 = 82 MHz); bits 20:19 MODE. R2 GAIN_CONTROL: bits 5:0 PGA step (2 dB), bits 7:6 FRONT_END (bit 7 mixer 1 low gain, bit 6 mixer 2 low gain). R3–R7: meaning undocumented. | el71, s75 | emulator `qemu/hw/gsm/hd15515x/regs.h`, `hd15515x.c`; bsp `lib/data/peripheral/rf/HD15515X.cfg` | from stock code |
| 6 | **Receive channel telegram**: R1 = band \| divider << 2 \| RECEIVE \| TX_OFFSET. GSM850 and GSM900 use the downlink frequency in 100 kHz units; DCS and PCS use 200 kHz units. GSM900 ARFCN 0–124: 9350 + 2n; E-GSM 975–1023: 9350 − 2(1024 − n); DCS 512–885: 9026 + (n − 512); PCS 512–810: 9651 + (n − 512); GSM850 128–251: 8692 + 2(n − 128). TX_OFFSET is set (in a receive telegram) for GSM900 975–1023, DCS 662–885 and GSM850 205–213, and clear elsewhere. This formula reproduces all 971 entries of the stock table at A0CAFCDA (bsp copy `hd155153np-channel-telegrams.inc`, checked by `tmp/chcheck.py`), and the stock's scan telegrams (first: GSM900 ARFCN 1 = R1 0x019221 at 2.085 s). In camp on DCS 512 the stock sends 0x018D0A (MODE 0) or 0x198D0A (MODE 3). | el71, s75 | T-EL71-IDLE, T-S75-IDLE (`RF`); Ghidra table A0CAFCDA; gsm-sync (DCS 512 found on both) | verified |
| 7 | **Transmit channel telegram**: RECEIVE = 0, the synthesiser at the uplink frequency + 80 MHz. DCS 512 TX (1710.2 MHz) is R1 = 0x008BDE (divider 0x22F7 = 1790.2 MHz), sent 29 times in T-EL71-IDLE, each time with R3 = 0x003F81. | el71 | T-EL71-IDLE (`RF`) | verified |
| 8 | **RF init telegrams** (slots 0–9 in the RF init window): R1 = 0 (telegram 0x000001), R5 = 0x000008 (0x000045), R6 with sub-register 0, 1, 2 and 4 named in the low nibble of its value: telegrams 0x130306, 0x008A8E, 0x079296, 0x700026, then R6 sub-registers 5–7 (per phone), then R7 = 0 (telegram 0x07, one byte). A telegram is register value << 3 \| register address; R6's address is 6 and its sub-register number is in bits 3:0 of the value. R6 sub-registers 0, 1, 2, 4 and R5 are the same on both phones. R6 sub-registers 5–7 differ between the EL71 and the S75: they are per-phone values, so their source is calibration (values not recorded). The stock repeats the init telegrams before each new search (130 times in T-EL71-IDLE). | el71, s75 | T-EL71-IDLE 2.070 s, T-S75-IDLE 1.828 s (`RF`); T-EL71-IDLE-IO 2.071 s | verified |
| 9 | Stock work-table slots (bank 0; bank 1 = + 20): 0–3 monitor R1, 4–7 monitor R2 (16-bit, control 0x0310), 2 and 3 also FCCH/SCH/normal-burst R2 and R1, 13 = R4 = 0 (one byte, control 0x0300), sent with every receive-clear event; 14–17 R3 values. Slot 4 (and 24, bank 1) carries the transmit R1 (0x00045EF1 on DCS 512), triggered 64 ticks before TXON in the transmit window, and slot 14 (34) the 24-bit R3 telegram 0x0001FC0B 170 µs after it (RACH 8.0924 s, SDCCH 8.4109 s). **Every transmit frame needs the slots in the bank it runs from**: FW89's first SABM lost the bursts of the frames whose bank had never been given the transmit slots. FW89 keeps R1 at slots 5/25 and R3 at 6/26. Control 0x0320 = 3 bytes, MSB first, strobe 0. RFCON1 = 0x0001 (strobe active high), RFCON2 = 0. | el71, s75 | T-EL71-IDLE (`TPU_RAM` writes, `tmp/l1trace.py rfram`); bsp `board/hd155153np.c:33-50` | verified |
| 10 | Synthesiser timing in the stock windows: the channel telegram goes out 0x182 ticks (386 ticks, 178 µs) before RXON, and the gain telegram 0xD4 ticks (98 µs) before it. The monitor or receive enable (MONON/FCON/SCON/EQON) follows RXON after 0x98 ticks (70 µs). The stock never waits less, so a lock time of up to about 178 µs fits. A monitor measures for 0x210 ticks (66 bits). Monitors repeat every 0x5F0 ticks (702 µs), four per frame. | el71, s75 | T-EL71-IDLE windows ([gsm-l1.md](gsm-l1.md) facts 13–16) | from stock code |
| 11 | **Gain state** (16 bits, stock and bsp): bits 15:8 signed residual (dB × 8), bits 7:6 front-end range, bits 5:0 PGA step (0–45). The ranges map to R2 FRONT_END 3 (range 0, both mixers low), 2 (range 1) and 0 (range 2, full gain). Start-up gain state 0x004F: range 1, step 15. | el71, s75 | bsp `board/hd155153np.c:54-61,126-140`; `siemens-x85.c:23,602-605`; Ghidra `gsm_convert_monitor_and_update_gain` A0B220FE | from stock code |
| 12 | **Monitor value** (shared words 196–199, [gsm-l1-dsp.md](gsm-l1-dsp.md) fact 14): 0xFF80 means no measurement; a non-negative raw value is used as raw >> 2, a negative one as is (signed). The result is the ADC level in dB × 4. The received level is gain(state) − level: the nominal gain is 2 dB per PGA step, plus calibrated corrections for each band, range and channel (gsm-l1-calibration.md facts 3 and 4). | el71, s75 | bsp `siemens-x85.c:553-582`; Ghidra A0B220FE | from stock code |
| 13 | **AGC update** (stock, after each measurement): a new range is chosen from thresholds for each band and range (enter/leave for ranges 0 and 2). Then a new step: step + round((range and channel correction difference + residual − 2 × (value − offset)) / 16), clamped to 0–45. What is left becomes the residual (±127). | el71, s75 | bsp `siemens-x85.c:607-655` (from A0B220FE) | from stock code |
| 14 | In the emulator, at gain 0x4F the DCS 512 monitor reads 45 (EL71) and 48–52 (S75), varying between runs (emulated noise). Every other channel reads 0. | el71, s75 | gsm-sync | verified |
| 15 | AFC mapping (stock calibration, bsp): six points (PNM value, frequency / 64 Hz), strictly increasing, from EELITE 306. The AFC value for a frequency offset is linear between the points and clamped at the ends. | el71, s75 | bsp `siemens-x85.c:466-544,661-672` | from stock code |

### Cell search and the transmit telegrams

From the stock traces of 2026-12-07 (T-EL71-IDLE-IO: `--trace TPU,DSP,SIM,RF --trace-time`, about 10 s
emulated; and the same run with the built-in cell on DCS1800 ARFCN 700 and on GSM900 ARFCN 30),
decoded from the emulator's `RF telegram` lines (telegram >> 3 = register value, bits 2:0 =
register address).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 16 | The receive window of the camped cell sends R1 with MODE 0 in slot 1 and R2 in slot 0 (both banks); the monitors that measure the serving cell send R1 with MODE 3 in slot 3 and R2 in slot 2. DCS 512: telegrams 0x000C6851 (R1 0x018D0A) and 0x00CC6851 (R1 0x198D0A); GSM900 30: 0x000C9849 and 0x00CC9849; DCS 700: 0x002C7FD1 and 0x00EC7FD1 (TX_OFFSET set from 662). | el71 | T-EL71-IDLE-IO 8.344 s, 8.090 s; DCS 700 8.090 s; GSM900 30 8.090 s | verified |
| 17 | **Transmit telegram rule.** R1 with RECEIVE clear, the synthesiser at the uplink frequency + 80 MHz, or + 82 MHz where the receive telegram has TX_OFFSET; TX_OFFSET is kept. In the divider's units the transmit divider is the receive divider + 350 (GSM900, 100 kHz units), − 75 (DCS1800 without TX_OFFSET) or − 65 (DCS1800 with TX_OFFSET). Stock telegrams: DCS 512 = 0x0045EF1 (R1 0x008BDE), DCS 700 = 0x02477B1 (R1 0x048EF6), GSM900 30 = 0x004C409 (R1 0x009881). The other bands follow the same duplex spacings (GSM850 as GSM900, PCS1900 80 MHz) and are not traced. | el71 | T-EL71-IDLE-IO 8.092 s; DCS 700 8.092 s; GSM900 30 8.087 s | verified (three channels); inference (the rule) |
| 18 | The band-select groups of the transmit window (gsm-l1.md fact 17): on DCS1800 group 3 runs (T_OUT8 cleared at 0x102A, T_OUT3 = RF_FE_CTR_DCS set at 0x10C0) and on GSM900 group 2 (T_OUT8 untouched at 0x1028, T_OUT2 = RF_FE_CTR_GSM set at 0x10C0). The window's other events are the same in both bands. | el71 | T-EL71-IDLE-IO 8.092 s; GSM900 30 8.087 s | verified |
| 19 | **Hardware: the S75's first receive run finds no FCCH anywhere.** Owner's S75, memory card boot, FW89 98b5a1c, no SIM (`sim: no ATR (-110)`), 2026-12-11: `telephony: l1 start 0`, power scans done, then 144 cell searches in two sweeps over GSM900 and DCS1800, every one a timeout (result 3) with the FCCH never reported: start, tick, TPU counter, SCH reads and words all 0 on every try. RAM boots never started layer 1 on the S75 (`l1 start -138` by design), so this is the first run of FW89's receive path on S75 hardware, and the emulator (one cell, no calibration needed, fact 14) can't show the difference. Against the stock's own set-up, in the emulator's card-boot trace of v47 (`--trace-io GPIO,AFC`): the RF pins 45, 46, 51, 56 (ALT0), 48 (input) and 50 are FW89's too; pin 47 (RF_FE_CTR_RX, fact 1) is set by neither; the stock's AFCVAL is that flash's calibrated 0x4450 with ENAFC at 1.891 s, FW89's 0x4800 with ENAFC; FW89 sends R6 sub-registers 0, 1, 2 and 4 but not the per-phone 5-7 (fact 8), and starts at the uncalibrated gain state 0x4F (gsm-l1.md, "bsp, stock, FW89" table). The log has no receive level, so whether any signal reaches the receiver is open: debug builds now print `telephony: pm scan` lines with the strongest channels. | s75 | owner's log (FW89-hw `s75-card.log`); emulator trace of the card boot (S75 v47) | hardware + trace |


## Sequence

1. Pins (fact 2), RF rails (fact 3), AFC CLC and start-up value (fact 4).
2. TPU and the RF init telegrams (fact 8) in the RF init window.
3. For each receive or monitor: R1 (fact 6) and R2 (fact 11) in the window's slots. R4 = 0 at the
   end.
4. After each measurement: AGC update (fact 13) for the next measurement of that channel.
5. After FCCH: AFC = value for the measured offset (fact 15), with ENAFC.

## Open questions

1. **Power ramps and PA control.** The transmit window has triggers 48 and 49 at the burst start and
   end ([gsm-l1.md](gsm-l1.md) fact 17), outside the 40 telegram slots. It also has decoder codes 21
   and 22 in groups 20 and 21, and T_OUT0 for the whole burst (named LED_FL_OFF in the EL71 board
   data). Where the ramp shape and the PA level come from (TPU, a DAC, or R3) is not found yet. The
   EEFULL/EELITE TX blocks (gsm-l1-calibration.md fact 1) are the likely source of the levels.
2. What R3, R5, R6 and R7 do, and where R6 slots 5–7 come from (block and offset).
3. MODE (bits 20:19) = 3 in some camp telegrams: meaning unknown.
4. Why TX_OFFSET is set in receive telegrams for three ARFCN ranges. A guess is spur avoidance; it
   matters only on hardware.
5. S75: RF_FE_CTR_RX (T_OUT4) and RF_TPA_DIG are not touched in T-S75-IDLE up to camping. When are
   they used (transmit)?
