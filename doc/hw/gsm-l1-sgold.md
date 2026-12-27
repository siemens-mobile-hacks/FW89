# GSM layer 1 on SGOLD (CX70)

What the CX70v56 stock does on the emulator's built-in cell, against the EL71's layer 1
([gsm-l1-dsp.md](gsm-l1-dsp.md), [gsm-l1.md](gsm-l1.md)), and what FW89's receive-only scan has
shown on a phone: the base for a port of SieGSM's layer 1.

Facts 1–10 come from a trace with `siemens-cx70`, virtual SIM, `--gsm cell`,
`--trace-io DSP,TPU --trace-time`, on a board with the PMB6270 transceiver. That stock kept the cell
but didn't register. With the emulator of 2026-12-26 the stocks of three phones do: S65v58
(HD155155), CX70v56 (PMB6270) and C75v24 (HD155165BP) each answer `+CREG: 0,1`, `+CGREG: 0,1` and
get an address, so their transmit side is traced too ([below](#the-dsps-words-and-commands)).

| # | Fact | Confidence |
|---|---|---|
| 1 | The PMB8875's TPU and DSP registers have the PMB8876's names, offsets and bits (the bsp's generated headers compare equal). The stock runs the same frame: 10000 ticks, GSMCLK 1 and 4, two event banks from RAM words 0 and FF, RF slots of four words. | verified |
| 2 | The command pipe is the EL71's: pipe 0 at shared word 05, COM flag 0, the word answered with -ID. | verified |
| 3 | The commands have the EL71's numbers: 1 FC_INIT, 2 MODU_INIT, 3 and 4 IQ_SWAP, 5 DEC_INIT (13 times at the start), 7 CCH_RX, 12, 13 BB_OFF, 14 IDLE. The set-up is at 0.4765-0.4782 s. MODU_INIT has IAMP = QAMP = 00FA (EL71 DC), DUMMY 15. 32 and 33 at the start (000A E680 / E680 000A) are not the EL71's. RF_ADAPT (67) isn't sent. | verified; 32, 33 unknown |
| 4 | A search is BB_OFF, FC_INIT `0000 0073 0023`, then `0000 007D 0023` one FCCH later, BB_OFF: the S75's. A BCCH block is CCH_RX `FFFF 0000 0002 0000 0000 0001 0001` (the EL71 has 0007 as the fourth). | verified |
| 5 | FCCH result: words 59-5D, the EL71's (status 2 = found, start, quality, RMS, frequency offset). | verified |
| 6 | The later words lie 18 (hex) below the EL71's: monitor index A7 (EL71 BF) and results A8-AF (C0-C7), the block status C2 (DA) and its 23 bytes in C3-CE (DB-E6). A scan writes 4 to A7 and reads AC-AF; a read result is written back with bit 15 set. | verified |
| 7 | SCH result: words 68-6B (metric, status 0 = decoded, data low, data high), 8 below the EL71's 70-73. | verified: FW89 decodes the cell with them |
| 8 | The RF chip is a SMARTi SD (PMB6270 in hwdb and the emulator), not the EL71's HD155153NP: 24-bit telegrams with the register in bits 3:0; the channel is a 23-bit fraction and an integer of 26 MHz in two telegrams, divided by 4 (low bands) or 2. The service manual names an HD155155 for the C65 family; both are fitted ([below](#the-two-transceivers)). The frequency word is rounded down (847 channels). | verified (emulated) |
| 9 | The windows, TGER masks and the CORRECTION after the SCH (E8A) are the EL71's; only the RF strobes differ: channel at 66 and 7C, RXON 13A, gain 188, the strobe at 256, power off (0048B2) at the end. | verified |
| 10 | RF supplies: SUPPLY_VOLTAGE_3 = 00, SUPPLY_ENABLE_3 = 21 then 23, GPIO 50 (PM_RF2_EN) high about 100 ms later; pins 43, 45, 46, 51 and 56 on their first alternate function. | verified |

## The two transceivers

The strap HW_DET_RF_TYPE (GPIO 71) names the chip: 1 = PMB6270 (the facts above), 0 = HD155155, as
on the CX65, S65, M65 and C65. A physical CX70 read 0. Traced with the same stock on an emulator
board with the HD155155 and the strap 0:

- Strobe active high (RFCON1 = 1; the PMB6270's is active low, RFCON1 = 0), telegrams of 8, 16 or 24
  bits, the register in bits 2:0.
- The channel telegram is the EL71's ([gsm-l1-rf.md](gsm-l1-rf.md) facts 5 and 6), equal on all 847
  channels, TX_OFFSET on E-GSM 975-1023 and DCS 662-885.
- Start: 000001, 007345, 00500D, 0186, 004C4E, 011256, 001E, 07 at 7D0 + 64 n, the last at B54.
- A receive: channel at A2, 000602 at F0, gain (two bytes) at 126, RXON 13A, FCON or SCON 256; 04
  ends it.
- RF supplies 0B = 02, 08 = 21, 0B = 0A, 08 = 23.
- Command 12 is `0000 0599 0001 0010 0000`, and 33 and 32 aren't sent. With the PMB6270 the stock
  sends 12 (`0000 0333 0001 0018 0000`), 33 (`E680 000A 0001`) and 32 (`000A E680 0001 0018`) after
  the first MODU_INIT; FW89 does too, unverified on hardware.

## The windows

From the running stocks S65v58, CX70v56 and C75v24 (built-in cell on GSM 900, DCS 1800 and PCS 1900).
All ticks are hexadecimal. A receive or a measurement is a strobe to the DSP (FCON, SCON, EQON or MONON)
with the telegrams a fixed time ahead of it:

| Chip | Window | Channel | Second telegram | Gain | RXON |
|---|---|---|---|---|---|
| HD155155 | every receive, scan and neighbour monitors | 1B4 | 000602 at 166 | 130 | 11C |
| HD155155 | the serving cell's monitor, MODE 3 | 262 | 000602 at 166 | 130 | 11C |
| HD155165BP | receives | 1D2 | none | EC | 11A |
| HD155165BP | every monitor | 19E | none | B8 | 11A |
| PMB6270 | all | 1F0 | channel's second part at 1DA | CE | 11C |

- Strobes: receive and sync 256; scan C2A, 121A, 180A, 1DFA (group 1); neighbours in the camp C7A, 126A,
  185A (group 11); serving monitor 1EBE (group 6), on a packet channel 23A0 (group 13); interference
  256, 738, C1A, 10FC (group 10).
- Ends: a receive's RXCLR with the end telegram at strobe + 504 and RXOFF at + 506; a monitor's at + 210
  and + 212; an interference measurement's at + 212 and + 214, its last at + 218 and + 21A. The end
  telegram is 04 (one byte), the PMB6270's 0048B2 (three bytes).
- The sync is the EL71's to the tick: FCCH window, CORRECTION to 30 ahead of the burst, the SCH frame
  cut at E8B, then 3F95 + word 63 ticks. After the SCH one frame lasts that long, and the interrupt that
  ends it is in frame SCH + 2.
- The start: C3 at 4 RXCLR, at 190 T_OUT2 and 3 cleared, then the init telegrams from 7D0 on, 64 apart.

| Chip | Init telegrams |
|---|---|
| HD155155 | 000001, 007345, 00500D, 0186 (two bytes), 004C4E, 011256, 001E (two bytes), then 07 (one byte) at B54 |
| HD155165BP | 0C (one byte), 000005, 00500D, 000006, FC4C4E, 0110D6, 00001E, 000108, 000108, then 0007 (two bytes) at B54 |
| PMB6270 | 000406, 000208, 040ECA, 00211C, 84010E, 77801E, 13B130, 0048B2, 0008C4, 0048B2, set in events that clear |

The strobe is high for the Hitachi chips (RFCON1 = 1) and low for the PMB6270 (0).

### Channel telegrams

The HD155155's are the EL71's, receive and transmit, with TX_OFFSET on E-GSM 975-1023, DCS 662-885 and
GSM 850 205-213; the HD155165BP's are the same with the S68's ranges ([board-s68.md](board-s68.md)
fact 75): GSM 900 0-5 and 975-1023, all of DCS, PCS 552-570, 652-670 and 752-770. Both were compared
over all 847 channels of the scan. The PMB6270 takes the frequency at
its synthesiser (4 times a low band's, twice a high band's) in units of 26 MHz / 2^23, rounded down:
the first telegram is bits 19:0 << 4, the second 2 | bits 22:20 << 4 | bits 30:23 << 7 | 3 << 15 |
code << 19, the code 0, 2 and 3 for GSM 900, DCS and PCS. An uplink burst's has bit 18 set and the codes
5, 6 and 7 (DCS 512: 6E46E0, 35C1C2; GSM 900 50: B13B10, 2DC532; PCS 512: 95A950, 3DC722). No phone
with this chip has GSM 850.

### An uplink burst

S sets, C clears; the number is the group. Ticks before the timing advance, bank 0's RF triggers (bank
1's are 14 (hex) slots and 8 ramps further). T8 is the chip's band pin, T2 the GSM and T3 the DCS
antenna switch, T0 the amplifier's enable. The events in brackets are a normal burst's only.

| Event | HD155155 | HD155165BP | PMB6270 |
|---|---|---|---|
| S1 channel | ECE | F02 | E5A, second part E70 |
| T8, GSM 900: C2, DCS: S3 | EE0, EE2 | 104A, 104C | EE0, EE2 |
| [S15 T12] | F2E | F2E | F2E |
| S1 TXON | F38 | 1006 | FE6 |
| S1 aux telegram | 03 (one byte) F4E | 03 1008 | - |
| [S15 ADC] | FEC | FEC | FEE |
| S1 CODON | 1002 | 1002 | FE0 |
| S1 T0 | 1036 | 105E | 1036 |
| S1 gain telegram | - | - | 000004 at 107C |
| S1 ramp up (trigger 30) | 107A | 107A | 107E |
| T2 (group 2), T3 (group 3) | 10B4, 10B4 | 109E, 10A0 | 10B4, 10B4 |
| [S1 ADC, C15 T12, S15 GP0] | 132A, 1334, 13F2 | the same | the same |
| S1 ramp down (31), access or normal | 1372, 1552 | 1372, 1552 | 1376, 1556 |
| C1 T0 T2 T3 | 13BC, 159C | the same | 13B4, 1594 |
| C1 T8 | 13BE, 159E | the same | 13CA, 15AA |
| C1 end telegram | 13CA, 15AA with TXOFF | the same | 13B8, 1598 |
| C1 TXOFF | 13CA, 15AA | the same | 13C0, 15A0 |
| C1 CODON off | 13CC, 15AC | the same | 13C2, 15A2 |

A burst stands between two ADVANCE events, the timing advance and 0, as the EL71's
([gsm-l1.md](gsm-l1.md) fact 29).

### Supplies

The Hitachi chips' RF supplies are 0B = 02, 08 = 21, 0B = 0A, 08 = 23, the PMB6270's fact 10's. The
radio's second supply is GPIO 50.

## FW89's cell scan

`fw89 cell-scan` in a debug build (`platform/gsm/sgold_cell.c`, the CX70 only) looks at the network
once and prints it: every channel's power, then the FCCH and SCH of the twelve strongest, then 16
multiframes of each synchronised cell with one line per system information type (`cell: SI`,
`cell: network`). The `cell:` lines tell where the phone is; don't publish them. It never transmits
(no transmit telegram and no write to the amplifier's pin in the traces). It reads the strap and
drives either chip, and runs on the S66's DSP stream the image carries.

In the emulator it finds the built-in cell on GSM900 50, DCS1800 512 and PCS1900 600 with its BSIC and
frame number, 847 channels in 2 s, and reads 16 of 16 BCCH blocks with either chip.

On a physical CX70 with the HD155155:

- Five of the twelve strongest carriers (levels 126 to 182) gave an FCCH and an SCH with a good CRC,
  FCCH quality 146 on all five, offset words -25 to -178. The other seven had a quality of 117 to 127
  with offsets of thousands, or no FCCH: most likely false detections on traffic carriers.
- Three cells of three operators were read, 48 of 48 BCCH blocks good, with system information 1, 2,
  3, 4 and 13 on each. Not every try succeeds: a carrier at level 172 to 175 gave no FCCH at all.
- **The level reference must be 207**, the S68's. The EL71's (48) makes the gain some 40 dB too low
  and no FCCH is found. The stock's gains for the emulator's cell (level 241 at step 25, then steps 20
  to 24) fit 207.
- **The AFC start value matters.** At the stock's 3AA2 the first carrier's offset word was 3153 and its
  SCH failed; at 3AA2 + 2BC = 3D5E all five decoded; 37E6 gave 6530. The word moves by about -4.8 a
  step. The scan therefore tries values around 3AA2, which is one phone's start value.

No hardware run with the PMB6270 (strap 1) is recorded.

## The DSP's words and commands

From S65v58 (addresses are its own) and the traces of S65v58, CX70v56 and C75v24. Word n is at
F6001000 + 2n; the EL71's word is in brackets where it differs.

| Result | Words |
|---|---|
| FCCH | 59 status, 5A start, 5B quality, 5C RMS, 5D frequency |
| SCH | 68 metric, 69 status, 6A-6B data [70-73]; the equaliser's position 63 [67], the weight 66 |
| Burst record, 10 words a burst [14] | level 82 [8A], timing 84 [8C], weight 87 [8F], frequency 88 [90] |
| Monitors | index A7 [BF], values A8-AF [C0-C7] |
| Access burst | B0 type, B1 and B2 = 0, B3 the reference, B4 the colour code [C8-CC] |
| Uplink control block | B5 [CD] |
| Downlink control block | errors C1 [D9], status C2 [DA], block C3 [DB] |
| Traffic channel | FACCH go 103 [11C], uplink FACCH 104 [11D], uplink SACCH 110 [129], downlink FACCH present 128, errors 129, status 12A, block 12B [141-144]; SACCH status 138 [151], block 139; speech errors 16F [188]; 171 and 172 cleared [18A, 18B] |
| Packet channel, slot n | code 103 + n [243 + n], 107 = FFFF after PDCH [247], uplink on 212 + n [56A + n], uplink record 12A + 1C n [26A + 52 n], downlink record 19A + 1E n: errors, status (bit 15: taken), coding, block [3B2] |

- The packet channel's words overlap the traffic channel's: only one of them runs at a time.
- The stock writes no buffer offsets at the start of a packet channel (EL71 42A), and there is no
  counterpart of the EL71's receive reference (57A) or of RF_ADAPT (67).
- Every command goes through pipe 0, word 5, with the EL71's numbers. TCH and PDCH take the EL71's
  parameters. CIPH_KEY is on pipe 0 (EL71: pipe 2). MODU_INIT has seven parameters: I, Q, then words
  8, 9, 10 of EELITE 65, 15 (hex) and the IQ swap (dsp_modu_init_for_band A13401E2).
- Command 12 is `0 0599 1 0010 0` with an HD155155 and `0 0333 1 0018 0` with a PMB6270.

## Calibration

All of it but the crystal's is in EELITE; the crystal's is EEFULL 5006 ([below](#the-crystal)).
Checked on 15 models' dumps.

| Block | What | Version, size (hex) |
|---|---|---|
| 1, 2, 167, 230 | APC DAC values of GSM 900, DCS 1800, PCS 1900, GSM 850: 174 words | 1, 15C. The S66 has 230 instead of 1 |
| 300 | power map of the Hitachi chips: [band][level], 32 words a band, the EL71's bits | 0, 100 |
| 301 | their ramps: 32 bytes a profile, 16 up, 16 down | 0 or 1, 18E0 |
| 302, 303 | the same two for the PMB6270. Not on the S65, S66, CX75, M75 and SK65 | 0 or 1, 100 and 1800-1F00 |
| 297 | channel correction, 3CC bytes; the PMB6270's is a second table after it | 0 or 1, 3CC or 798 |
| 55, 56, 58, 285 | receive gain, below | 12-14 |
| 65 | the modulator, the EL71's layout | 6, 18 |
| 299 | the bands, 2 bytes; only on the S66 | 1, 2 |

### Transmit power

rf_get_tx_power_ramp (A137BD76) and the two loaders (A137BC80 Hitachi, A137BAD4 PMB6270) follow the
EL71's rule ([gsm-l1-calibration.md](gsm-l1-calibration.md) facts 30-38): bits 11:0 of the map's word
are the profile, bit 15 adds the temperature's state, bit 14 the battery's, bit 12 asks for the
channel's correction (a sign and three bits; the high nibble while GPIO 77 is high). A profile's
byte is an index into the band's DAC table. The differences:

- The thresholds are in the code, not in EELITE 15. They run through the EL71's monitor (base, width,
  hysteresis): battery 3300, 300, 50 mV; temperature 248.0 K, 35.0 K, 1.0 K for the Hitachi chips
  (states change at 10 and 45 degrees C). With both bits set the shift is 3 x battery + temperature.
- The PMB6270 takes the temperature in steps of 10 K from 248.0 K (hysteresis 1.0 K) and maps steps
  0-15 to states 0 0 0 1 1 1 2 2 2 3 3 3 3 3 3 3. With both bits set the shift is
  4 x battery + temperature.

### Receive gain

The loader is A13439B4. EELITE 285 begins with the number of groups and the number of bands, then one
word offset for each group and one for the end. Group 0 is the Hitachi chips', group 1 the
PMB6270's; a phone with one group has only the first. In a group the first word is the rule's type
(1 Hitachi, 2 PMB6270), the second its flags. The other blocks have one part for each group:

- 58: 11 rows of 56 signed bytes a group. The row is the temperature's: (degrees C + 5) / 10, 0-10.
- 55: three words for each of the four bands: offset of range 1, of range 0, of the band; the groups
  interleave four words by four.
- 56, 57, 144 (ARFCN, correction, slope): version 12 has one group, 14 two. The first half of a
  group is range 1's (low noise amplifier on), the second range 0's. A correction starts at an ARFCN
  with value x 256 and adds the slope for each channel, bits 17:10 of the sum are the correction, in
  1/8 dB. An ARFCN of 0 ends a table.

The level's reference is 225 (900 / 4), and power is in -dBm x 8, 0-1000.

**Type 1** (A135BB8C). Gain state: step in bits 5:0 (0-40, 2 dB each), range in bit 7, the residual
in bits 15:8 (1/64 dB). With T[step] = 16 step + row[step], R[range] = offset + correction:

- power = T + R - 2 (level - 225) + the band's offset.
- d = 2 (level - 225), taken 1/8 (|d| < 36), 1/4 (< 48), 1/2 (< 60) or whole; residual -= d.
- Range 1 when 8 (T + R) + residual is above 8 (R[1] + threshold), else range 0. The threshold is
  the group's first four words (now range 1) or second four (now range 0), one a band, less range
  1's offset when flag 0 is clear. Then the step moves by the rounded rest / 2 dB.
- Telegrams, two bytes: 2 | (step + 5) << 3, with 0200 (GSM 900 and 850) or 0400 (DCS, PCS) for
  range 0 (tables at A13ECDF4).

**Type 2** (A135C46C). The gain is fixed for each of four ranges: bit 7 the amplifier, bit 6 another
6 dB (48), and the step only takes out the calibration.

- power = c + T + 48 (bit 6) + R + the band's offset - 2 level, with c = row[0], T the driver's
  step x 8 from its lowest gain. From row[1] x 8 up it adds row[3 + (power - row[1] x 8) / 2]
  (52 at most), the compression of strong signals.
- Four thresholds a band, the group's first sixteen words: with bit 7 set it stays set above the
  first, clear it is set above the second; bit 6 the same with the third and fourth (416, 440, 720,
  744 on the CX70). Flag 0 set adds range 1's offset to them.
- Flag 1: the wanted gain W is the group's last eight words (four for range 1, four for range 0).
  The step is the one whose T is nearest above W - R - c.

### The gain rule on the HD155165BP

C75v24's rule (A0A8493C, start A0A847E2, power A0A84AAA) is type 1's: the same blocks, reference and
arithmetic, with FRONT_END 0400 for range 0 on all four bands. What it adds is how the residual follows:
the serving cell's weight comes from a table (A0C58B38), the other cells keep type 1's.

## The crystal

The AFC start value and loop, the same code in every stock compared. Addresses are S65v58's.

EEFULL 5006 (138E), version 0, 34 bytes (offsets hexadecimal):

| Offset | What |
|---|---|
| 0, 2 | u16 slope below and above the break point, both halved before use; valid from 14BF to 7FA1 (halved) |
| 6 | s8 temperature offset |
| 7 | u8 break point, x 256 |
| A - 19 | what the stock learned: weight, count, sums of temperature and frequency |
| 1A | s32 a |
| 1E | s16 s |

- Temperature in units of 0.4 K: t = (T - 2467) / 4 towards zero, plus the offset, minus 139, kept within
  181 of zero; T is the board sensor's reading in 0.1 K (channel 4, 3).
- The crystal's error f = (s t + 2 a - ((s16)(t t) t x 32) / 85) x 256.
- Error to DAC (A135B446), lo and hi the halved slopes, brk the break point: below lo x brk
  v = f / lo (0 at the least), above it v = (f - (lo - hi) brk) / hi, limited at (hi - hi / 1024) x 65536;
  the DAC gets v / 2 with bit 15 set.
- Checked against three running stocks: S65v58 44E8 and CX70v56 3D96 at t = -5, C75v24 3BAD at t = -6.
- Before the block is read the stock writes 4800. FW89 keeps 4800 when the block is missing or refused.

### The loop

- Search (A13432AC, A13432CC): an FCCH's frequency word x moves the correction by x k / 2, with k 30212, 15536,
  14604 and 32455 for GSM 900, DCS 1800, PCS 1900 and GSM 850. A search starts from the model's value unless
  three updates have raised its credit; each start takes one off, each update adds one, three at the most.
- Tracking (A1342B46): the words, limited to 2000, are averaged between two updates into x. With gains
  g1 and g2 from the schedule, K the frames of this interval and K' of the last:
  I += x g2 / K', F += (x g1 + K I) / 2, and F gives the DAC value.
- The schedule starts at step 0 when a mode begins and moves on after 2, 11, 12, 14, 16, 18 (hex)
  updates in the idle camp and 2, 2, 24, 2C on a channel. Tables: idle A13CA382, 7 pairs a band; channel
  A13CA332, 5 pairs a band.
- In the modes for a traffic and a packet channel a jump of more than 180 over three updates sets it
  back to step 2; a change of more than 78 back to the mode's own last step.
- Words count when their quality is above 13F (a traffic channel's bursts that may not have been sent
  147, a packet channel's 157).
- Interval: 51 frames on an SDCCH and in the access, 52 on a traffic and packet channel, a paging period
  in the idle camp.
- The learning (A1343542) writes offsets A-19 of block 5006. FW89 doesn't: that block isn't among those it
  may write. The predictor for bad stretches of a traffic channel (EELITE 64) isn't used either: the
  last correction stays.

## The phones' stocks

`tools/re/sgold_l1_compare.py` compares 903 functions of S65v58's radio code (addresses and names in
`sgold_l1_functions.txt`) with another fullflash, instruction by instruction without addresses.

| Stock | Same | Chip | What differs |
|---|---|---|---|
| CX65v50, C65v56, M65v58, SL65v53, SK65v50 | 881-883 | HD155155 or PMB6270 | compiler's choices; nothing in windows, words or rules |
| CX70v56 | 884 | HD155155 or PMB6270 | the same |
| C72v22 | 851 | HD155155 or PMB6270 | as the CX75, in the codec code |
| CX75v13, CX75v25, M75v25 | 849 | HD155155 | AMR's records moved by six bytes, one more version of the DSP stream |
| S66v34 | 848 | HD155155 | 31 functions of 4 to 28 instructions not found: too short to tell apart |
| C75v24, ME75v22, CF75v23 | 791 | HD155165BP | the chip's driver, gain rule and windows (above) |

The tables of the transceivers (gain steps, init telegrams) are byte for byte the same within each chip's
group. So one layer 1 serves every phone, with three sets of windows and telegrams.

## Differences in FW89

- The DSP runs the S66v34 stock's stream on every phone. The other stocks load one of 3941 or 4801 words;
  the commands and words above are what all of them take.
- Both banks use RF triggers 30 and 31 for the ramps, as on the EL71; the stock has a second pair for bank 1.
