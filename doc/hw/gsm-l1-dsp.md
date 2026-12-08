# GSM layer 1: DSP interface

## Summary

The DSP does the signal processing: FCCH search, SCH and normal-burst equalising, channel decoding
and encoding, power monitors, A5 ciphering and the GSM modulator. It runs the stock startup stream,
which FW89 loads from the stock region ([dsp-boot.md](dsp-boot.md), D12, D29). The ARM side:

- sends commands on pipe 0, with ciphering keys on pipe 2;
- sets per-burst parameters in fixed shared-RAM words;
- reads results from other fixed words, each frame.

The TPU's decoder signals (FCON, SCON, EQON, MONON, RXON, TXON, CODON, FRAME; [gsm-l1.md](gsm-l1.md)
fact 5) tell the DSP when a burst is on the air. The commands only set the mode.

Shared word *n* is at ARM address 0xF6001000 + 2n (D:D000 + n; [dsp-memory-map.md](dsp-memory-map.md)).
Trace names are defined in [gsm-l1.md](gsm-l1.md#summary).

## Facts

### Commands

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | Pipe protocol: pipe 0 starts at word 0x05, pipe 1 at 0x21, pipe 2 at 0x3D. The ARM writes the command and parameters, sets COM flag 0/1/2 (COM_SET 0xF600001C) and pulses SCU_DSP_INT line 0/1/2. The DSP replaces the command word with −ID on acceptance (0 on rejection) and clears the flag. CCH_RX, CCH_TX, TCH_26 and PDCH take effect at the next frame; the other commands at once. | el71, s75 | bsp `rom/dsp/0801.md` ("Runtime command pipes"); T-EL71-IDLE | verified |
| 2 | GSM command IDs: 1 FC_INIT (MODE, THRSH, HYST), 2 MODU_INIT (IOFFS, QOFFS, IAMP, QAMP, GMSK_FREQ, DUMMY, IQ_SETUP, UNK7, UNK8), 3 IQ_SWAP_1, 4 IQ_SWAP_2 (SWITCH), 5 DEC_INIT, 6 CIPH_KEY (SWITCH, CIPH, SS, CKEY0–7), 7 CCH_RX (CIPH, TSC, EARLY, UNK3–6), 8 CCH_TX (CIPH, TSC), 9 TCH_26 (CHT, CIPH, TSC, INIT, PAR1–8), 10 LOOP, 11 PDCH (TSC, MODE), 12 BB_TIMESLOT_CONFIG, 13 BB_OFF, 14 IDLE, 29 PDCH_OFF, 30 DTX_ON, 67 RF_ADAPT (BB_NB_FILTER_SWITCH, BB_ADAPT_THRES, SMARTIPATCH, BB_CTRL, UPDATE, PAR0–12). | el71, s75 | bsp `rom/dsp/0801.md` | from stock code |
| 3 | Stock GSM set-up after BRANCH, all on pipe 0. EL71 (1.257–1.262 s): 13 × DEC_INIT (Ghidra `dsp_channel_decoder_init_profiles` A0A748C8), MODU_INIT, RF_ADAPT `0000 0599 0001 0010 0000` (pipe word 0x18 = parameter 18 also written, by A0A74D6C), word 0x57A = 0xC000 (A0A75FC6), IDLE, IQ_SWAP_1 = 1, IQ_SWAP_2 = 1, MODU_INIT again with IQ_SETUP = 1, IDLE. S75 sends the same sequence at 1.096–1.099 s. MODU_INIT's IOFFS, QOFFS and UNK8 differ between the two phones (IAMP = QAMP = 220, DUMMY = 21 on both): per-phone calibration, values not recorded. | el71, s75 | T-EL71-IDLE, T-S75-IDLE (`tmp/l1trace.py cmd`) | verified |
| 4 | FW89's test sends MODU_INIT (IOFFS, QOFFS and UNK8 0, IAMP = QAMP = 220, DUMMY 21), RF_ADAPT as fact 3, word 0x57A = 0xC000, IDLE, IQ_SWAP_1/2 = 1, MODU_INIT with IQ_SETUP = 1, IDLE, and no DEC_INIT. All are acknowledged, and FCCH and SCH work in the emulator. | el71, s75 | gsm-sync test 6 | verified |
| 5 | FC_INIT parameters: the stock sends `0000 0073 0023` (MODE 0, THRSH 0x73, HYST 0x23) after BB_OFF (6.976 s), in the frame the FCCH window starts (7.0131 s). The S75 sends it twice (`0000 0073 0023`, then `0000 007D 0023`). The bsp's first search uses MODE 1 with HYST 0x21, which no stock trace shows. | el71, s75 | T-EL71-IDLE, T-S75-IDLE; bsp `gsm-l1.c:1055-1069` | verified |
| 6 | CCH_RX (wrapper `dsp_start_cch_rx` A0A74EAC): the stock first writes words 2–4 from layer-1 state. Then CIPH (0xFFFF = off), TSC, EARLY = 2, UNK3 (0 or 7), UNK4 = 0, then UNK5/UNK6 (low and high byte of a burst-type parameter). BCCH reads `FFFF 0000 0002 0007 0000 0001 0001` every 51 frames; paging `FFFF 0000 0002 0007 0000 0002 0003` every 102 frames (0.471 s), followed by BB_OFF and IDLE three frames later. CCH_TX `FFFF 0000` (CIPH, TSC) alternates with CCH_RX on the SDCCH (8.04–9.54 s). | el71, s75 | T-EL71-IDLE; Ghidra A0A74EAC | verified |
| 7 | TCH_26 (`dsp_start_tch26` A0A74FDC): words 2–4 as for CCH_RX. Words 0x18A–0x18B are cleared. CHT comes from a per-channel-mode table at A0C6B4B6 (values 0–12). For CHT 3 and 10 (the AMR types), word 0x241 = 1 and word 0x196 = a mode byte. Then CIPH = 0xFFFF, TSC, the constant 3, a parameter, the constant 4, a parameter, and for the AMR types two more. | el71 | Ghidra A0A74FDC | from stock code |
| 8 | PDCH (`dsp_start_pdch` A0B1FDEA, 8 arguments): TSC, MODE, 0, then six more words. Word 0x247 = 0xFFFF after the command. PDCH_OFF (29) is `dsp_stop_pdch` A0B1FE78; BB_TIMESLOT_CONFIG (12) is built by `dsp_configure_bb_timeslot_profile` A0B20370 ([0801.md](../../third_party/bsp/rom/dsp/0801.md) describes the record). | el71 | Ghidra A0B1FDEA; bsp `rom/dsp/0801.md` | from stock code |
| 9 | CIPH_KEY goes on **pipe 2** (word 0x3D, COM flag 2), not pipe 0 (`dsp_cipher_set_mode_and_key` A0A75264): SWITCH = 3 (mode and key), CIPH = mode + 1, SS = 0. Kc bytes 0–7 are packed as big-endian 16-bit words into CKEY3, CKEY2, CKEY1, CKEY0 (Kc[0..1] → CKEY3), and CKEY4–7 repeat CKEY0–3 (A5/3 uses all eight). Other forms: `dsp_cipher_set_mode` A0A7523E (mode only), `dsp_cipher_disable_and_set_key` A0A752C8. | el71 | Ghidra A0A75264 and its comment | from stock code |
| 10 | Ciphering is in two places. GSM A5/1, A5/2 and A5/3 run in the DSP's cipher unit (D:E100; bsp `unit/dsp/lle` cipher tests). GPRS GEA runs on the ARM side in the GPRSCU module (bsp `unit/gprscu/test.c`, GEA3 vectors). | el71, s75 | bsp tests | from stock code |
| 11 | Pipes 1 and 2 otherwise carry audio (commands 41–50, COM flags 0x0002/0x0004, from 3.36 s). COM flag 9 (0x0200) is the audio player's (every 20 ms during the start-up melody). Layer 1 itself uses pipe 0 only. | el71 | T-EL71-IDLE | verified |

### Shared-RAM buffers and results

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 12 | **FCCH result**: words 89 status (2 = found), 90 start (burst position, bits), 91 quality, 92 RMS, 93 frequency offset (signed). Ready when COM_STATUS bits 3 and 4 are clear. FW89's test writes sentinels (0xA500 + i) before FC_INIT, as the bsp does. In the stock read at 7.0639 s: status 2, start 0x2E15, quality 0x92. The stock subtracts 6 from word 90 before using it (`dsp_fc_get_start_adjusted` A0A754F4). It treats COM_STATUS bit 3 still set at that point as an error. | el71, s75 | T-EL71-IDLE (reads by A0A754E2–A0A755E4); Ghidra A0A754F4; bsp `gsm-l1.c:79-87`; gsm-sync | verified |
| 13 | **SCH result**: words 112 metric, 113 status (0 = decoded), 114–115 data (low, high), 103 equalizer position (signed). The stock reads them one frame after the SCH window, at 7.0676 s. It also reads words 99–106 and 0x70–0x73 in that block. The data bits: BSIC = bits 7:2; T1 = bit 23, bits 15:8, bits 1:0 (as T1 bit 0, bits 8:1, bits 10:9); T2 = bits 22:18; T3′ = bit 24 and bits 17:16 (as T3′ bit 0, bits 2:1). T3 = 10·T3′ + 1, FN = 51·26·T1 + 51·((T3 − T2) mod 26) + T3 (3GPP TS 45.002 3.3.2.2.1). | el71, s75 | T-EL71-IDLE; bsp `gsm-l1.c:89-95,1269-1277`; gsm-sync (BSIC 0, FN 633 = T1 0, T2 9, T3 21 on both phones; the emulator's BSIC is 0, `qemu/hw/gsm/gsm-bts.h:12`) | verified |
| 14 | **Power monitors**: word 191 is the index of the next result slot. The ARM sets it to 4 for a scan frame, and the DSP writes results to words 192 + index onwards (196–199 for four monitors). After reading, the ARM writes the word back with bit 15 set (stock A0A7456A; FW89 writes 0xFFFF). During idle the neighbour monitors use words 192–194: read-modify-write by A0B20754/A0B20770. Value encoding: [gsm-l1-rf.md](gsm-l1-rf.md) fact 12. | el71, s75 | T-EL71-IDLE; gsm-sync | verified |
| 15 | **Per-frame status block**: words 0x87–0xBE are copied from the DSP every frame in the TPU interrupt (`copy_from_gsm_ram` A0A766F4, LR A0984ED5). Word 0x8A is the received-burst level: 0xFF80 = invalid, otherwise value >> 2 keeping the sign. The ARM sets bit 15 after reading (A0A75982). Word 0x90 is written by A0A75A26 with (value & 0x3FFF) + 0x4000. | el71 | T-EL71-IDLE (`tmp/ranges.py`) | verified |
| 16 | **Downlink block**: word 0xDA holds the status. Bit 1 = bad block (CRC); the low nibble 4 or 8 is the block type, gated by COM_STATUS bit 5. The ARM rewrites the low nibble and keeps bits 7:4. Words 0xDB–0xE6 hold the decoded 23-byte block (12 words), read by A062C688 (LR A058C087). Word 0xD9 is read by A0A75AB2/A0A75ADA. | el71 | T-EL71-IDLE | verified |
| 17 | **Uplink block**: words 0xCD–0xD8, 12 words (23 bytes), copied in by A058C087 before CCH_TX. **RACH**: at 8.0813 s, words 0xC8–0xCC are written by A0A74F44 (called from A0BAE8EC, LR A0BAE955): 0xCB = 0x000D, 0xCC = 0, 0xC9 = 0, 0xCA = 0, 0xC8 = 1. The caller's state picks 0xC8 = 1 or 2 and 0xC9 = 0, 1 or 2 (inference: burst type and the training sequence of the access burst), and 0xCB = the access byte. | el71 | T-EL71-IDLE; Ghidra A0BAE8EC | from stock code |
| 18 | Word 0x57A carries a signed 14-bit value, written each frame by A0A75F66 from the AFC process (LR A0B231BB). 0x4000 means out of range. The stock writes 0xC000 at start-up, before the first IDLE. | el71 | T-EL71-IDLE; Ghidra A0A75F66 | verified |
| 19 | Words 0x57B–0x5DA are the audio player's PCM buffer (A06DFxxx), not layer 1. | el71 | T-EL71-IDLE | verified |
| 20 | In the emulator, the FCCH frequency result varies between runs within about ±15 (EL71 7 and 15, S75 −15 and 10 at AFC 0x4800). So does the SCH equalizer position (EL71 22–36, S75 20). One FC_INIT and one SCH attempt suffice. The SCH is decoded 46 ms after the FCCH search starts. | el71, s75 | gsm-sync | verified |
| 21 | **The access burst in the DSP's modulator buffer**: the DSP clears the request word 0xC8 at its next frame task (a request written 54 µs into a frame is cleared one frame later) and builds the burst at the CODON interrupt, in the modulator's buffer (DSP data 0xDC00–0xDD58, the ARM's words 0xC00–0xD58): 21 words of 0x0F, then the 88 access-burst bits one per word (the eight leading bits are written 0,0,1,1,1,0,1,0, not tail zeros; the sync sequence sits at words 29–69 and the 36 coded bits at 70–105), then 0x0F to word 0xD58. Bit 0 of a word is the symbol. The stock (8.09 s) and FW89's layer 1 produce the same words. | el71 | emulator `--trace DSP.TCG` ("shared write" lines of `qemu/hw/arm/pmb887x/dsp/runtime.c`) on T-EL71-IDLE and the gsm-l1 test; `tmp/modbuf.py` | verified |
| 22 | **CCH_TX's pipeline and the frame's handshake**: after CCH_TX (written at a frame start, with words 2-4 = frame, T3, 1) the DSP encodes at the frame interrupt of the *next* frame and copies each burst into the modulator buffer at CODON (the leading words 0x0F, then the burst, 189 + 79 words, done 28 µs after CODON: the modulator has read the first seven words by then, which are 0x0F anyway); four bursts in the four frames after the command's frame. The buffer's words are exactly the block's coding (the test's SABM: 2-bit differences per burst, the stealing flags). The DSP also writes word 0xC0, the monitor's first slot, at its frame task (idle: bit 8 and the serving cell's level × 4 in the low byte; dedicated: 0x0344-0x03A4, bits 8-9), and the stock's layer 1 marks it taken at the next frame start by setting bit 15; FW89's `l1_dsp_frame_ack()` and `l1_serving_level()` do the same. The emulator's air credits an uplink burst to the frame before the phone's (its SDCCH/4 uplink block 37-40 is the phone's 38-41). | el71 | emulator `--trace DSP.TCG` on T-EL71-IDLE and the gsm-l1 test; `tmp/burstbits.py`, `tmp/xcch_check.py`, `tmp/cmds.py` | verified |
| 23 | **PDCH channel timeslots**: words 0x56A–0x56D are the timeslot of DSP PDCH channel *n* (0–3): −1 = off, the timeslot number, or 0x10 (a marker for the channel DAT_a8f436bc; also set for DAT_a8ef443c[0x1D] − DAT_a8ef3BD6 when DAT_a8f43640 ≠ 0, after `FUN_a0bae064`). Writers: `FUN_a0b1ff72(n, ts)` A0B1FF72 from the per-frame scheduler A0BAF792, A0BAFACC, A0BAF468, A0BAF5B0, A0B18E66. Reader: `FUN_a0b1ff84(n)` A0B1FF84 (true when ≠ −1: the channel runs), from A0BAFACC, A0B19414, A0B18F7E. The DSP's PDCH command (11) handler clears 0x56A–0x56C to 0xFFFF (bsp listing P:9095; a reading of the listing, not traced). | el71 | Ghidra | verified |
| 24 | Words 0x242–0x245 are a second per-channel timeslot array: `FUN_a0b1ff60(n, ts)` A0B1FF60 (DSP_1486 + 2n) writes it in A0BAFACC from the profile's bytes at +0x10 (fact 25). | el71 | Ghidra | verified |
| 25 | **PDCH profile** (38 bytes = 0x26, `DAT_a8ef3a06` + 0x26·p, index DAT_a8f1a0ee): u16 at +0: bits 0–1 mode (0: the PDCH check in A0B18F7E), bit 4 (mask 0x1F) and bits 6+ (mask 0x7F) are `dsp_start_pdch`'s last two parameters; u16 at +2: per-channel flags, 4 << n (channel off), 0x10 << n (record +8 ≠ 0), 0x40 << n (record kind ≠ 0); bytes at +0x10..0x13: the channel's timeslot (−1: none); u16 at +0x14..0x1A: four timeslots, the command's four. `dsp_start_pdch(TSC = DAT_a8ef44bc[0x34] (serving cell), EDGE = *DAT_a8ef44bc >> 6, ts1..ts4, p7, p8)`: A0BAF468 sends it only when something changed (cache DAT_a8f43628–36), A0BAF5B0 always (then A0983F52, A0B1D824 between A0B1A998(1)/(0)). | el71 | Ghidra | verified |
| 26 | **Per-frame PDCH scheduler** A0BAF792: `FUN_a0b16a9a` returns each channel's kind (1 dedicated, 2 common, 3 the 0x10 channel, 0 idle). Kind 1: the TPU window (A0B2002E, A0B2000A or A0B20056 by the channel record's +0xC = 0/1/2) and word 0x56A + n = n (0xFFFF when off); kind 2: A0B1FFA2(n, record[8], record +0xC) or A0B205D4 (record[8] > 3 sets bit n of DAT_a8f436b4); kind 3: 0x10. Then a message to the GPRS task (A0BB2A10 → DAT_a8f1a0ed) with byte 1 = kind[0] << 4 \| type and byte 10 = type \| kind[1] << 4. A0BAFACC recomputes the 4-bit active mask DAT_a8f43700 from the words. | el71 | Ghidra | verified |
| 27 | **CCH_TX at timeslot 7 and the emulator's air**: the four bursts are copied into the modulator buffer at the CODON tasks of the four frames after the command's frame (fact 22); a command taken at one of those frame tasks costs that burst (traced at 4.3396 s: three bursts with TSC0 at bit 61, the fourth all 0xFF). TN7's transmit window lies 7 × 1250 ticks into its TPU frame and ends past the frame's end (TXON 0x0A52, CODON 0x0B1C, tx_end 0x10C8 with the trigger at 0x15AA of the frame's 10000 ticks, 1250 ticks short in the emulator's TPU trace), and the emulator's air credits each uplink burst to the TPU frame *before* the one its window lies in: the RACH of TPU frame R is air frame R, so the uplink block of air frame F is sent in TPU frame F+1 (`l1_pdch_frame_tx`). With the air frame's own TPU frame the cell never saw the bursts (GSMTap: no TN7 uplink, T3168 timeouts). | el71 | emulator traces (DSP.TCG, TPU), GSMTap | verified in the emulator |
| 28 | **CCH_RX at the packet channel**: the DSP writes a decoded block's status twice (word 0xDA at the block's result, pc 05231, and again at the next frame task) and ends a block with work at the frame task that would take the next block's command, so a CCH_RX there abandons the block (status low nibble 8, CRC bit set; traced). FW89 arms every other block: the mid-frame step of frame B−1 arms the block at B, the mid-frame step of B+3 (tick 9850) reads it, B+7 arms the next. The status bit 1 (0x02) is the block's CRC; the low nibble is not. | el71 | emulator traces (DSP.TCG), gsm-l1 test | verified in the emulator |
| 29 | **Monitor results cost a burst**: with a power-monitor result slot due (word 191 < 0x1000) during a transmit block, the DSP's monitor work at its frame interrupt left the fourth burst unprepared. FW89 sets word 191 to 0xFFFF while the packet channel runs and reads the level from the blocks' status instead. | el71 | emulator trace (DSP.TCG) | verified in the emulator |

## Sequence

1. Boot the stock stream (dsp-boot.md). Send the set-up of fact 3 (FW89 test: fact 4). Set word 191
   to 0 and words 192–199 to 0xFFFF.
2. Power scan: word 191 = 4 per scan frame; read words 196–199 two frames after the window
   (fact 14).
3. FCCH: BB_OFF, then sentinels in words 89–93 and FC_INIT `0 0x73 0x23` in the start frame.
   Read fact 12 when COM_STATUS bits 3 and 4 are clear.
4. SCH: sentinels in words 112–115. The SCH window ([gsm-l1.md](gsm-l1.md) fact 15) runs in the next
   frame. When COM_STATUS bit 3 is clear, read words 112–115 and 103 one frame later.
5. BCCH/CCCH: CCH_RX (fact 6) for each block's first burst. Read the block at words 0xDA–0xE6 after
   the fourth burst (fact 16).
6. Access: RACH words 0xC8–0xCC and the transmit window; then CCH_TX with the uplink block in words
   0xCD–0xD8.
7. Ciphering: CIPH_KEY on pipe 2 (fact 9) once the network commands it.
8. Packet channel (FW89's G2, `platform/gsm-l1/l1_pdch.c`): the serving cell's packet timeslot
   carries CS-1 blocks, four frames each. CCH_RX every other block (fact 28): armed at the
   mid-frame step of the frame before the block, read at the mid-frame step of its fourth burst's
   frame. CCH_TX at the frame start of an uplink block's first burst frame, in the TPU frame
   after the air frame's (fact 27), with no command at a transmit block's burst frames, so
   uplink blocks go out every other block start at the most and the block after one sent is not
   received. Monitor off meanwhile (fact 29). The BCCH/CCCH blocks are received between the TBFs
   (the packet channel is only run while a TBF is up), paging and SI13 stay current.

## Open questions

1. The DSP's own packet mode (PDCH command 11, facts 8 and 23–26): FW89 runs GPRS with the
   signalling commands instead (facts 27–29), at every other block, 25 blocks per second on the
   downlink and 12 on the uplink. What the DSP's mode adds (one command per TBF, the USF watched
   in the DSP, CS-2–4, every block) needs the stock's ARM side traced: a stock trace with a PDP
   context never completed in the emulator (the stock resets under `--trace-io`), so the next
   step is a gdbstub watchpoint on the ARM's writes to word 0x56A at full speed.
2. TCH/F FR: only the wrapper (fact 7). The built-in cell does not set up calls. A trace needs the
   Osmocom network ([../telephony-plan.md](../telephony-plan.md)).
3. Where the decoded block's 23 bytes start inside words 0xDB–0xE6, and the byte order.
4. The meanings of CCH_RX's UNK3–UNK6 and MODU_INIT's UNK7/UNK8 (bsp 0801.md lists them as open too).
5. Measurement reports: where the serving cell's RXLEV/RXQUAL for the SACCH come from (word 0x8A and
   the 0x87–0xBE block are candidates).
