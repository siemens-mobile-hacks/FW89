# GSM layer 1 on SGOLD

What the stocks of the SGOLD phones do with the radio, against the EL71's layer 1
([gsm-l1-dsp.md](gsm-l1-dsp.md), [gsm-l1.md](gsm-l1.md)), and what FW89 does on them:
[below](#fw89s-layer-1).

Facts 1–10 come from a trace of the CX70v56 stock with `siemens-cx70`, virtual SIM, `--gsm cell`,
`--trace-io DSP,TPU --trace-time`, on a board with the PMB6270 transceiver. That stock kept the cell
but didn't register. With the emulator of 2026-12-26 the stocks of three phones do: S65v58
(HD155155), CX70v56 (PMB6270) and C75v24 (HD155165BP) each answer `+CREG: 0,1`, `+CGREG: 0,1` and
get an address, so their transmit side is traced too ([below](#the-dsps-words-and-commands)).

| # | Fact | Confidence |
|---|---|---|
| 1 | The PMB8875's TPU and DSP registers have the PMB8876's names, offsets and bits (the bsp's generated headers compare equal). The stock runs the same frame: 10000 ticks, GSMCLK 1 and 4, two event banks from RAM words 0 and FF, RF slots of four words. | verified |
| 2 | The command pipe is the EL71's: pipe 0 at shared word 05, COM flag 0, the word answered with -ID. | verified |
| 3 | The commands have the EL71's numbers: 1 FC_INIT, 2 MODU_INIT, 3 and 4 IQ_SWAP, 5 DEC_INIT (13 times at the start), 7 CCH_RX, 12, 13 BB_OFF, 14 IDLE. The set-up is at 0.4765-0.4782 s. MODU_INIT has IAMP = QAMP = 00FA (EL71 DC), DUMMY 15. 32 and 33 at the start (000A E680 / E680 000A) are not the EL71's. RF_ADAPT (67) isn't sent. | verified; 32, 33 unknown |
| 4 | A search is BB_OFF, FC_INIT `0000 0073 0023`, the SCH a frame after the FCCH, and when that isn't decoded `0000 007D 0023` in the frame of its result: the EL71's rule ([gsm-l1.md](gsm-l1.md) fact 33), with the same steps and limits (S65v58 A133ADFE: the FCCH's quality − 7, or 11 lower without one, 6F to 7D). A search that starts inside an FCCH finds the cut burst with a quality near 73 and goes on with 6F. The first BCCH block after a search is CCH_RX `FFFF 0000 0002 0000 0000 0001 0001`; all later ones have 0007 as the fourth, as on the EL71. | verified |
| 5 | FCCH result: words 59-5D, the EL71's (status 2 = found, start, quality, RMS, frequency offset). | verified |
| 6 | The later words lie 18 (hex) below the EL71's: monitor index A7 (EL71 BF) and results A8-AF (C0-C7), the block status C2 (DA) and its 23 bytes in C3-CE (DB-E6). A scan writes 4 to A7 and reads AC-AF; a read result is written back with bit 15 set. | verified |
| 7 | SCH result: words 68-6B (metric, status 0 = decoded, data low, data high), 8 below the EL71's 70-73. | verified: FW89 decodes the cell with them |
| 8 | The RF chip is a SMARTi SD (PMB6270 in hwdb and the emulator), not the EL71's HD155153NP: 24-bit telegrams with the register in bits 3:0; the channel is a 23-bit fraction and an integer of 26 MHz in two telegrams, divided by 4 (low bands) or 2. The service manual names an HD155155 for the C65 family; both are fitted ([below](#the-two-transceivers)). The frequency word is rounded down (847 channels). | verified (emulated) |
| 9 | The windows, TGER masks and the CORRECTION after the SCH (E8A) are the EL71's; only the RF strobes differ: channel at 66 and 7C, RXON 13A, gain 188, the strobe at 256, power off (0048B2) at the end. | verified |
| 10 | RF supplies: SUPPLY_VOLTAGE_3 = 00, SUPPLY_ENABLE_3 = 21 then 23, GPIO 50 (PM_RF2_EN) high about 100 ms later ([Supplies](#supplies)); pins 43, 45, 46, 51 and 56 on their first alternate function. | verified |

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
- RF supplies: [below](#supplies).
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

The strobe is high for the Hitachi chips (RFCON1 = 1) and low for the PMB6270 (0). The stocks write that
register again in the frame of the first RF initialisation after every rest, deep sleep or not (S66v34 A137B814
in 250 of 250, S65v58 16 of 16, CX70v56 23 of 23, C75v24 255 of 255); an initialisation in a frame with the
DSP's group on has none. FW89 writes it with every RF initialisation.

### Channel telegrams

The HD155155's are the EL71's, receive and transmit, with TX_OFFSET on E-GSM 975-1023, DCS 662-885 and
GSM 850 205-213; the HD155165BP's are the same with the S68's ranges ([board-s68.md](board-s68.md)
fact 75): GSM 900 0-5 and 975-1023, all of DCS, PCS 552-570, 652-670 and 752-770, none of GSM 850. For
GSM 850 all SGOLD stocks (and the S68's) have band code 1, GSM 900's, where the EL71, S75, SL75, C81
and M81 have 0. Compared over the whole tables of the fourteen SGOLD stocks, receive and transmit (S66v34
GSM 850: receive A0B01699, transmit A12C6F90; S65v58 A13F9878, A13FA3DC). The PMB6270 takes the frequency at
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
| ramp down (31), access or normal | C1 1372, 1552 | C1 1372, 1552 | S1 1376, 1556 |
| C1 T0 T2 T3 | 13BC, 159C | the same | 13B4, 1594 |
| C1 T8 | 13BE, 159E | the same | 13CA, 15AA |
| C1 end telegram | 13CA, 15AA with TXOFF | the same | 13B8, 1598 |
| C1 TXOFF | 13CA, 15AA | the same | 13C0, 15A0 |
| C1 CODON off | 13CC, 15AC | the same | 13C2, 15A2 |

A burst stands between two ADVANCE events, the timing advance and 0, as the EL71's
([gsm-l1.md](gsm-l1.md) fact 29).

### The dummy bits

MODU_INIT's sixth parameter is the number of bits the DSP's modulator sends in front of a burst. The older
stocks have 15 (hex) in the code (S65v58 A13419AA). The C72, CX75, M75, C75, ME75 and CF75 ask the
transceiver's driver (CX75v25 A0AA25A4, C72v22 A1246304), whose set-up writes it into its description. It has
not run at the first MODU_INIT, which therefore has 0. With the PMB6270 and the HD155165BP it is 15 too. With
the **HD155155 it is 2C** (CX75v25 A0B29084; CX75v13, M75v25 and C72v22 the same): 23 bits more. In exchange
CODON is 23 bits of 8 ticks earlier, at F4A instead of 1002, so the burst itself doesn't move, and TXON is at
F50 instead of F38, after the auxiliary telegram. So the modulator runs before the transmitter is on. This is
so in all their transmit programs (6, 7, 15, 17 and 22 below). The board data has it as `rf_dummy_by_driver`.

### The drivers' programs

A driver's set-up (the PMB6270's S65v58 A135B0B2, the Hitachi's A135AAB0, from the table below) fills a
description in RAM: the dummy bits at +5E, at +48 the address of 26 pointers. Each points to a word count,
flags and the address of a program, three halfwords an event, both banks one after the other. Among them:

| Program | Window |
|---|---|
| 0, 1 | the init telegrams, the scan for the FCCH |
| 2, 3 | the FCCH and the SCH |
| 4, 13, 21 | receives |
| 6, 7 | a normal burst, an access burst |
| 8, 9, 10, 19 | the serving monitor, four places |
| 11, 12 | neighbour monitors of the camp, a scan's |
| 15 to 18 | uplink bursts 9C8 later, the packet channel's place, in parts |
| 20 | the interference measurement |
| 22 | a normal burst again, with groups of its own; when it is used is not known |

`tools/re/sgold_l1_programs.py` compares them between stocks. The PMB6270's 26 are the same in all 16. The
Hitachi's are the same within three groups: the HD155155's older ones, the HD155155's with more dummy bits
(above), and the HD155165BP's, where the ME75v22 differs from the C75v24 and CF75v23 in one event: the FCCH's
receive ends at 516 without the end telegram there. That event's group is not enabled (C75v24 trace), so
it makes no difference. CX75v13 and v25 have the same.
`sgold_gsm.test_l1_programs` compares FW89's burst, access burst, neighbour monitors and interference
measurement with the programs of every phone that has a dump, with both of its transceivers.

### Signalling channels

No uplink block of an SDCCH stays empty from the SABM to the release (traces of S65v58, S66v34, C75v24 and
CX70v56, location update and call set-up; the EL71v45's stock sends its CCH_TX as often): with nothing from
layer 2 the block is LAPDm's fill frame, 01 03 01 and 2B to the end, and every SACCH block carries a
measurement report behind the power level and the timing advance. That is one block of the channel in every
51 frames and one of its SACCH in every 102: at most 8 bursts in 26 frames, 4 without a pause. In a call the
SACCH goes out in every period too. FW89 does the same; where its layer 3 has no new report it repeats the
last one.

### Calls

A full-rate call's idle frame has no receive, no burst and no monitor, and the frame before it has no
monitor. Of the idle frames in the traces none had a window but a neighbour's search: 236 of S65v58, 395 of
S66v34, 211 of C75v24, 180 of CX70v56. The EL71's stock sends in that frame ([gsm-l1.md](gsm-l1.md)
fact 23), so this is a value of the chip (`L1_IDLE_FRAME_EMPTY`).

The search for a neighbour in the idle frames is the EL71's code (S65v58: A13503D0 starts it, A135003C,
A135005C and A1350078 step it, A134FBEE judges the FCCH, A134FC70 the SCH). The idle frame starts 1946
ticks early: 4458 - 15AE - 10000, where the EL71 has 15AC and so 1948. The table with 15AE (S65v58 A87AB16C)
is the same in all 16 stocks. In the emulator's network each phone hears its own cell only, so no search
there finds a neighbour.

On the HD155155 all monitors of a call, those of neighbours too, have the serving monitor's MODE 3; a scan's
have the receive's 0 (S65v58, S66v34).

### Supplies

The PMIC's VRF1 and VRF2 come on in turn at the radio's start and stay on: RF_VOLTAGE (0B), RF_ENABLE (08),
0B, 08. The stocks change bits of a copy in RAM and write the whole byte, so VRF3's setting, which the phone's
start wrote, is in all four. Traced on all 16 stocks (on the M65 and M75, whose dumps have no start marker at
A008003C, with the marker added to a copy):

| Phones | At the phone's start | The radio's start |
|---|---|---|
| S65, SP65, S66, SK65, CX75, M75 | 0B = 11, 08 = 00: VRF3 2.7 V, switched by its pin | 12, 01, 1A, 03 |
| the others, a Hitachi chip | 0B = 01, 08 = 20: VRF3 1.8 V, switched by 08, off | 02, 21, 0A, 23 |
| the others, the PMB6270 (CX70, C72 in the emulator) | the same | 00, 21, 00, 23 |

The second supply is GPIO 50 (PM_RF2_EN), low from the port manager's set-up (0500). The rest is the
transceiver's driver:

| Chip | GPIO 50 | Seen in |
|---|---|---|
| HD155155 | low, always: its set-up (S65v58 A135AD1E) calls `rf_disable_secondary_supply` (A13413EE), nothing else in the driver touches it | code; S65, S66, SP65, SK65, SL65, CX65, C65, C6V, M65, CX75, M75 |
| HD155165BP | high from its set-up on, before the PMIC's writes, always | C75, ME75, CF75 |
| PMB6270 | high in its init (S65v58 A135B324, `rf_enable_secondary_supply` A13413DE), low in its power-off (A135B33C) | code; CX70, C72 |

So the PMB6270's goes off in every rest. In a camp without a pause (CX70v56): low in the interrupt after the
block's last window, high 251 frames later in the interrupt that writes the init telegrams, the block's first
window a frame after them. The Hitachi drivers' power-off (A135ADF2) switches off the analogue part of the
ADC only, as the PMB6270's does too (A1341316).

FW89 does the same with the EL71's timing (`l1_rf_power()`): high one frame earlier than the stock, so that
the supply has a frame to settle before the telegrams.

The pins are the same in the 14 stocks compared, from the table each gives its port manager (S65v58
A13CA0DC, C75v24 A0C49C4C, CX75v25 A0CF9EDC, S66v34 A0CB6FE4): 43, 45, 46, 51 and 56 = 0010 (first
alternate function), 50 = 0500 (output, low until the radio starts), 48 = 0100 (input: the channel
correction's choice, below).

### Which chip

Every stock has two drivers, the PMB6270's and one Hitachi chip's (table S65v58 A13CA120, CX70v56
A131B560, C75v24 A0C49C90, S66v34 A0AF70D8), and takes the first when the strap HW_DET_RF_TYPE (GPIO 71)
is high: `hwid_init` (S65v58 A125352C, the same 24 instructions in 13 stocks; the S66's is A140BE80,
[sgold-hwid.md](sgold-hwid.md) fact 4). The Hitachi chip is the HD155165BP on the C75, ME75 and CF75 and the
HD155155 on the others; that is the board table's `rf_hd155165`. The band strap (GPIO 72) is only
handed out on request, layer 1 doesn't read it. The PMB6270's driver would take telegrams from EELITE 54
version 55 (hex) (A135B2D0); none of the 14 dumps has that block.

## On a physical CX70

A receive-only scan by an earlier FW89 build on the owner's CX70 (strap 0, HD155155), with the S66
stream on the DSP:

- Five of the twelve strongest carriers (levels 126 to 182) gave an FCCH and an SCH with a good CRC,
  FCCH quality 146 on all five, offset words -25 to -178. The other seven had a quality of 117 to 127
  with offsets of thousands, or no FCCH: most likely false detections on traffic carriers.
- Three cells of three operators were read, 48 of 48 BCCH blocks good, with system information 1, 2,
  3, 4 and 13 on each. Not every try succeeds: a carrier at level 172 to 175 gave no FCCH at all.
- The AFC start value matters. At 3AA2 the first carrier's offset word was 3153 and its SCH failed; at
  3D5E all five decoded; 37E6 gave 6530. The word moves by about -4.8 a step. The phone's own value
  comes from its [crystal block](#the-crystal), which that scan didn't read.

Nothing has run on a phone with the PMB6270 or the HD155165BP, and no phone has transmitted yet.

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
- The PTCCH's block: status 10D (0 or 1: good), then its octets, two a word [24D].
- DEC_INIT's profiles are the EL71's but for the end of two: 3, 0 is 1164 1164 12B4 1164 and 3, 1 ends with
  1164.
- The order of the set-up: the profiles, MODU_INIT, command 12, with the PMB6270 33, IDLE, 32 and IDLE, then
  the I/Q swaps 3 and 4 = 1, MODU_INIT with the swap, IDLE. The first MODU_INIT of some
  stocks has 0 for the 15 (hex) ([above](#the-dummy-bits)).
  MODU_INIT goes out again after the search.
- The stock writes no buffer offsets at the start of a packet channel (EL71 42A), and there is no
  counterpart of the EL71's receive reference (57A) or of RF_ADAPT (67).
- A full-rate call starts as on the EL71: after BB_OFF, with the FACCH block set to the fill octets
  (104-10F = 0301 2B01 2B2B …) and 171 and 172 cleared, TCH_26 goes out as `0001 FFFF tsc 0003 tn 0004` and
  six zeros. S65v58, S66v34, SK65v50, CX75v25 and C75v24 send the same words (traces on the Osmocom network).
- Every command goes through pipe 0, word 5, with the EL71's numbers. TCH and PDCH take the EL71's
  parameters. CIPH_KEY is on pipe 0 (EL71: pipe 2). MODU_INIT has seven parameters: I, Q, then words
  8, 9, 10 of EELITE 65, the [dummy bits](#the-dummy-bits) and the IQ swap (dsp_modu_init_for_band A13401E2).
- Command 12 is `0 0599 1 0010 0` with an HD155155 and `0 0333 1 0018 0` with a PMB6270.

### Packet channel on S66

S66v34 writes command 11 to pipe 0 at F600100A (word 5) in A13B3A8A. At A10434DC it loads
the first uplink state flag (USF) with 8 for the call at A10434E0. Another call at A1043614
uses the four USFs at offsets 18, 1A, 1C and 1E hex in a 24 hex byte profile. The test at
A10435B6–A10435B8 precedes those loads. The separate slot codes at offset 14 hex go to
F6001206 + 2 × n (word 103 hex + n) through A13B3B9C.

In two `sgold-rf-s66-850` runs on channel 190, FW89 and stock had the same two packet burst
patterns. Only FW89 sent the additional command 11 with USF 8 and three unused slots.
The call sites establish that stock uses 8. They do not establish whether stock reprograms
an active channel when the uplink grant ends and downlink traffic continues.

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
channel's correction (a sign and three bits; the high nibble while GPIO 48 is high). A profile's
byte is an index into the band's DAC table. The differences:

- The thresholds are in the code, not in EELITE 15. They run through the EL71's monitor (base, width,
  hysteresis): battery 3300, 300, 50 mV; temperature 248.0 K, 35.0 K, 1.0 K for the Hitachi chips
  (states change at 10 and 45 degrees C). With both bits set the shift is 3 x battery + temperature.
- The channel's correction (EELITE 297) replaces the rising ramp's last value and the falling one's first
  (S65v58 A133FFB6; the same code in all fourteen stocks). The EL71 replaces the rising one's only
  (A0A727E4). Seen in the traces wherever a channel has a correction: C75v24 PCS 560, CX70v56 GSM 900 30.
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
  group is range 1's (low noise amplifier on), the second range 0's. An
  entry's correction holds from the ARFCN of the entry before (the first from the band's start) to its own,
  0 in the band's last entry. It starts with value x 256 and adds the slope for each channel; bits 17:10
  of the sum are the correction, in 1/8 dB. The ARFCNs are the stock's own numbers: 65-E0 for 1-124,
  12D-1DA for 975-1023, 0-124, 1F5-2B6 for 955-1023, 0-124 (GSM 900), 2BD-432 DCS, 44D-577 PCS, 579-5F4
  GSM 850 (table A13CA474).

The level's reference is 225 (900 / 4), and power is in -dBm x 8, 0-1000.

**Type 1** (A135BB8C). Gain state: step in bits 5:0 (0-40, 2 dB each), range in bit 7, the residual
in bits 15:8 (1/64 dB). With T[step] = 16 step + row[step], R[range] = offset + correction:

- power = T + R - 2 (level - 225) + the band's offset.
- d = 2 (level - 225); residual -= d x share, the share by what the reading is for:

  | Reading | Share of d, 1/8 the least |
  |---|---|
  | a neighbour in the idle camp (A135B4EC) | 1/4; from 36 on 1/2, from 48 on whole |
  | a neighbour beside a channel (A137C28E) | 1/8; from 36 on 1/4, from 48 on 1/2, from 60 on whole |
  | a scan (A135BF5C) | the idle camp's; from the third pass on 1/2 at the most, from the fourth 1/4 |
  | the mean of a carrier's bursts (A135B9B0) | d x weight / 16, the weight below |

- The mean's weight has three levels, 1 at the start of a carrier: 16, 17, 18 for d below 40; 17, 17, 19
  below 96; 18, 18, 19 below 144; 18, 19, 20 above. From 144 on the level rises; it falls after 255, 4
  and 2 means at the levels 0, 1 and 2. The stocks for the HD155165BP (C75v24 A0A84818) take d whole.
- A scan's reading counts for its channel while d is below 96 in the first two passes, 256 after them
  (type 2: always).
- Range 1 when 8 (T + R) + residual is above 8 (R[1] + threshold), else range 0. The threshold is
  the group's first four words (now range 1) or second four (now range 0), one a band, less range
  1's offset when flag 0 is clear. Then the step moves by the rounded rest / 2 dB (0-40), and the
  residual is kept within 127.
- The start: step 20 in range 1 (telegram 00CA).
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
  The step is then moved by (c + R + K + T) / 8, K the range's offset less W (0 with the flag clear), and
  kept within 0-13. The mean of a carrier's bursts takes 24, 20 or 16 sixteenths of that, one level less
  after 2 and then 1 means (the table at CX70v56 A13273D8).
- T: the steps are 1 dB apart, from -6 dB (step 0) to 7 dB. The start: step 6 with bit 7.
- Telegram, three bytes: 000804, with 2000 for bit 6, 0010 for bit 7 and the step's word: 20 x step up to
  step 7, 20 x (step + 2) from step 8 on.

### The gain rule on the HD155165BP

C75v24's rule (A0A8493C, start A0A847E2, power A0A84AAA) is type 1's: the same blocks, reference and
arithmetic, with FRONT_END 0400 for range 0 on all four bands, and the mean taken whole.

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
| CX70v56, SP65 | 884 | HD155155 or PMB6270; SP65 HD155155 | the same |
| C6V | 881 | HD155155 or PMB6270 | as the C65, but for the in-band rate changes of AMR (`l1_ratscch_handle_request` A137574A is 95 % the same at A13C85EE, `l1_ratscch_classify_message` A13756E2 not found) |
| C72v22 | 851 | HD155155 or PMB6270 | as the CX75, in the codec code; the [dummy bits](#the-dummy-bits) |
| CX75v13, CX75v25, M75v25 | 849 | HD155155 | AMR's records moved by six bytes, one more version of the DSP stream; the [dummy bits](#the-dummy-bits) |
| S66v34 | 848 | HD155155 | 31 functions of 4 to 28 instructions not found: too short to tell apart |
| C75v24, ME75v22, CF75v23 | 791 | HD155165BP | the chip's driver, gain rule and windows (above) |

The tables of the transceivers (gain steps, init telegrams) are byte for byte the same within each chip's
group. So one layer 1 serves every phone, with three sets of windows and telegrams.

## Which phone is calibrated for which chip

From EELITE 285, 300-303 of the stocks in hand (`test_l1_sgold_dumps` prints it for any fullflash):

| Phones | Calibrated for |
|---|---|
| C65, C6V, C72, CX65, CX70, M65 | HD155155 and PMB6270 |
| SL65 | HD155155, some also PMB6270 |
| S65, S66, SP65, SK65, CX75, M75 | HD155155 only |
| C75, ME75 | HD155165BP and PMB6270 |
| CF75 | HD155165BP only |

The S66 has channel corrections and power tables for GSM 850, DCS 1800 and PCS 1900, the others for
GSM 900, DCS 1800 and PCS 1900.

## FW89's layer 1

SieGSM's layer 1 (`third_party/siegsm/platform/gsm-l1`) with its files for this chip in `sgold/`, over
`hal/src/rf/rf_sgold.c` (the three transceivers), `hal/src/tpu/tpu.c`, `platform/dsp/sgold_l1.c` (the
command pipe) and `platform/gsm/siegsm_l1hw_sgold.c`. Everything above it is shared with SGOLD2
([../gsm.md](../gsm.md)). The transceiver is told apart at every start of the radio by its strap and the
board's `rf_hd155165`; the log names it (`telephony: rf ...`).

`tools/re/sgold_l1_trace.py STOCK FW89` compares what two firmwares write to the timing unit, the
transceiver, the DSP and the ramp RAM, from two emulator traces.

### FW89 against the stocks

`test/emu/sgold_rf_test.py` starts the stock and FW89 on the emulator's built-in cell and compares, with
`tools/re/sgold_l1_trace.py`, what they write until both are registered and back in idle: the radio
set-up, the strobe's level, every window program (search, scan, receive, serving monitor, access burst, normal burst), every
telegram, the power ramps, the DSP's set-up commands in their order, all later commands, the timing unit's
registers and the AFC's start value. Telegrams of all channels of a scan are in it. It also compares how long
the DSP's clock runs in the last 10 s, camped, and counts commands sent while it stands
([sgold-s66-dsp.md](sgold-s66-dsp.md#the-dsps-clock)); neither firmware may have one.
Both run without an accessory, so both sleep between their paging blocks, and the share of the last 10 s in
deep sleep is compared too ([../sleep.md](../sleep.md#the-sgold-phones)).

| Phone | Stock | Transceiver in the emulator | Compared with its own stock in a trace |
|---|---|---|---|
| S66 | v34 | HD155155 | registration, idle and the packet channel; DCS 512, GSM 850 190, PCS 700; a call |
| S65 | v58 | HD155155 | registration, idle; DCS 512, GSM 900 30, E-GSM 1000, PCS 600; a call |
| CX70 | v56 | PMB6270 | registration, idle; DCS 512, GSM 900 30, PCS 600; a call |
| C75 | v24 | HD155165BP | registration, idle; DCS 512, GSM 900 3, PCS 560; a call |
| CX75 | v25 | HD155155, more dummy bits | registration, idle |
| C72 | v22 | PMB6270 | registration, idle |
| ME75, CF75 | v22, v23 | HD155165BP | registration, idle |
| CX65, C65, C6V, SK65, SL65, SP65 | v50, v56, –, v50, v53, – | HD155155 | registration, idle |
| M65, M75 | v58, v25 | – | none: these dumps' stocks don't start in the emulator; the code and all TPU programs only |

Not proven on these phones, and taken from what is compared above: a call on the CX75 and M75 with their own
burst timing (from the driver's programs), and on every phone calibrated for two transceivers the one the
emulator doesn't have (its programs and telegrams from the phones that show it).

What is left are the differences below; the tool names each. Of two things the tool only says that they
differ: the gain telegrams, which follow the level (`platform.test_l1_sgold_cal` checks the rule), and the
packet channel's program (below). Only the S66's stock used the packet channel in these runs: its DSP
commands are the same as FW89's. On the PMB6270 and the HD155165BP FW89's packet channel works in the
emulator but has not been compared.

**A call.** `test/emu/sgold_gsmnet_rf.py` does the same on the Osmocom network of two cells: registration,
a call to 1001, 40 s of talk in which the network turns the power down, the end, idle. On top of the above it
compares the frames in which the phone sends, the ramp of each power level, and the supplies, clocks and pins
of the radio from the start over the call to idle. S66v34 and S65v58 (HD155155), CX70v56 (PMB6270) and C75v24
(HD155165BP): no difference without a reason in the tool's list, no burst in the idle frame of the call's
multiframe in either firmware, no transmit window outside the channel's frames. The network needs a host that
keeps up: on a loaded one the traced emulator falls behind the base station's clock, which then ends the cell
("No more clock from transceiver", [../emu-gaps/2026-12-16-gsm-trx-clock-skew.md](../emu-gaps/2026-12-16-gsm-trx-clock-skew.md)),
or drops its bursts from some frame on, and a run is repeated until one gets through.

**Not compared**, on any phone: a handover, half rate, hopping, a timing advance other than 0. The emulator's
transceiver is a model: what a real one sends has not been measured.

The windows a run doesn't show are checked by `platform.test_l1_sgold_radio` against the stocks' ticks:
the neighbour monitors and the packet channel's interference measurement. The packet channel's own
program in the stock (S66v34 trace) is a call's with room for several slots:

| | the stock | FW89 |
|---|---|---|
| receive | 256, groups 18 and 19 | the same tick, group 10 |
| uplink | every event 9C8 later, inside an ADVANCE of -9C4 | the call's ticks |
| serving monitor | 23A0 | 1EBE |

9C8 is 313 bits, two timeslots of 157 and 156 whole bits, 9C4 the 312.5 of two mean ones: the stock's
packet uplink goes out half a bit later than a call's. The network's timing advance takes that in.

### Differences

- A phone whose stream the build didn't have runs the S66v34's ([sgold-s66-dsp.md](sgold-s66-dsp.md), "The
  streams of the stocks"); the commands and words above are what all of them take.
- Both banks use RF triggers 30 and 31 for the ramps, as on the EL71; the stock has a second pair for bank 1.
- An access burst stands between two ADVANCE events of 0; the stock's has none.
- Without neighbours the stock's three neighbour monitors of a frame measure the serving cell again; FW89
  leaves them out.
- The stock samples the battery and the temperature with the timing unit in idle frames (T12, ADC and GP0
  events of group 15); FW89 reads them with the ADC driver.
- One burst in each period of a signalling channel's SACCH goes out without the channel's correction
  (above) on phones that have one at that level: SK65v50, SL65v53, DCS 512 (0x262 for 0x276 on the SK65);
  S66v34, GSM 850 190 (0x3B9 for 0x3EF, one burst of 12).
  The stock writes the whole ramp again when it sets the power level (A134049E), and the correction only
  with a later burst. FW89's ramp always has the correction.
- The first BCCH block after a search is read with the parameters of the later ones.
- A scan's third pass takes at most a quarter of what the gain is off.
- The loop starts a mode without the stock's extra step for the start-up state; an interval without any word
  makes no update; what the crystal learns is not written, and the predictor for bad stretches of a traffic
  channel (EELITE 64) is left out: the last correction stays.
