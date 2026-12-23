# GSM layer 1 on SGOLD (CX70)

What the CX70v56 stock does on the emulator's built-in cell, against the EL71's layer 1
([gsm-l1-dsp.md](gsm-l1-dsp.md), [gsm-l1.md](gsm-l1.md)), and what FW89's receive-only scan has
shown on a phone: the base for a port of SieGSM's layer 1.

Facts 1–10 come from a trace with `siemens-cx70`, virtual SIM, `--gsm cell`,
`--trace-io DSP,TPU --trace-time`, on a board with the PMB6270 transceiver. The stock kept the cell
for 40 s (`+CSQ: 31,0`) but `+CREG?` still answered `0,0`; registration wasn't traced.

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

## The BCCH

From the stock's trace (HD155155): after the SCH is read one frame lasts 3F8E ticks, and the
interrupt that ends it is in frame SCH + 2. A window published in frame n runs in n + 1. The receive
is channel A2, 000602 at F0, gain 126, RXON 13A, EQON 256, off at 75A and 75C (PMB6270: 66, 7C,
188). CCH_RX goes out in the frame before the block's first (`FFFF tsc 2 7 0 1 1`, tsc the colour
code), and the block is read one frame after its last: C2 low nibble 0, then 23 bytes.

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

## Transmitting

FW89 has no transmit code for these chips.

### The stock's transmit templates

CX70v56, 16-bit triples (operation and group, tick, triggers) as the EL71's
([gsm-l1.md](gsm-l1.md) fact 28); S sets, C clears, then group, tick and triggers. Read from the
dump, not traced:

- Normal burst, A1334FEC (first part): S1 FE0 440 (CODON), S1 FE6 200 (TXON), S15 FEE 800 (ADC), S1 1036
  1000 (T_OUT0), S1 107C slot 10, S1 107E 30 (ramp up), S2 10B4 4000 (T_OUT2), S3 10B4 8000 (T_OUT3),
  S1 132A 800.
- Access burst, A1335118: the same to 10B4 without the ADC, then S26 1374 34, S1 1376 31 (ramp down), C1
  13B4 D000 (T_OUT0, 2, 3), C1 13B8 slot 14, C1 13C0 240 (TXON), C1 13C2 480 (CODON).
- Copies with slots 24 and 28 and triggers 38, 39 and 3C (A1335082, A1335184) are the other bank's.
  More tables follow to A1336F16; which belong to which transceiver isn't known.

A physical CX70's dump reads the BCCH in the emulator but never sends a RACH in 75 s ("network
search"), so there is no transmit trace.

### SieGSM's layer 1 on this chip

Its hardware port (siegsm/port/l1hw.h) can carry the differences: the shared words from the monitors
on lie 18 (hex) lower, RXON comes 84 ticks earlier, the channel telegram 66 later and the gain 3C
later than the EL71's, and HD_AUX goes 4E after the channel.
