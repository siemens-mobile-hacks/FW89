# GSM layer 1: DSP interface

## Summary

The DSP does the signal processing: FCCH search, SCH and normal-burst equalising, channel decoding
and encoding, power monitors, A5 ciphering and the GSM modulator. It runs the stock startup stream,
which FW89 carries in its image ([dsp-boot.md](dsp-boot.md), D12, D29, D124). The ARM side:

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
| 8 | PDCH (`dsp_start_pdch` A0B1FDEA, 8 arguments): TSC, MODE, 0, then six more words (fact 38). Word 0x247 = 0xFFFF after the command. PDCH_OFF (29) is `dsp_stop_pdch` A0B1FE78; BB_TIMESLOT_CONFIG (12) is built by `dsp_configure_bb_timeslot_profile` A0B20370 ([0801.md](../../third_party/bsp/rom/dsp/0801.md) describes the record). | el71 | Ghidra A0B1FDEA; bsp `rom/dsp/0801.md` | from stock code |
| 9 | CIPH_KEY goes on **pipe 2** (word 0x3D, COM flag 2), not pipe 0 (`dsp_cipher_set_mode_and_key` A0A75264): SWITCH = 3 (mode and key), CIPH = the stock's mode + 1 (1 in the traced A5/1 location update, fact 44), SS = 0. Kc bytes 0–7 are packed as big-endian 16-bit words into CKEY3, CKEY2, CKEY1, CKEY0 (Kc[0..1] → CKEY0, the loop at A0A75264 writes the first pair to word 0x1088; the trace of fact 44 shows it), and CKEY4–7 repeat CKEY3–0 (A5/3 uses all eight). Other forms: `dsp_cipher_set_mode` A0A7523E (mode only), `dsp_cipher_disable_and_set_key` A0A752C8. | el71 | Ghidra A0A75264 and its comment | from stock code |
| 10 | Ciphering is in two places. GSM A5/1, A5/2 and A5/3 run in the DSP's cipher unit (D:E100; bsp `unit/dsp/lle` cipher tests). GPRS GEA runs on the ARM side in the GPRSCU module (bsp `unit/gprscu/test.c`, GEA3 vectors). | el71, s75 | bsp tests | from stock code |
| 11 | Pipes 1 and 2 otherwise carry audio (commands 41–50, COM flags 0x0002/0x0004, from 3.36 s). COM flag 9 (0x0200) is the audio player's (every 20 ms during the start-up melody). Layer 1 itself uses pipe 0 only. | el71 | T-EL71-IDLE | verified |

### Shared-RAM buffers and results

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 12 | **FCCH result**: words 89 status (2 = found), 90 start (burst position, bits), 91 quality, 92 RMS, 93 frequency offset (signed). Ready when COM_STATUS bits 3 and 4 are clear. FW89's test writes sentinels (0xA500 + i) before FC_INIT, as the bsp does. In the stock read at 7.0639 s: status 2, start 0x2E15, quality 0x92. The stock subtracts 6 from word 90 before using it (`dsp_fc_get_start_adjusted` A0A754F4). It treats COM_STATUS bit 3 still set at that point as an error. | el71, s75 | T-EL71-IDLE (reads by A0A754E2–A0A755E4); Ghidra A0A754F4; bsp `gsm-l1.c:79-87`; gsm-sync | verified |
| 13 | **SCH result**: words 112 metric, 113 status (0 = decoded), 114–115 data (low, high), 103 equalizer position (signed). The stock reads them one frame after the SCH window, at 7.0676 s. It also reads words 99–106 and 0x70–0x73 in that block. The data bits: BSIC = bits 7:2; T1 = bit 23, bits 15:8, bits 1:0 (as T1 bit 0, bits 8:1, bits 10:9); T2 = bits 22:18; T3′ = bit 24 and bits 17:16 (as T3′ bit 0, bits 2:1). T3 = 10·T3′ + 1, FN = 51·26·T1 + 51·((T3 − T2) mod 26) + T3 (3GPP TS 45.002 3.3.2.2.1). | el71, s75 | T-EL71-IDLE; bsp `gsm-l1.c:89-95,1269-1277`; gsm-sync (BSIC 0, FN 633 = T1 0, T2 9, T3 21 on both phones; the emulator's BSIC is 0, `qemu/hw/gsm/gsm-bts.h:12`) | verified |
| 14 | **Power monitors**: word 191 is the index of the next result slot. The ARM sets it to 4 for a scan frame, and the DSP writes results to words 192 + index onwards (196–199 for four monitors). After reading, the ARM writes the word back with bit 15 set (stock A0A7456A; FW89 writes 0xFFFF). During idle the neighbour monitors use words 192–194: EL71 `l1_read_and_mark_monitor` at A0B2074A reads at A0B20754 and writes the original word with bit 15 set at A0B20770. The return value preserves the high bit for an already marked word, maps 0xFF80 to zero and shifts a fresh sample right by two. A0B1DB2A (`l1_collect_three_monitor_results`) calls it for slots 0–2 and checks bit 15 through A0B20726 (`l1_monitor_result_is_fresh`) before conversion. A0B1D8B0 consumes all eight slots and calls A0B2072E (`l1_reset_monitor_index`) to zero word 191. A0B1D99A reads an individual slot and queries word 191 via A0B20738 (`l1_get_monitor_index`). FW89 averages only fresh positive idle samples. Value encoding: [gsm-l1-rf.md](gsm-l1-rf.md) fact 12. | el71, s75 | T-EL71-IDLE; gsm-sync | verified |
| 15 | **Per-frame status block**: words 0x87–0xBE are copied from the DSP every frame in the TPU interrupt (`copy_from_gsm_ram` A0A766F4, LR A0984ED5). Word 0x8A is the received-burst level: 0xFF80 = invalid, otherwise value >> 2 keeping the sign: A0A75982 returns (v & 0x8000) | v >> 2 of the per-frame copy (0xA8EF4A22) and sets bit 15 of another word (0x62 past the address at A0A75BDC), not of 0x8A; corrected 2026-12-11, FW89 had read the earlier wording as 0x8A's own read mark and lost the negative levels. Word 0x90 is written by A0A75A26 with (value & 0x3FFF) + 0x4000. | el71 | T-EL71-IDLE (`tmp/ranges.py`) | verified |
| 16 | **Downlink block**: word 0xDA holds the status. Bit 1 = bad block (CRC); the low nibble 4 or 8 is the block type, gated by COM_STATUS bit 5. The ARM rewrites the low nibble and keeps bits 7:4. Words 0xDB–0xE6 hold the decoded 23-byte block (12 words), read by A062C688 (LR A058C087). Word 0xD9 is read by A0A75AB2/A0A75ADA. | el71 | T-EL71-IDLE | verified |
| 17 | **Uplink block**: words 0xCD–0xD8, 12 words (23 bytes), copied in by A058C087 before CCH_TX. **RACH**: at 8.0813 s, words 0xC8–0xCC are written by A0A74F44 (called from A0BAE8EC, LR A0BAE955): 0xCB = 0x000D, 0xCC = 0, 0xC9 = 0, 0xCA = 0, 0xC8 = 1. For an eight-bit access, A0BAE92E–A0BAE950 loads the serving cell through A8EF4440 (literal A0BAE9E4), passes its byte +4 in r1, the low access byte in r0, type 1 in r2 and selector 0 in r3. A0A74F44 writes r0 to 0xCB, r1 to 0xCC, r3 to 0xC9, zero to 0xCA, then r2 to 0xC8. The other cases pass type 2 and selector 0, 1 or 2. The serving byte is the BSIC (see the nonzero-cell test below). Using 0xC9 for BSIC instead of 0xCC went unnoticed on the BSIC-zero test cell. | el71 | T-EL71-IDLE; Ghidra A0BAE8EC | from stock code |
| 18 | Word 0x57A holds an optional signed 14-bit receiver gain reference. A0A75F66 writes 0x4000 on overflow when enabled. A0A75FB4 disables it with 0xC000 before IDLE. See gsm-l1-calibration.md facts 44–46 for the gain callback and selection. | el71 | T-EL71-IDLE and Ghidra A0B2318A, A0A75F66 | verified |
| 19 | Words 0x57B–0x5DA are the audio player's PCM buffer (A06DFxxx), not layer 1. | el71 | T-EL71-IDLE | verified |
| 20 | In the emulator, the FCCH frequency result varies between runs within about ±15 (EL71 7 and 15, S75 −15 and 10 at AFC 0x4800). So does the SCH equalizer position (EL71 22–36, S75 20). One FC_INIT and one SCH attempt suffice. The SCH is decoded 46 ms after the FCCH search starts. | el71, s75 | gsm-sync | verified |
| 21 | **The access burst in the DSP's modulator buffer**: the DSP clears the request word 0xC8 at its next frame task (a request written 54 µs into a frame is cleared one frame later) and builds the burst at the CODON interrupt, in the modulator's buffer (DSP data 0xDC00–0xDD58, the ARM's words 0xC00–0xD58): 21 words of 0x0F, then the 88 access-burst bits one per word (the eight leading bits are written 0,0,1,1,1,0,1,0, not tail zeros; the sync sequence sits at words 29–69 and the 36 coded bits at 70–105), then 0x0F to word 0xD58. Bit 0 of a word is the symbol. The stock (8.09 s) and FW89's layer 1 produce the same words. | el71 | emulator `--trace DSP.TCG` ("shared write" lines of `qemu/hw/arm/pmb887x/dsp/runtime.c`) on T-EL71-IDLE and the gsm-l1 test; `tmp/modbuf.py` | verified |
| 22 | **CCH_TX's pipeline and the frame's handshake**: after CCH_TX (written at a frame start, with words 2-4 = frame, T3, T1; FW89 wrote 1 until fact 45) the DSP encodes at the frame interrupt of the *next* frame and copies each burst into the modulator buffer at CODON (the leading words 0x0F, then the burst, 189 + 79 words, done 28 µs after CODON: the modulator has read the first seven words by then, which are 0x0F anyway); four bursts in the four frames after the command's frame. The buffer's words are exactly the block's coding (the test's SABM: 2-bit differences per burst, the stealing flags). The DSP also writes word 0xC0, the monitor's first slot, at its frame task (idle: bit 8 and the serving cell's level × 4 in the low byte; dedicated: 0x0344-0x03A4, bits 8-9), and the stock's layer 1 marks it taken at the next frame start by setting bit 15; FW89's `l1_dsp_frame_ack()` and `l1_serving_level()` do the same. The emulator's air credits an uplink burst to the frame before the phone's (its SDCCH/4 uplink block 37-40 is the phone's 38-41). | el71 | emulator `--trace DSP.TCG` on T-EL71-IDLE and the gsm-l1 test; `tmp/burstbits.py`, `tmp/xcch_check.py`, `tmp/cmds.py` | verified |
| 23 | **PDCH channel timeslots**: words 0x56A–0x56D are the timeslot of DSP PDCH channel *n* (0–3) (traced: *n* while the channel's uplink record is set, fact 42): −1 = off, the timeslot number, or 0x10 (a marker for the channel DAT_a8f436bc; also set for DAT_a8ef443c[0x1D] − DAT_a8ef3BD6 when DAT_a8f43640 ≠ 0, after `FUN_a0bae064`). Writers: `FUN_a0b1ff72(n, ts)` A0B1FF72 from the per-frame scheduler A0BAF792, A0BAFACC, A0BAF468, A0BAF5B0, A0B18E66. Reader: `FUN_a0b1ff84(n)` A0B1FF84 (true when ≠ −1: the channel runs), from A0BAFACC, A0B19414, A0B18F7E. The DSP's PDCH command (11) handler clears 0x56A–0x56C to 0xFFFF (bsp listing P:9095; a reading of the listing, not traced). | el71 | Ghidra | verified |
| 24 | Words 0x243–0x246 are a second per-channel timeslot array: `FUN_a0b1ff60(n, ts)` A0B1FF60 (DSP_1486 + 2n, byte 0x486: word 0x243, not 0x242 as first written here) writes it in A0BAFACC from the profile's bytes at +0x10 (fact 25). Traced: 0, 0xFFFF, 0xFFFF, 0xFFFF at every block of a one-timeslot TBF (fact 42). | el71 | Ghidra; T-EL71-PDCH | verified |
| 25 | **PDCH profile** (38 bytes = 0x26, `DAT_a8ef3a06` + 0x26·p, index DAT_a8f1a0ee): u16 at +0: bits 0–1 mode (0: the PDCH check in A0B18F7E), bit 4 (mask 0x1F) and bits 6+ (mask 0x7F) are `dsp_start_pdch`'s last two parameters; u16 at +2: per-channel flags, 4 << n (channel off), 0x10 << n (record +8 ≠ 0), 0x40 << n (record kind ≠ 0); bytes at +0x10..0x13: the channel's timeslot (−1: none); u16 at +0x14..0x1A: four timeslots, the command's four. `dsp_start_pdch(TSC = DAT_a8ef44bc[0x34] (serving cell), EDGE = *DAT_a8ef44bc >> 6, ts1..ts4, p7, p8)`: A0BAF468 sends it only when something changed (cache DAT_a8f43628–36), A0BAF5B0 always (then A0983F52, A0B1D824 between A0B1A998(1)/(0)). | el71 | Ghidra | verified |
| 26 | **Per-frame PDCH scheduler** A0BAF792: `FUN_a0b16a9a` returns each channel's kind (1 dedicated, 2 common, 3 the 0x10 channel, 0 idle). Kind 1: the TPU window (A0B2002E, A0B2000A or A0B20056 by the channel record's +0xC = 0/1/2) and word 0x56A + n = n (0xFFFF when off); kind 2: A0B1FFA2(n, record[8], record +0xC) or A0B205D4 (record[8] > 3 sets bit n of DAT_a8f436b4); kind 3: 0x10. Then a message to the GPRS task (A0BB2A10 → DAT_a8f1a0ed) with byte 1 = kind[0] << 4 \| type and byte 10 = type \| kind[1] << 4. A0BAFACC recomputes the 4-bit active mask DAT_a8f43700 from the words. | el71 | Ghidra | verified |
| 27 | **CCH_TX at timeslot 7 and the emulator's air**: the four bursts are copied into the modulator buffer at the CODON tasks of the four frames after the command's frame (fact 22); a command taken at one of those frame tasks costs that burst (traced at 4.3396 s: three bursts with TSC0 at bit 61, the fourth all 0xFF). TN7's transmit window lies 7 × 1250 ticks into its TPU frame and ends past the frame's end (TXON 0x0A52, CODON 0x0B1C, tx_end 0x10C8 with the trigger at 0x15AA of the frame's 10000 ticks, 1250 ticks short in the emulator's TPU trace), and the emulator's air credits each uplink burst to the TPU frame *before* the one its window lies in: the RACH of TPU frame R is air frame R, so the uplink block of air frame F is sent in TPU frame F+1 (`l1_pdch_frame_tx`). With the air frame's own TPU frame the cell never saw the bursts (GSMTap: no TN7 uplink, T3168 timeouts). | el71 | emulator traces (DSP.TCG, TPU), GSMTap | verified in the emulator |
| 28 | **CCH_RX at the packet channel**: the DSP writes a decoded block's status twice (word 0xDA at the block's result, pc 05231, and again at the next frame task) and ends a block with work at the frame task that would take the next block's command, so a CCH_RX there abandons the block (status low nibble 8, CRC bit set; traced). FW89 arms the block at B at the mid-frame step of frame B−1 and reads it at that of B+3 (tick 9850); the next block armed is the one at B+8 (the one at 4 skipped), or, for the block before the idle frame (8 of the thirteen), the one right after it at B+5: across the idle frame the next block's frame task comes a frame after the DSP's end of the block. So the blocks at 0 and 8 of each thirteen frames are received, two of three (before 2026-12-11 every other block, 25 a second: the flight of an HTTPS handshake 22 % slower). The status bit 1 (0x02) is the block's CRC; the low nibble is not. | el71 | emulator traces (DSP.TCG), gsm-l1 test | verified in the emulator |
| 29 | **Monitor results cost a burst**: with a power-monitor result slot due (word 191 < 0x1000) during a transmit block, the DSP's monitor work at its frame interrupt left the fourth burst unprepared. FW89 sets word 191 to 0xFFFF while the packet channel runs and reads the level from the blocks' status instead. | el71 | emulator trace (DSP.TCG) | verified in the emulator |
| 30 | **Stopping the DSP**: every command first calls the current mode's stop callback with a reason (CCH_RX 3, FC_INIT 7, BB_OFF 6, IDLE 0: `P:29A8`, `P:28DE`, `P:2A34`, `P:2A3B`), then its own work. BB_OFF or IDLE in three states crashed the DSP (traced, DSP.TCG): in the transmit state it keeps after a CCH_TX block (it copies bursts at every frame task until the next command), during a block's decode (the frame task after the fourth burst), and many frames after a block with no new command (15 frames observed); it restarted (the ROM rewrote its tables and the header words 0–1) and took no command after, so every later FC_INIT found nothing. Right after a block's result is read (the stock's paging read, then BB_OFF: fact 6) and during a block's bursts it is safe. FW89's RESET_REQ therefore keeps the channel running until a block is read (the mid-frame step reads it; the packet channel's or the cell's), then goes back to idle and sends BB_OFF, taken at the next frame task: the stock's pattern, requests waiting for it; without a block for thirty frames the channel ends anyway, and the confirmation follows the BB_OFF. Earlier forms were traced to fail: IDLE then BB_OFF; a receive for a dummy block as the drain, whose bursts never came, left the DSP waiting for a block's first burst; a TPU restart (stopped, the power-on sequence again) did not help, the DSP keeps its state over it. | el71 | emulator traces (DSP.TCG, serial) | verified in the emulator |
| 31 | **The answer to a control block**: the built-in cell answers an uplink control block (a resource request, an acknowledgement carrying a channel request) with the block after it. That block cannot be commanded on timeslot 7 (the frame task that would take its CCH_RX still prepares the transmit's fourth burst, fact 27), and the DSP decodes it garbage if it is commanded late (traced: the assignment read, not decoded); across the idle frame the answer is five frames on and is received. FW89 places control blocks on the block before the idle frame (`block_before_idle`): the whole attach and PDP context takes 1.5 s with no T3168; with the blocks elsewhere the answer never came and the upper layers waited T3168 (5 s) for every TBF. A control block whose request comes after that block's frame start goes to the next period's block before the idle frame, taking the place of a waiting data block (`take_from_data`, counted `tx_preempted`; the data block comes again on its nack); when neither is free the block goes out as a data block (`tx_late`) and its answer is not received. Data blocks keep their places: their acknowledgements come again. | el71 | GSMTap, emulator serial | verified in the emulator |
| 32 | **The release with a block in flight**: the DSP stopped right after a block was read while another was coming (`RELEASE_NOW` on the stock's path) left the next uplink block empty, and the DSP then decoded nothing on the next packet channel: the modem's three channel requests after a release were all lost (traced: `telephony: pdch end` with `tx` short of `ul_req`). The release is deferred: after the block in flight is read the channel runs for three more block steps without a transmit, then stops (`release_step()`, `RELEASE_QUIET_STEPS`), at most thirty steps. | el71 | GSMTap, emulator serial | verified in the emulator (h5+) |
| 33 | **One uplink data block a period**: a block sent less than about eight frames after another uplink block went out was garbled (traced: the cell never acknowledged the second of two a period, and the TBF ended in T3180). So the USF is passed on for the block before the idle frame only when the eight frames before it carry no transmit (`request_to_transmit()`, `tx_free(block_before(fn), 2 * BLOCK)`): one data block a period, thirteen frames, about 45 blocks a second at CS-1. With twelve clear frames instead the phone got a block every two periods. | el71 | GSMTap, emulator serial | verified in the emulator (h11+) |
| 34 | **TCH_26, the stock's start of a full-rate channel** (`dsp_start_tch26` A0A74FDC, called from A0BAEEBC; T-EL71-TCH 210.8628-210.8629 s, identical at 57.1567 s): BB_OFF (A0A74DF6), word 0xBF = 8 (A0A7544A and A0B20746), words 0x11D-0x128 filled with the fill frame `01 03 01 2b 2b …` (A062C6AC), then from the wrapper: words 2-4 = 0x0036, 0x001C, 0x0027 (the frame's T3 is 28: word 2 is T3 + 26 here and in the SDCCH's CCH_RX before it, 0x0030 with T3 0x0016), words 0x18A and 0x18B = 0, and the command `0001 ffff 0000 0003 0002 0004 0000 0000 0000 0000 0000 0000`: CHT 1, CIPH off, TSC 0, INIT 3, PAR1 2, PAR2 4, six zeros. Through the 31 s the channel then ran (to the end of the trace) no other command went on pipe 0: the DSP carries the traffic, the SACCH and the FACCH from this one. The channel mode's CHT is the halfword at A0C6B4B6 + 2·mode: 0, 1, 2, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14, 15, 3, 10 for modes 0-15 (mode 1 is the full-rate call traced; 14 and 15 are the AMR types of fact 7). PAR1 and PAR2 are state bytes at DAT_a8ef443c + 0x1D and + 0x1C. The wrapper ends with `dsp_signal_communication_flags(1)`, a wait on pipe 0 and `FUN_a0a763d0(1, 8)`. | el71 | T-EL71-TCH (`tmp/cmds.py`); Ghidra A0A74FDC, A0C6B4B6 | verified (the command, the channel); the table read from the image |
| 35 | **The TCH's windows need no command per burst.** The DSP's FRAME trigger moves with the TPU frame ([gsm-l1.md](gsm-l1.md) fact 23); the FACCH's stealing flags and the positions of the SACCH in the 26-frame multiframe are the DSP's. FW89 writes words 2-4 as FN mod 104, T3 and 1 with TCH_26, as with CCH_RX, and the network decodes everything: SABM and UA, I-frames, the measurement reports on the SACCH (in runs of 0.2-3 s: 5-6 FACCH blocks each way, 1-6 SACCH). | el71 | test/emu/gsmnet_call.py; Osmocom BSC and BTS logs | verified in the emulator |
| 36 | **The TCH's block words** (T-EL71-TCH; all blocks 23 bytes in 12 little-endian words, written from the last word by A062C6AC). **Uplink FACCH:** 0x11D-0x128; word 0x11C = 1 is the request (A0A74F62, written right after a block: 210.882465 s). The stock writes a fill frame into the buffer every four frames between blocks; the DSP is not told again (the same values). **Uplink SACCH:** 0x129-0x134, the L1 header (power level 0x07, timing advance 0x00) then 21 bytes, once per 104 frames (45 times in 21.5 s), no request word. **Downlink FACCH:** word 0x141 = 1 says a block is in 0x144-0x14F; the stock reads 0x143 (0), the block, 0x142 (0), then writes 0x143 = 3 (A0A75C40, A0A75C46, A062C688, A0A75C7E, A0A75C72), at each [scheduled FACCH opportunity](gsm-l1.md#facch-result-acknowledgement) in the mid-frame interrupt, 4.6 ms after the frame start. **Downlink SACCH:** word 0x151 = 0 says a block is in 0x152-0x15D (the L1 header `07 00` then 21 bytes: SI5 and SI6 alternating); read 0x151, the block, 0x150, then 0x151 = 3 (A0A75CAA, A0A75CDA, A0A75CCA), once per 104 frames. Blocks seen: uplink SABM `01 3f 01 2b`, the network's UA `01 73 01`; an I-frame `01 10 0d 06 29 00`; downlink I-frames and RR frames `01 21 01`, `03 20 0d 06 0d 00` (CHANNEL RELEASE). FW89 now [primes and refreshes the idle buffer](gsm-l1.md#idle-facch-buffer-on-el71) without triggering a transmission. The original emulator check used no fill frames. FW89 takes bit 1 of the status words as the block's CRC flag (an inference from word 0xDA's, never seen set in 30-odd blocks). The release: IDLE (A0A74DBA) ends the channel (fact 23 of gsm-l1.md); the DSP took a CCH_RX for the BCCH 0.13 s later. | el71 | T-EL71-TCH (`tmp/tchev.py`, `tmp/dspwin.py`) | verified (the stock's use); FW89's form verified in the emulator |
| 37 | **The voiceband starts 2.26 s after the channel** (T-EL71-TCH 213.1268-213.1321 s, the caller still alerting): 25 commands on pipes 1 and 2 from A062C6AC and A0986076, each waited for (COM flag 2: 0x24, 0x25, 0x28, 0x29, 0x2A, 0x2C; flag 4: 0x19, 0x2D, 0x31, 0x32 twice), and RF_ADAPT (0x2B) on pipe 1 every 97 ms all through the call. What each carries for the call's audio is not analysed: the microphone model is silent ([../emu-gaps/2026-12-06-microphone-input-silent.md](../emu-gaps/2026-12-06-microphone-input-silent.md)), so nothing could be checked against it. | el71 | T-EL71-TCH (`tmp/cmds.py`) | verified (the timing and the count) |

### The packet mode

Facts 38–43 come from T-EL71-PDCH: the stock EL71v45 in the emulator's built-in cell, GPRS attach,
PPP, a ping and three HTTP fetches (577 bytes, 8 KiB twice) through `tools/emu/emu.py start …
--gsm-gsmtap` with the bsp's e2e `gsm-ppp` script; one run with `--trace-io DSP` (128 MB), one with
`--trace-io TPU,DSP`, and the cell's GSMTap of both. Facts 27, 28, 31 and 33 describe the
signalling-command scheme FW89 ran the packet channel with before 2026-12-11 (`l1_pdch.c` before
the packet mode).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 38 | **One PDCH command per TBF.** In 65 s of packet transfer the stock sent 25 PDCH commands (from A0BAF2C6, LR A0BAF337, and A0BAF468, LR A0BAF52B), no PDCH_OFF, no BB_TIMESLOT_CONFIG and no CCH_RX or CCH_TX while a TBF ran: from the CCCH it sends BB_OFF (A0BAE79F), and 23 ms later words 2–4, words 0x42A–0x431 = 0x82D0 + 0xD0·k (A0B202C2(0xA1)), then PDCH `TSC 0 0 ts1 ts2 ts3 ts4 p7 p8` (`000B 0000 0000 0000 0008 FFFF FFFF FFFF 0000 0000` for the first TBF) and word 0x247 = 0xFFFF; at the TBF's end BB_OFF (A0BAF1EF), and its paging reads (CCH_RX) start again 10 ms later. Words 2–4 are FN mod 104, FN mod 51 and T1 (FN div 1326, not the constant 1 of FW89's CCH commands) of the frame after the interrupt the command goes in, the same rule as its CCH_RX's (counted in frame interrupts from a CCH_RX at 10.8967 s, FN mod 104 74, to the PDCH at 10.9336 s, 82): a block start (82 mod 13 = 4). | el71 | T-EL71-PDCH (`--trace-io DSP`, TPU); Ghidra A0B1FDEA, A0B202C2 | verified |
| 39 | **ts1–ts4 are the channels' USF** (fact 25's four "timeslots"): 8 when the TBF has none, the assigned USF after an uplink assignment, 0xFFFF for an unused channel. Traced: 8 for the TBFs of an Immediate Assignment for the downlink (`3f 30 …`) and of a single block allocation, 0 after the cell's PACKET UPLINK ASSIGNMENT or an Immediate Assignment with USF 0 (`3f 10 …`), where A0BAF468 sends the command again (80 ms after the first in a two-phase access). The DSP sends a data record (fact 42) only when the block before carried that USF: FW89 started with 3 while the cell granted USF 0 sent no data block (its control blocks went: GPRS attach rejected for want of them); with 8 the DSP sends every data record; with 0 the records of the granted blocks. | el71 | T-EL71-PDCH and GSMTap; FW89 packet mode with the USF forced (2026-12-11) | verified (the stock's values); the gating verified in the emulator |
| 40 | **The TPU frame runs on the timeslot**, as for TCH_26 ([gsm-l1.md](gsm-l1.md) fact 23): in the interrupt of the PDCH command the stock writes TPU_CORRECTION = 0x493D (a frame of 18750 ticks, 10000 + 7 × 1250: the PDCH on timeslot 7), and at the end, after the BB_OFF, 0x2BF1 (11250 ticks). Its windows meanwhile keep timeslot 0's places: the receive (EQON) at ticks 60–1884, the transmit 6328–6642, a serving-cell monitor (MONON) 8968–9648. FW89's first form of the packet mode, with the TPU frame on timeslot 0 and the windows moved by 7 × 1250 ticks (its CCH_RX layout), got every block decoded as garbage (status 2, the same wrong bytes for each of the cell's identical dummy blocks); with the frame moved, every block. | el71 | T-EL71-PDCH (`--trace-io TPU`); FW89 packet mode | verified |
| 41 | **The downlink record** of channel *n* is at word 0x3B2 + 0x1E·*n*: +0 (A0B201EE takes bits 8:0), +1 the status, +2 the coding (bits 1:0 the coding scheme, 0 = CS-1; bit 4 set: not a GPRS data block, passed to A0BB00AC instead), +3… the block (CS-1: the 23 bytes in 12 little-endian words, A0B20292 copies a per-CS length from the table at A0C82DB8). The ARM marks the status taken with bit 15 (A0B2023A); a CS-1 block is good with status 0 or 1. The stock reads it once a block, at a frame interrupt (A0BB0156, every channel of the frame's mask; FW89 reads it at the frame start four frames after the block's first frame and names the block right: the polls it carries are answered thirteen frames on), with word 0x25B + 4·*n* = the block's USF (0 or 7, as its first byte) and words 0x248–0x249 (0 after a block of the channel's went out, 0xFFFF otherwise; read only). The level is word 0x8A as on the CCCH. | el71 | T-EL71-PDCH; Ghidra A0B201EE, A0B2023A, A0B202EA, A0B20292, A0BB0156 | verified |
| 42 | **The uplink record** of channel *n* is at word 0x26A + 0x52·*n*: +0 the type (0xFFFF none; 0 a CS-1 data block, A0B1FFF2; 6 a control block, A0B2001E; 4 and 5 the 8- and 11-bit access bursts, A0B2002E and A0B20056), +1…+12 the block in 12 little-endian words, written from the last (A062C6AC). Once a block, at the frame interrupt two frames before the uplink block's first frame, the stock clears the four types to 0xFFFF (A0B2007E), writes the record, sets words 0x56A–0x56D to *n* for a channel whose record is set and 0xFFFF for the others (A0B1FF72), and words 0x243–0x246 (fact 24). 279 data and 152 control records were written; the cell's GSMTap has 273 data and 156 control blocks from the phone, each data block in a block the block before granted (USF 0), each control block in a polled one (USF 7), consecutive blocks included. | el71 | T-EL71-PDCH and GSMTap; Ghidra A0BAF792 (fact 26) | verified |
| 43 | **Every block.** The stock receives the blocks at 0, 4 and 8 of every thirteen frames: its PACKET DOWNLINK ACK/NACKs have no hole in the window (the cell sends 8 new blocks between polls, about 49 a second while it has data), and it sends uplink blocks in consecutive blocks. FW89's packet mode (`l1_pdch.c`, 2026-12-11) does the same in the emulator: the acknowledgement bitmaps of an 8 KiB download have no holes either, the download takes 11.3 s (the stock's 12.4 s; the cell sends each block three or four times at a TBF's end and that bounds both), and `https://example.com/` loads (the handshake in 8.7 s). | el71 | GSMTap (`tapan.py` of the T-EL71-PDCH runs and FW89's) | verified in the emulator |
| 44 | **Ciphering as the stock does it, traced on an A5/1 network** (stock EL71v45, `--gsm trxmux`, `gsmnet.py start --a5 1`, `--trace-io DSP --trace-log DSP`, 2026-12-15). One CIPH_KEY on pipe 2 at the Ciphering Mode Command: `0006 | 0003 0001 0000 1D5B D7C7 F46D 17D8 1D5B D7C7 F46D 17D8` (SWITCH 3, CIPH 1, SS 0, CKEY3–0, CKEY4–7 = CKEY3–0). Every CCH_RX and CCH_TX before and after it carries CIPH 0xFFFF: `dsp_start_cch_rx` A0A74EAC writes the constant, and the DSP is told the algorithm by the key command alone. After the channel the stock sends BB_OFF once and reads BCCH and paging with CCH_RX `FFFF 0000 0002 0007 0000 0002 0003` / `FFFF 0000 0002 0000`, without another CIPH_KEY. The words before each command during that channel: word 2 = FN mod 104, word 3 = T3, word 4 = 0x13 (0x27 in fact 34's TCH_26). The wrapper `l1_apply_cipher_mode` A0BADF1A sends CIPH_KEY with SWITCH 1 (mode only, A0A7523E) when the channel state's +0x13C is 1; nothing reaches it from the static call graph. | el71 | stock trace; Ghidra A0A74EAC, A0A7523E, A0A75264, A0BADF1A | verified (the commands); the DSP's own cipher state is inferred |

| 45 | **Words 2–4 are the frame's counters, and the third is T1** (found 2026-12-15). The stock keeps three bytes, FN mod 104 (A8EA29DE), T3 (A8EA29E6) and T1 = FN div 1326 (A8EA29E2, 0…0x7FF), stepping them every frame (`l1_frame_counters_step` A0983DEC, from a frame's counters by `l1_frame_counters_set` A0984012). `dsp_start_cch_tx` A0A74F04 and `dsp_start_tch26` A0A74FDC copy them as words 2–4; `dsp_write_next_frame_words` A0A74F98 writes the next frame's (+1, 104 → 0, T3 50 → 0 with T1 + 1 at 0x7FF → 0). So the traced 0x13 and 0x27 of facts 34 and 44 are T1, not flags. **Why they matter**: the DSP's cipher unit takes A5's frame count from them (the emulator's model of the unit, `qemu/hw/arm/pmb887x/dsp/peripheral/cipher.c`: T1 from CIPH_SFNUM, T2 from CIPH_TMOD26 and T3 from CIPH_TMOD51, which the DSP firmware loads from these words), and FN mod 104 with T3 gives T2. FW89 wrote the constant 1 as word 4: every ciphered block was keyed for T1 = 1. | el71 | Ghidra A0983DEC, A0984012, A0A74F04, A0A74FDC, A0A74F98; emulator source (read only) | verified (the stock's writers); the DSP firmware's use inferred from the emulator's unit |

| 46 | On the transition to idle, SwitchToIdle calls dsp_bb_off at A0A6F89A after checking the idle state and the result of A0A709CA. The wrapper writes command 13, signals flag 1 and waits on runtime pipe 0. Fact 44 places the single command between the SDCCH and resumed common-channel reads. The TCH release has its own IDLE sequence. | el71 | Ghidra SwitchToIdle A0A6F874, dsp_bb_off A0A74E1C and trace in fact 44 | verified |

| 47 | The packet uplink scheduler at A0BAF792 calls `dsp_write_pdch_ul_data` at A0BAF94A with channel, coding index and data. The writer selects record type 0, 1, 2 or 3 (table A0C82DB0) and copies 12, 17, 20 or 27 halfwords respectively (table A0C82DC4) to the record in fact 42. These match the padded L1CTL lengths of 23, 34, 40 and 54 bytes for CS-1 through CS-4. | el71 | Ghidra A0B1FFA2, A0BAF94A and the two tables | verified |
| 48 | `dsp_take_pdch_dl_status` marks the record read with status bit 15. It accepts status zero for all schemes and also normalizes status 1 at coding word 0 and status 2 at coding word 3 to success. | el71 | Ghidra A0B2023A called at A0BB01E6 and A0B17BA4 | verified |

| 49 | The stock frame callback checks TPU_COUNTER after preprocessing and callbacks against 2166 ticks. INT1 samples the counter on entry and flags a wrap below the programmed INT1 or a delay over 900 ticks. Schedule commit checks that COUNTER + 100 does not exceed OVERFLOW. The comparisons are strict. FW89 counts violations at the corresponding callbacks and before publishing a window. | el71 | Ghidra tpu_frame_irq_callback A0984EAE, tpu_int1_irq_handler A0984E2E, tpu_frame_schedule_commit A0984836 | verified |
| 50 | `dsp_start_tch26` reads the mode at offset 0x1F of the active channel (pointer A8EF443C). At A0C6B4B6 the entries at indices 1 and 2 select CHT 1 and 2. Both follow the same non-AMR command layout with the AMR parameter words zero. Only CHT 3 or 10 uses active-channel offsets 0x27 and 0x28. The working FR trace identifies CHT 1 (fact 34). The EFR choice CHT 2 from the [audit](../gsm.md#stock-coverage-audit-2026-12-15) ran in both directions with mode 33 and normal releases on gsmnet (2026-12-16). | el71 | Ghidra A0A74FDC, A0C6B4B6 and A0BAEF42 | layout verified |
| 51 | Word 0xDA at F60011B4. `dsp_cch_crc_ok` (A0A75A2A) checks bit 1 clear. On failure the receive path at A0A6F566 calls `dsp_cch_crc_failed` (A0A75A36), which checks bits 1:0 for 2. A failed block is distinct from the consumed state 3 set by `dsp_cch_mark_taken` (A0A75A52). `dsp_cch_set_status` (A0A75A60) and `dsp_cch_replace_status` (A0A75ACA) preserve bits 7:4. `dsp_cch_status4_ready` (A0A75A6E) and `dsp_cch_status8_ready` (A0A75A8A) check the low nibble and COM_STATUS bit 5 clear. Also `dsp_cch_status_high_nibble` A0A75AA6, `dsp_cch_status_zero_or_one` A0A75AB6 and `dsp_cch_get_status` A0A760C8 read this word. | el71 | Ghidra, addresses in row | verified |
| 52 | `dsp_facch_block_ready` (A0A75C3E) checks word 0x141 nonzero and word 0x143 equal to 0 or 1. `dsp_sacch_block_ready` (A0A75C9E) checks 0 or 1 at 0x151 plus 14 words per index. `dsp_facch_mark_taken` (A0A75C6E) and `dsp_sacch_mark_taken` (A0A75CBC) write 3 to those status words. At A0BAE070 `l1_take_facch_result` also tests `dsp_facch_block_failed` (A0A75C58, presence set and status 2), increments A8EF4608 on failure and acknowledges without copying the payload. | el71 | Ghidra and fact 36 | verified |
| 53 | Three calls to `tpu_int1_schedule` (A09848F4) from A0BAFCC0 request 8000 ticks. The scheduler checks the current counter and stores the requested time at 0x3154. The old FW89 packet step at 9850 left only 49 ticks before the deadline in fact 49. Its packet records are now taken at frame start (fact 41). The window step can use the normal 8960-tick callback after the monitor at 0x20D0. The older CCH_RX experiment in fact 28 used a different result path. | el71 | Ghidra A0BAFCF4, A0BAFD14, A0BAFD2C | verified scheduler calls |
| 54 | After SCH, A0A6BC22 reads the RF reference and signed position (fact 13) and requests 0x1ADB + position − reference. `l1_set_frame_correction_checked` (A0A6BFF4) diagnoses values below −9999 or above 9999. The signed position is read by A0A756C0. A0984C40 reads the reference at offset 2 through A8EA2F6C (A0CAFCC0 on EL71, reference 0x256). A0A6BFF4 adds 10000 to a negative correction before adding 10000 for the long frame. A0A6BBD0 then submits ticks minus one. An invalid reading keeps FW89's original 16266-tick frame. | el71 | Ghidra A0A6BC22, A0A6BFF4 | checked arithmetic |
| 55 | The bit-error counts beside the control block results are DSP words 0xD9 for CCH (`dsp_cch_bit_errors` A0A75AB0 and `dsp_cch_bit_errors_alt` A0A75AD8), 0x142 for FACCH (`dsp_facch_bit_errors` A0A75C7C) and 0x150 for the first SACCH buffer (`dsp_sacch_bit_errors` A0A75CCE). `l1_accumulate_cch_errors` A0BB1888, `l1_accumulate_facch_errors` A0BB189A and `l1_accumulate_sacch_errors` A0BB18F8 add to A8F438E0. The last also adds 456 coded bits to the count at A8F438EC. A0BAE070 takes FACCH errors even on a failed block. A0BAD81E maps a FACCH sample to 456 bits in the mode at +0x1F equal to 14. | el71 | Ghidra, addresses in row | control blocks |
| 56 | `l1_reset_quality_totals` A0BB1462 clears the accumulated counts. A0BB1706 selects thresholds by channel mode. A0BB148C uses `l1_rxqual_class` A0BB1BF4 to map a total to 0–7, advancing on equality with a threshold. Traffic modes also account for speech and subsets, so a quality estimate over decoded control blocks alone is incomplete on TCH. | el71 | Ghidra A0BB148C and A0BB1706 | quality reporting |
| 57 | **TCH_26 PAR1 is TN.** Both command paths take the fifth parameter from byte +0x1D of the channel pointed to by A8EF443C (A0A74FDC, A0A75156). A0BAEE00 and A0BAD9C0 pass that byte to A0B1EA80, which shifts the frame by 1250 ticks per unit of change from the previous timeslot and wraps at 10000 ticks. A0A6C65C subtracts the same timeslot contribution for the old channel. The 2 in fact 34 was the assigned slot. For full rate, the SACCH bursts start at FN = 12 + 13 × TN modulo 104 and recur at 26-frame intervals, as in [TS 45.008 §8.4.1](https://www.etsi.org/deliver/etsi_ts/145000_145099/145008/09.02.00_60/ts_145008v090200p.pdf#page=51). | el71 | Ghidra A0A74FDC, A0BAEE00, A0BAD9C0, A0B1EA80, A0A6C65C | stock code and standard |
| 58 | **Full-rate speech quality.** A0BAE070 selects FACCH when presence is nonzero and status is 0 or 1. Presence with status 2 increments a separate failure count. Both use A0BB189A, which for modes 1 and 2 subtracts the integer eighth and sixteenth of the FACCH bit-error count. Without FACCH, A0BB1856 adds DSP word 0x188 through A0A75C92. A0BB18F8 adds the SACCH count to full and subset totals. A0BB1706 selects thresholds at A0CAF854 for modes 1 and 2. Their full and subset breakpoints agree with 24 × 378 + 456 and 378 + 456 coded bits respectively. [TS 45.008 §§8.3–8.4](https://www.etsi.org/deliver/etsi_ts/145000_145099/145008/09.02.00_60/ts_145008v090200p.pdf#page=50) specifies frames 52–59 for the TCH/F subset. | el71 | Ghidra A0BAE070, A0BB1856, A0BB189A, A0BB18F8, A0BB1706, A0BB148C | stock code and standard |
| 59 | **Half-rate speech.** Mode 8 at channel offset +0x1F maps to CHT 9 via A0C6B4B6 in A0A74FDC. It participates in speech error accumulation (A0BB1856) and selects A0CAF8FC in A0BB1706. All seven thresholds for each field agree with 24 × 211 + 456 and 2 × 211 + 456 bits. Mode 15 selects the same callback at A0BB1C10 but a different threshold table and CHT 10. PAR3 in A0A74FDC comes from +0x1C. The [dedicated schedule selector](gsm-l1.md#half-rate-schedule-selection) identifies +0x1C as the subchannel and distinguishes the two burst schedules. Stock HR calls confirmed CHT 9 and PAR3 equal to the assigned subchannel for both subchannels on both boards. See [TS 45.008 §8.3](https://www.etsi.org/deliver/etsi_ts/145000_145099/145008/09.02.00_60/ts_145008v090200p.pdf#page=50) for the different subsets. | el71 | Ghidra, addresses in row | static evidence only |
| 60 | **SACCH failures on TCH.** When A8F43594 is nonzero, A0BAE4AC tests buffer 0 through A0A75C9E. Status 0 or 1 leads to a block copy and two header updates. On failure it instead sets result 1 and increments A8EF4600. Both paths accumulate errors through A0BB18F8 and publish through A0A714A4. A0A75CBC writes status 3 when done, including when the scheduled read is disabled. | el71 | Ghidra `l1_take_sacch_result` A0BAE4AC | stock code |
| 61 | **The DSP ends a BCCH or paging block early when it has decoded it, and the stock stops receiving then.** In the idle receive job (step list A0C6A494, chosen by `setDec` FUN_a0982436 for job types 1, 3 and 4; CCH_RX UNK5/UNK6 1/1 for types 1 and 3, 2/3 or 2/2 for type 4, the paging block, `l1_cch_rx_burst_parameters`), the step of the first burst (A0A6F0DC → FUN_a0a6f6cc) arms FUN_a0a6f770 for that frame's mid-frame interrupt and the step of the second (A0A6F0EC → FUN_a0a6f6da) arms FUN_a0a6f78a. Each tests DSP_COM_STATUS bit 5 clear and word 0xDA's low nibble: **4 after the first burst** (`dsp_cch_status4_ready`), **8 after the second** (`dsp_cch_status8_ready`); if so it stops the receive (FUN_a0a73604: the TPU's TGER to the idle groups) and moves the job to its finish step (FUN_a0a719bc(9) → A0A6F118: `l1_finish_cch_rx` reads the CRC bit and the block, then the timing and AFC samples). Otherwise the job goes on with bursts 3 and 4 and the finish after the fourth. Traced (EL71, camped, `--trace-io TPU,DSP,SCCU`, 72.06–72.10 s): wake-up, two frames, CCH_RX `0007 FFFF 0000 …` at 72.0782, its one burst in the next frame, the mid-frame read of COM_STATUS 0 and word 0xDA = **0x0004** at 72.0870, the block `06 15 21 00 01 F0 2B …` (an empty Paging Request Type 1, CRC good) at 72.0875, BB_OFF and IDLE at 72.0921, the next sleep at 72.0967; 84 of 84 paging blocks in 30 s ended so (gdb: one CCH_RX from A0A6F319 and one finish from A0A6F127 two frame interrupts later each). The emulator runs the DSP's own code. **FW89** (siegsm `drx_early_block()`): the same two tests at the camp step of the block's first and second frames, in DRX, for its BCCH and paging blocks; awake it reads every block whole as before. Nibble 8 was FW89's "suspect" status: it is the two-burst decode. In the emulator FW89's DSP reads nibble 6 (busy) after the first burst (176 of 178 blocks; 4 twice) and 8 after the second (all): FW89's first burst doesn't decode alone where the stock's does; its receive path differs (gsm-l1.md fact 27). | el71 | Ghidra FUN_a0a6f770, FUN_a0a6f78a, FUN_a0a73604, FUN_a0982436, `l1_finish_cch_rx`; trace and gdb on the stock (2026-12-19) | verified (emulated) |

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
7. Ciphering: CIPH_KEY on pipe 2 (facts 9 and 44) once the network commands it, CIPH = the A5 algorithm's number; CCH_RX and CCH_TX keep CIPH 0xFFFF and carry the frame's counters, T1 included (fact 45). Verified in the emulator: the ciphered location update is accepted (`test/emu/gsmnet_cipher.py`). The [T1 correction](../gsm.md#calls-and-ciphering) fixed the second-block loss. Intermittent FACCH errors remain [open](../research/gsm-gap-list.md#network-regressions).
8. Packet channel (FW89's G2, `platform/gsm-l1/l1_pdch.c`), as the stock: BB_OFF once the camp's
   block is read, then at a frame start before a block's first frame words 2–4, words
   0x42A–0x431 and PDCH (fact 38) with the channel's USF, 8 until the upper layers' first data
   block names it (fact 39), and the frame moved onto the timeslot (fact 40). Every frame start:
   the downlink record of the block whose first frame was four frames before (fact 41); at the
   frame start two frames before each block, its uplink record or none (fact 42). Windows at
   timeslot 0's places: the receive and the monitor in every frame, the transmit in a block's
   four frames; word 191 0xFFFF (fact 29). No CCCH meanwhile. The release: the control block
   still to go goes, then BB_OFF, and at the next frame start the frame back on timeslot 0 (the
   frame after it skipped).

9. A traffic channel (`platform/gsm-l1/l1_tch.c`): DM_EST_REQ with chan_nr 0x08 | tn, BB_OFF, then
   TCH_26 (fact 34) in a frame interrupt, with the frame moved onto the timeslot
   ([gsm-l1.md](gsm-l1.md) fact 23). Every frame: the window, the FACCH presence flag 0x141 and status 0x143
   at the mid-frame interrupt (facts 36, 52), the SACCH's 0x151 in the frames after its block. Uplink: a
   FACCH block into 0x11D-0x128 and 0x11C = 1, confirmed eight frames later; the SACCH block (its
   L1 header from layer23) into 0x129-0x134 in the frame before its first. IDLE and the frame back
   on a release. A5/1 calls with FR and EFR have reached normal release in both
   directions (facts 44 and 50). AMR remains unimplemented.

## Open questions

1. The packet mode (facts 38–43, 47–48) handles CS-1 through CS-4 on one timeslot.
   CS-1, CS-2 and CS-4 uplinks have run on gsmnet. CS-3 has host coverage. Open: EGPRS (the
   coding word's other values, the records at 0x432), several timeslots (channels 1–3), the
   access burst records (types 4 and 5) on the PACCH, what words 0x42A–0x431 and 0x247 are,
   and what +0 of the downlink record holds.
2. TCH/F FR: facts 34-37 from T-EL71-TCH. Open in them: how the stock ciphers a traffic channel
   (the wrapper's CIPH is the constant 0xFFFF); what PAR2 and INIT are (4 and 3 in the
   trace, PAR1 identified in fact 57); whether the stock's fill frames every four frames matter (FW89 sends none and the
   network decodes its FACCH); what the voiceband commands of fact 37 carry. In the Osmocom
   network of 2026-12-09 the stock's own two calls failed their assignment in the BSC's view
   ("Assignment failed", the BTS's LAPD on timeslot 2 reporting N(S) sequence errors) while the
   stock's DSP words showed SABM, UA and I-frames exchanged: not explained. The callee (a stock
   S75) answered `ATA` with ERROR and was never assigned its channel.
3. Where the decoded block's 23 bytes start inside words 0xDB–0xE6, and the byte order.
4. The meanings of CCH_RX's UNK3–UNK6 and MODU_INIT's UNK7/UNK8 (bsp 0801.md lists them as open too).
5. Measurement reports: where the serving cell's RXLEV/RXQUAL for the SACCH come from (word 0x8A and
   the 0x87–0xBE block are candidates).

## PDCH assignment and USF changes on EL71

Ghidra A0BAF468 `l1_apply_pdch_channel_parameters` compares the current
schedule's four USF words at A8EF3A1A–A8EF3A20 (stride 0x26 selected by
A8F1A0EE) against A8F4362C–A8F43632. On a change it caches the words
and passes them to `dsp_start_pdch`. With identical channel parameters
it continues the active schedule without repeating the DSP command.
Together with fact 39 this places USF selection at assignment. An
unassigned single-block access uses 8, and allocated USF zero is valid.

The Osmocom uplink configuration includes per-slot USFs. Its public
L1CTL request carries only a reference, mask and starting time. The
in-process path must retain the assigned USF through retiming to the
new slot and keep the old parameters for the pending control reply.

SieGSM now sends the eight slot values in a private extension of the
in-process request. A single-block reservation carries FF to distinguish
it from USF zero. The driver programs 8 for that case. Host checks cover
the unassigned TN7 reply at FN 3193, the retune to TN2 with USF zero, an
unchanged assignment, a change to USF five and a canceled switch.

Before this change the `swp1-timed` S75 run had ARFCN 512, assignment
acknowledged at FN 3193 and starting time 3202. PCU 0 reserved ten TN2
uplink blocks from 3228 before the first nonempty DATA.ind at 3271.
It decoded 3271, 3276, 3284 and 3319 with BER10k zero. Only the last two
appeared in the sampled handset uplink log. The clock restart at FN 676
preceded this exchange. In the successful `retry3-packet` run the S75
first grant was 3293 and first decoded uplink was 3302. Both had a first
TN2 scheduling indication at 3215. These traces do not establish why
the earlier run lost more initial grants. Count the nonempty DATA.ind
records on the serving PCU when comparing new firmware.

### Preparing and committing dynamic uplink data

EL71 A0A6D01A `l1_build_pdch_slot_schedule` prepares 0x26 bytes at
A8EF3BC8. For an uplink assignment at +0x15C with mode zero at +0x162
it sets bits 0 and 2 at A8EF3BCE. For each selected slot in +0x161 it
writes the assigned USF from +0x166+TN at A8EF3BE2 + 2 × (TN − base).
A0A6D4CE `l1_install_pdch_slot_schedule` copies this to the active
schedule at A8EF3A00 + 0x26 × index. The USF words then start at
A8EF3A1A + 0x26 × index, as consumed by A0BAF468.

A0B16A9A `l1_classify_pdch_uplink_slots` returns bit 2 of the schedule's
word at +6 in its output at +0x10. For common data slots,
A0BAF792 `l1_stage_pdch_uplink_records` gets candidates from A0DA2EE6
`rlc_prepare_pdch_candidates`. With the flag clear it immediately
commits the requested count through A0DA2F14 `rlc_commit_pdch_candidates`
and selects the channels with A0B1FF72 `dsp_set_pdch_uplink_slot`.
With bit 2 set it saves the candidate count at A8F43694 and omits
both immediate steps. The data record itself still goes to A0B1FFF2.

For this deferred path A0BAFACC `l1_filter_pdch_uplink_slots` tests
each channel through A0B1FF84 `dsp_pdch_uplink_slot_enabled` (word
0x56A + channel differs from FFFF). It intersects the result with the
scheduled mask, excludes dedicated and special slots and saves the
data mask at A8F43696. A0BAFDF2 `l1_commit_pdch_uplink_count` counts
the set bits when candidates are pending, calls A0DA2F14 with that
count and clears A8F43694. The selection words observed in fact 42
do not by themselves establish which processor wrote each value.

In the two-phase `usf2-packet` run the EL71 on ARFCN 512 acknowledged
the assignment on TN7 at FN 3237. The first USF zero on TN2 at 3267
reserved uplink 3271. PCU 0 missed 3271 and 3276, then decoded 3280.
The S75 on ARFCN 517 acknowledged at 3280. PCU 1 also counted two
misses before receiving 3323. Both first uplinks were 43 frames
after acknowledgement. The first TN2 ticks were 13 frames late
(3258 for 3245 and 3302 for 3289), yet both preceded the first USF
grant. SieGSM requests a block for B + 13 using the USF decoded at B,
explaining the initial two unused grants. A prefilled candidate would
need the deferred commit semantics above to retain an ungranted block.

The 104-frame pair at A0C82A4C links A0C813E8 and A0C814B8.
The latter's entries 216 at positions 3 and 7 of each thirteen
frames run handler 116 (A0BAF792) and 123 (A0BAFCC0). For dynamic
uplink A0BAFCC0 schedules the TPU callback at tick 8000. A0BAFC02
calls A0BAFACC. At position 12 entry 219 instead follows 116 with
124 (A0BAFD58), calling the filter directly. In the first table
entries 187, 191 and 193 at positions 0, 4 and 8 all contain 107
(A0BAFDF2). Thus the selection is sampled during the staging frame,
before the first transmit window for the candidate. In SieGSM the
normal mid-frame handler follows tick 8000. The first block after
the idle frame can check the mask directly at staging.

### Dynamic selection on the paired emulator

The `selected2-single` one-phase run used SieGSM 135946b with the
EL71 and S75 on separate local cells. The last sampled channel-end
counters showed 34 selections from 767 candidate writes on EL71 and
62 from 146 on S75. These are cumulative snapshots at release. Some
traffic followed each phone's last snapshot.

For every uplink DATA.ind with SAPI 5 and payload type zero, extract
TFI from bits 1–5 of the second octet. On that PCU compare the most
recent assigned USF for the same TN and TFI against the low three bits
of the first octet in the preceding downlink DATA.req for that TN.
The preceding block starts four frames earlier, or five at a multiple
of 13. All 39 decoded EL71 blocks matched USF 0. All 68 S75 blocks
matched their assignments, 45 with USF 0 and 23 with USF 1. Use the
actual transmitted header even at a reserved poll. At FN 14664 and
21675 the S75 cell logged a free USF for polling but sent headers 48
and 40 hex respectively, both carrying USF 0.

This verifies the grant on each decoded data block. It cannot count
undecodable transmissions or establish successful registration. Only
S75 logged PDP Context Accept. The two-phase `selected2-packet` run
never reached dynamic data on either phone. Both reported zero data
candidates, and the two base stations logged 15 and 16 PC clock
skew events respectively.

## Eight-bit RACH on a cell with nonzero BSIC, 2026-12-20

For fact 17, the EL71 v45 eight-bit case at A0BAE92E and the E71 v45
case at A0BA0142 pass the same four values. The E71 call at A0BA0164
goes to A0A6B198. Its stores at A0A6B1A2–A0A6B1AE match the EL71's
A0A74F4E–A0A74F5A. The shared words, in write order, are as follows.

| Word | Eight-bit access |
| --- | --- |
| 0xCB | request byte |
| 0xCC | serving cell byte at offset 4, BSIC |
| 0xC9 | sequence selector 0 |
| 0xCA | 0 |
| 0xC8 | request type 1, written last |

The cell was an isolated OsmoBTS-TRX on DCS 512, with the default
pmb887x-emu, trxmux and an OsmoMSC external call endpoint. FW89
2329610d on EL71 registered with BSIC 0. With BSIC 47 it logged 19
RACH confirmations, no circuit assignment and no access burst on
the TRXD link. With the corrected layout the EL71 synchronized to
BSIC 47, received grants matching the location update and outgoing
call, and reached an active full-rate traffic channel. For each
captured access burst, libosmocoding gsm0503_rach_decode_ber on the
36 coded bits following the eight initial bits and 41 sync bits
returned the requested byte with zero errors using BSIC 47. This
also held for all 19 E71 bursts, including packet requests. The
arrival time is a separate measurement.

The original handset logs did not retain the decoded BSIC. They
establish the absence of matching grants in the trace. The nonzero
BSIC failure was reproduced independently. The new trace includes
the serving BSIC and request references. The platform test exercises
all 64 BSICs and 256 access bytes. The single-phone Osmocom call
test requests BSIC 47 so that neither the NCC nor the BCC is zero.
