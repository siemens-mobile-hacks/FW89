# GSM layer 1: timing, TPU and interrupts

The TPU, its event windows and interrupts, the stock's layer 1 schedules (search, camp, dedicated,
packet, broadcast), idle neighbour ranking and paging, with what FW89 does about each.

## Summary

FW89's layer 1 runs the radio frame by frame with the TPU (time processing unit). The TPU counts
10 000 ticks per 4.615 ms TDMA frame. Each frame it executes a window of timed events from its
timer RAM. The events strobe RF telegrams to the HD155153NP, switch the front-end lines (T_OUT pins)
and raise the decoder signals that make the DSP sample, measure, receive or transmit. The ARM
publishes the next frame's window in a frame interrupt. It also sends the DSP its per-frame commands
on pipe 0 and reads the DSP's results from shared RAM.

This file covers the TPU, the interrupts and the order of a cell search. The other files cover the
rest:

- [gsm-l1-rf.md](gsm-l1-rf.md): HD155153NP telegrams, front-end and PA lines, rails, AGC and AFC;
- [gsm-l1-dsp.md](gsm-l1-dsp.md): DSP commands, shared-RAM buffers, results and ciphering;
- [gsm-l1-calibration.md](gsm-l1-calibration.md): calibration blocks, IMEI and SIM.

FW89's code that follows these facts is SieGSM's `platform/gsm-l1`; its test
`test/emu/gsm-sync/gsm_sync.c` ("FW89's test" below) is the smallest form: it finds the emulator's
cell and prints its BSIC and frame number.

**Traces used throughout:**

| Name | Command (`tools/emu/emu.py`) |
|---|---|
| **T-EL71-IDLE** | `start gsml1-el71 --device siemens-el71 --flash EL71v45.bin --accessory data-cable --trace-io TPU,AFC,RF,SIM,GPRSCU,DSP,VIC --trace-time`, about 45 s emulated: boot, cell search, camping on 001-01 (screen "CC 001 NC 01", GPRS icon) |
| **T-S75-IDLE** | the same for `--device siemens-s75 --flash S75v40lg1.bin`, with `GPIO` added; camped ("CC 001 NC 01") |
| **T-EL71-SIM** | EL71 as above with `--trace-io I2C,SIM,USART1` |
| **T-EL71-PMIC** | EL71 as above with `--trace-io PMIC` |
| **gsm-sync** | `third_party/siegsm/test/emu/gsm-sync/run.py` on both phones |
| **T-EL71-TCH** | the stock EL71 on the Osmocom network (`tools/gsmnet/gsmnet.py start --cells 2`, `emu.py start … --accessory data-cable --trace-io TPU,DSP --trace-time --gsm trxmux --sim-imsi 001010000001000`), `ATD1001;` twice: 57.16 s and 210.86 s emulated. The BSC assigned TCH/F on timeslot 2 both times |
| **T-EL71-IDLE-IO** | as T-EL71-IDLE with `--trace TPU,DSP,SIM,RF --trace-time` (register accesses too), about 10 s emulated: register accesses of the DSP shared RAM, the SIM and the TPU event log. The built-in cell on DCS1800 512, and the same with `--gsm-arfcn 700` and `--gsm-arfcn 30` |

Times in the facts are emulated seconds from reset. The traces are not kept. Emulated time is not hardware time: the latencies below are lower bounds. They show the
structure, not what a phone achieves.

## Facts

### TPU registers and RAM

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | The TPU is at 0xF6400000. Registers: CLC 0x00, RFCON1 0x10, RFCON2 0x14, RFSSCTB 0x18, CORRECTION 0x1C, OVERFLOW 0x20, INT0/INT1 0x24/0x28, OFFSET 0x2C, SKIP 0x30, COUNTER 0x34, CEAP 0x38, EAPT 0x3C, EAPB 0x40, TGER 0x44, PARAM 0x5C (bit 0 TINI, bit 1 FDIS), GSMCLK1/2/3 0x68/0x6C/0x70, RFSSC_SRC 0xE0, GP_SRC0–4 0xE4–0xF4, SRC0/SRC1 0xF8/0xFC (INT0/INT1). | el71, s75 | `third_party/hwdb/ip/ifx/TPU.cfg`; `third_party/bsp/lib/gen/pmb8876_regs.h` | from stock code |
| 2 | Stock init order, 0.136 s, PC A07FE5A4–A07FE640: CLC = 0x100, GSMCLK1 = 1 (K), GSMCLK2 = 4 (L), GSMCLK3 = INIT, OVERFLOW = 0x270F, OFFSET = 0, SRC0 = CLRR, INT0 = 0, INT1 = 0x7530, PARAM = TINI\|FDIS, then SRC0 = SRE\|CLRR. At 1.262 s the GSM start-up writes RFCON2 = 0, CLC, GSMCLK2 and GSMCLK3 again (PC A0A743A0–A0A743AC), and RFCON1 = 0x0001 (strobe active high, SSC clock idle low); RFCON1 is written 153 times in total, always 0x0001. | el71 | T-EL71-IDLE | verified |
| 3 | The counter runs at ftpu × K / L / 6. With fSYS = 52 MHz ([clocks.md](clocks.md) fact 6), K = 1 and L = 4 that is 2.1667 MHz, so OVERFLOW = 0x270F gives 10 000 ticks per frame, 4.615 ms (8 ticks per GSM bit, 1250 bits per frame). FW89's test measures a frame period of 4.5–4.73 ms over 100 frames on both phones. | el71, s75 | emulator `qemu/hw/ifx/tpu/tpu.c` (input clock / L × K / 6); gsm-sync test 9 | verified |
| 4 | The timer RAM is TPU RAM words 512–1023 (TPU RAM at 0xF6401000, one 16-bit value per 32-bit word). An event is 3 words. Word 0: bits 15:14 operation (0 REPLACE, 1 SET, 2 CLEAR, 3 TIMING ADVANCE), bits 13:9 group, bits 8:0 trigger bits 24:16. Word 1: bits 14:0 tick, bit 15 trigger bit 25. Word 2: trigger bits 15:0. SET and CLEAR replace trigger bits 11:0 and set or clear bits 24:12. A TIMING ADVANCE event's tick is a signed offset added to the following events' ticks. | el71, s75 | emulator `tpu.c` (`tpu_execute_event`, `tpu_run_events`); bsp `unit/dsp/hle/gsm-l1/gsm-l1.c:13-36`; T-EL71-IDLE decoded windows | verified |
| 5 | Trigger bits: 5:0 = RF telegram trigger (8 + slot); 10:6 = decoder: 1 EQON, 2 MONON, 3 SCON, 4 FCON, 5 clear EQON/MONON/SCON/FCON, 6 RXON set, 7 RXON clear, 8 TXON set, 9 TXON clear, 10–14 GP interrupts 0–4, 15 FRAME, 16 SYSMCU, 17 CODON set, 18 CODON clear; bit 11 ADCTRIG; bits 24:12 = T_OUT0–T_OUT12. Codes 21 and 22 occur in the stock's transmit window; their meaning is unknown. | el71, s75 | emulator `tpu.c:71-88`; T-EL71-IDLE (TX window at 8.0813 s) | from stock code |
| 6 | EAPB and EAPT give the window: the first event and one past the last, as event-word offsets from word 512. TGER enables groups, one bit per group (bit 31 = group 31). An event runs only if its group is enabled. EAPB, EAPT and TGER are double-buffered: a window written in frame N runs in frame N+1. The stock uses two banks: bank 0 at offset 0 and bank 1 at offset 0xFF (EAPB 0x000 / 0x0FF), alternating every frame. | el71, s75 | T-EL71-IDLE (EAPB alternates 000/0FF, PC A0A72572); emulator `tpu.c` | verified |
| 7 | The RF control RAM starts at TPU RAM word 64. A slot is 4 words: control, then up to 3 data bytes. Control bit 0 chains to the next slot (burst), bits 3:1 strobe, bits 5:4 = bytes − 1, bit 7 = 3.25 MHz SSC clock, bit 8 = clock phase, bit 9 = MSB first. Trigger 8 + n sends slot n. The stock uses slots 0–19 with bank 0 and 20–39 with bank 1 (triggers 8–27 and 28–47). | el71, s75 | emulator `tpu.c:33-47`; T-EL71-IDLE (`rf28`–`rf47` in bank-1 windows) | verified |
| 8 | CORRECTION sets the length of the current frame (value + 1 ticks); the frame after it is regular again. The stock writes it 3 times during synchronisation, at PC A098489C: 0x10E7 when the FCCH result arrives (7.0639 s), 0x0E8A one short frame later (7.0659 s), 0x3F8A when the SCH result has been read (7.0676 s). | el71 | T-EL71-IDLE | verified |
| 9 | INT0 and INT1 raise SRC0 and SRC1 when the counter equals their value. The stock sets INT0 = 0 (frame start) and rewrites INT1 = 0x2328 (tick 9000) every frame at PC A09848C4. During the FCCH-to-SCH handover it sets INT1 = 0x7530 (beyond the frame) at 7.0639 s. | el71 | T-EL71-IDLE | verified |
| 10 | The stock acknowledges the TPU interrupts by reading SRC and writing SRE\|SRR\|CLRR (0x7000), in TCM code at PC 0x0694/0x069C (SRC0) and 0x09B0 (SRC1). | el71 | T-EL71-IDLE | verified |

### Event windows

All from T-EL71-IDLE, decoded at each TGER write. `rfN` is trigger N; bank-1
windows use triggers + 20. The same windows appear in T-S75-IDLE.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 11 | **Power-up**: one event `TA g31 t0`, TGER 0x8000C000 (1.267–2.028 s). **Idle**: `SET g0 t0001 FRAME` and `SET g31 t7FF8 T_OUT0`. The last event `SET g31 t7FF8 T_OUT0` closes every window: tick 0x7FF8 is never reached in a frame. | el71, s75 | T-EL71-IDLE 1.267 s, 2.028 s | verified |
| 12 | **RF init** (2.0655 s, TGER 0x8000C00A, again at 2.0748 s with 0x8000400A): `SET g0 t0001 FRAME`, `CLR g3 t0004 dec5`, `CLR g3 t0190 T_OUT2,T_OUT3`, then `SET g3` slots 0–9 at ticks 0x07D0 + 100·n (one telegram every 100 ticks, 46 µs). In between, two windows with TGER 0x8000C000/0x80004000 and only groups 14/15 enabled. | el71, s75 | T-EL71-IDLE | verified |
| 13 | **Power scan** (2.079–6.97 s, first TGER 0x80004003, then 0x8000C003): four monitors per frame in group 1, at bases 0x0A10, 0x1000, 0x15F0 and 0x1BE0. Each monitor: channel telegram (slot 0–3) at the base, gain telegram (slot 4–7) at +0xAE, RXON at +0x182, MONON at +0x21A, `CLR` dec5 with the R4 telegram (slot 13) at +0x42A, RXON clear at +0x42C. Group 15 between monitors 3 and 4: T_OUT12 set 0x1A40, ADCTRIG 0x1AFE, T_OUT12 clear 0x1B08, GP0 interrupt 0x1BC6. The scan starts at GSM900 ARFCN 1 and lasts 4.9 s (about 1060 frames). | el71, s75 | T-EL71-IDLE | verified |
| 14 | **FCCH search** (6.985–7.06 s): `CLR g6 t0008 dec5+R4`, `CLR g6 t000A RXON`, `SET g1 t003C` channel (slot 3), `SET g1 t00EA` gain (slot 2), `SET g1 t01BE RXON`, `SET g1 t0256 FCON`, `CLR g4 t1120`, `CLR g8 t2E6C` (group 8 is beyond the frame). TGER 0x8000C041 prepares (only the group-6 clear runs), 0x8000C003 starts (group 1: receiver and FCON on) and 0x8000C001 holds (FCON stays on across frames). The stock starts the search in the frame it sends FC_INIT (7.0131 s) and holds it until the result (7.0639 s, 11 frames later). | el71, s75 | T-EL71-IDLE | verified |
| 15 | **SCH** (published 7.0639 s with CORRECTION 0x10E7, TGER 0x8000C003): `TA g10`, `CLR g6 t000A dec5`, `CLR g1 t000C dec5+R4`, `CLR g1 t000E RXON`, `SET g6 t0014 SCON`, channel 0x003C, gain 0x00EA, `RXON` 0x01BE, `SCON` 0x0256, `CLR g6 t051A dec5+R4`, `CLR g1 t075C dec5+R4`, `CLR g1 t075E RXON`, `TA g10`. | el71, s75 | T-EL71-IDLE | verified |
| 16 | **Normal-burst receive** (BCCH/CCCH, from 7.09 s, TGER 0x8000C801/0x8000C401/0x80004001): group 10: channel 0x003C, gain 0x00EA, RXON 0x01BE, EQON 0x0256, clear 0x075A/0x075C. Group 11: up to three neighbour monitors at bases 0x0A60, 0x1050, 0x1640 (same offsets as fact 13). Group 15: T_OUT12 0x1A90, ADCTRIG 0x1B4E, GP0 0x1C16. | el71 | T-EL71-IDLE | verified |
| 17 | **Transmit** (RACH at 8.0813 s, TGER 0x8010C44B): receive part as fact 16 in group 10, then group 1: R1 (slot 4) at 0x0EF4, TXON 0x0F34, T_OUT0 0x0F8C, CODON 0x0FFE, trigger bit 25 0x1014. Band select: group 2 sets T_OUT8 (RF_BAND_SW) at 0x1028, group 3 clears it at 0x102A. Groups 20/21: decoder 22 clear / 21 set, R3 telegrams (slots 14/15) at 0x1066/0x1068. Trigger 48 at 0x1076. T_OUT2 (group 2) or T_OUT3 (group 3) at 0x10C0. Trigger 49 at 0x1372. R4 at 0x13AA. T_OUT2,3 clear 0x13AC, TXON clear 0x13C6, CODON clear 0x13C8, then decoder 22, T_OUT0, T_OUT8 and bit 25 clear at 0x13CA. Groups 2/3 and 20/21 pick the band: GSM or DCS. TXON lasts 0x13C6 − 0x0F34 = 1170 ticks (146 bits). | el71 | T-EL71-IDLE | verified |
| 18 | The SDCCH phase alternates receive and transmit windows (TGER 0x80004441 / 0x8010C44B, 8.04–9.54 s). In idle the paging block is read every 102 frames. **A normal burst's transmit window** (the stock's first SDCCH burst, 8.4107 s) is the access burst's (fact 17) up to 0x10C0; then bit 11 set at 0x132A and cleared at 0x1334, decoder 10 set at 0x13F2, trigger 49 at 0x1552, R4 at 0x158A, T_OUT2,3 clear 0x158C, TXON clear 0x15A6, CODON clear 0x15A8, decoder 22, T_OUT0 and R4 clear at 0x15AA. TXON lasts 0x15A6 − 0x0F34 = 1646 ticks (206 bits) and CODON 0x15A8 − 0x0FFE = 1450 ticks (181 bits); the serving-cell monitor (0x1C52–0x20D0, slots 3 and 2) follows in the same frame. | el71 | T-EL71-IDLE (the io log at 8.4107–8.4136 s) | verified |
| 23 | **A traffic channel keeps the windows and moves the frame.** The stock starts the channel in the frame interrupt of T3 28, six frames after the receive of the last SDCCH block (T3 22): BB_OFF, the uplink buffer filled with a fill frame, TCH_26 ([gsm-l1-dsp.md](gsm-l1-dsp.md) fact 34), and in the same interrupt CORRECTION = 0x30D3 (PC A098489C, 13 us after the command's first word): the frame starting then lasts 12 500 ticks, so every frame interrupt after it falls on timeslot 2 of the air's frame, and the window is the dedicated mode's own, tick for tick: bank 0 EAPB 0x000-0x07B and bank 1 0x0FF-0x17A, TGER 0x8010C44B, INT1 0x2328. Receive in group 10 (channel telegram at 0x003C, gain 0x00EA, RXON 0x01BE, EQON 0x0256, off 0x075A/0x075C) with R4 at 0x075A; then an ADVANCE event for group 1 (0 at TA 0); transmit in group 1 from RF slot 5 at 0x0EF4, TXON 0x0F34, CODON 0x0FFE, the normal burst's end at 0x15AA (fact 18); the serving cell's monitor in group 6 at 0x1C52-0x20D0. No event lies after 0x20D0 and the ADC, GP0, band and PA events of the transmit window (fact 17) are all there: every frame receives, transmits and measures, and the idle frame of the traffic multiframe is transmitted like the others. The release (call 1, network's channel release): IDLE at 87.979378 s (PC A0A74DBA), CORRECTION = 0x445B at the next frame interrupt (87.984043 s), a frame of 17 500 ticks from timeslot 2, which ends on timeslot 0 of the frame after the next; then BCCH receives again from 88.107 s. | el71 | T-EL71-TCH | verified |
| 24 | FW89's `l1_tch.c` does the same: TCH_26 and CORRECTION = 10 000 + 1250·tn − 1 in the frame interrupt once the DSP took BB_OFF; IDLE at the release and CORRECTION = 10 000 + 1250·(8 − tn) − 1 at the next frame start, with the frame number moved past the skipped frame. With the windows left on timeslot 0 instead (no correction) the bursts would go out on the access channel's timeslot; with the correction, Osmocom's BSC logs the assignment as done (`gsmnet_call.py`). | el71 | `gsmnet_call.py` | verified in the emulator |
| 24a | **FW89 dedicated control on another timeslot.** The SDCCH subchannel selects the frames (and its SACCH). The low three channel-number bits select the slot within each frame. Use the frame shift of facts 23–24 for both directions, keeping fact 18's radio windows. For a change from slot a to b extend the frame by 1250 × ((b − a) mod 8) ticks. When b < a the next frame number is skipped. The common channels resume on TN0. An E71 on DCS 808 received immediate assignments to SDCCH/8 on TN1, including 0x69 (subchannel 5). This is a FW89 timing rule inferred from the traffic-channel trace and the assignment, without a stock E71 nonzero SDCCH trace. | E71, SGOLD and SGOLD2 | facts 18, 23–24, TS 48.058 channel number | FW89 implementation |
| 25 | **The ramp RAM** follows the 40 telegram slots: TPU RAM word 224 (0xF6401380) on, 0xD8 bytes (54 words) per uplink timeslot, one APC DAC value per word: a zero, 16 rising values, two zeros, 16 falling values, a zero, then a multislot transition run. The stock writes it at the frame start of every transmitting frame (PC A0A72652, LR A0984EDB in the frame interrupt); RF triggers 48 and 49 of the transmit window (fact 17) are taken to send its two runs (inference: the emulator ignores them). FW89 writes the first timeslot's the same way (`hal_tpu_ramp()`, `l1_tx_frame_ramp()`). | el71, s75 | [gsm-l1-calibration.md](gsm-l1-calibration.md) fact 36; T-G6-EL71, T-G6-S75 | verified (trace) |
| 26 | **The idle camp's downlink timing tracking.** Tracker T at A8EF4CD8 (pointer A0A78C88). Per received burst the block handler FUN_a0a6ec3a (job type at A8EF44EC+6: 1 level and timing, 2 level only, 3 level, AFC sample and timing) reads the channel copy's quality (+0x8F, × 0x7777 >> 16, A0B201AC) and timing word (+0x8C, A0B2019E) and calls FUN_a0a78b74(quality, toa): **when quality > 0x140, T+0x1C += toa and T+0x20 += 1** (T+0x14 keeps the minimum quality; A0B24548 gets both). The idle step A0A6ED66 (types 1 and 3; type 3 also runs the AFC update A0A7766A) and A0A6F530 call FUN_a0a78b9c, the update: **mean = (s16)sum / (s16)count, truncated (`__rt_sdiv` A0C195F0), 0 without samples**, then always FUN_a0984810(mean) and its bookkeeping (T+6 a skip counter, T+2/T+4 −= mean, T+0x14 = 5000). FUN_a0984810 adds the mean to the frame-timing struct A8EA2F40 +6 (and to +0xA when \|mean\| < [A0984A28]; +0x12 = \|mean\|); `tpu_frame_schedule_commit` A0984836 in the next frame interrupt writes CORRECTION = OVERFLOW + that sum at **A098489C** and clears it: the frame after the update is mean ticks longer. The same A0984810 → A098489C path carries the neighbour-timing moves (FUN_a0a6eae0/eaf0/eb7c/ebf4) and the sleep's frame-timing correction. In the emulator (EL71 v45, ARFCN 30) the stock writes 0x270E at 40.07 s and 0x2710 at 40.55 s: a one-tick dither around a zero the timing word resolves to about a tenth of a tick (the frame start's phase against the air: 9440.25 ticks). **FW89** (`l1_timing.c`, `l1_camp.c`): one sample per received burst of the BCCH and of the phone's own paging blocks, the update every 51 n frames with the AFC's, CORRECTION = 10 000 + mean through `l1hw_tpu_frame_ticks()`; held on a dedicated or the packet channel. Its CORRECTION alternates 0x270E/0x2710 every 102 frames in the emulator (phase 9440.35/9439.35: it dithers where the stock did once, the sub-tick phase being where each firmware started its TPU). Lines: `telephony: l1 afc track … timing=mean/samples frame_moves= frame_moved=`. | el71 | Ghidra FUN_a0a78b74, FUN_a0a78b9c, FUN_a0984810, A0984836, FUN_a0a6ec3a, A0A6ED66; emulator TPU traces | from stock code; verified (emulator) |
| 27 | **The timing tracking on a channel** (`l1_timing.c`, `l1_camp.c`). It uses the same tracker T, but its own sums, and moves the frame by two ticks at a time. *Each burst* (FUN_a0a789de): a quality above 0x140 adds the timing word to T+0x30 and one to T+0x2C; a sum above 26 000 (0x6590; only the positive side) sets the counter T+0x28 to 0x139. Whenever the count reaches 2^s (T+0x38, from 0, at most 8) the mean T+0x34 = sum >> s (arithmetic) and s grows by one; so the mean is over the first 1, 2, 4 … 256 words. When s has then reached the limit T+0x3C (2 at first), a mean within ±3 clears everything (A0A788FC: sums, mean, counter, s = 0, limit 2), any other raises the limit by one (at most 8). *Then the check* (FUN_a0a78a52, after every burst; on the packet channel once for a frame's bursts, A0A78ACC): the counter grows by the step T+0x24; from 0x138 on, a mean of 4 or more makes one frame 2 ticks longer and one of −4 or less 2 ticks shorter (A0984810, as fact 26), and everything is cleared. So an offset has to stay for 312 step units before each move. *The steps*: 1 on a traffic channel (mode 1, A0A78AF6: 312 bursts, 1.5 s), 9 on an SDCCH (mode 2, A0A78B0C: 35 bursts), 16 during an access (mode 3, A0A78B22, from A0BAE6DA and A0B18C66: 20 bursts), 1 on the packet channel (mode 6, A0A78B38: 312 frames). Each start clears everything; the idle camp's sums are cleared when the camp returns (mode 5, A0A78B4E, from A0A6F8CE). **FW89** does the same, and never writes a move into a frame whose length something else has changed (a channel's timeslot, a CBCH on another timeslot): it waits for the next one. In the emulator the mean stays within a tick, so no move is seen there. **Open: words 0x88 and 0x89** of channel 0 read about +15 and −15 in FW89's camp where the stock's read −1 and +1, at either of FW89's whole-tick timing states, so they are not the burst position. Ruled out: the receive window's events (identical, tick for tick), the CCH_RX parameters, the SCH arithmetic (fact 54 of gsm-l1-dsp.md), words 0x57A–0x57C (the audio path's, gsm-l1-dsp.md fact 19). Left: the camp gain (FW89's level 0x416, the stock's 0x3BD), words 0x8D/0x92 (stock 4, FW89 0) and 0x8E/0x93 (0xF001 against 0xF000). | el71 | Ghidra FUN_a0a789de, FUN_a0a78a52, A0A788FC, A0A78AF6–A0A78B4E, A0BAE6DA; emulator DSP RAM dumps | from stock code; open (0x88/0x89) |
| 28 | **The uplink window templates.** Each phone's stock keeps its transmit events as tables (op, tick, triggers; u16 each): EL71 v45 at A0CB9C16 (normal burst) and A0CB9D60 (access burst), S75 v40 at A0CF11A2/A0CF12EC, E71 v45 at A0CAD1EA/A0CAD340 (the next ones are the same with RF slots 0x20…, and a variant with the band groups swapped). Both bands' events are in each table; group 2 holds GSM900's (T_OUT8 set at 0x1028, the band pin T_OUT2 at 0x10C0), group 3 DCS1800's (T_OUT8 cleared at 0x102A, T_OUT3 at 0x10C0), the frame's TGER picks one (traced on ARFCN 30 and 600: 0x8010C44B on DCS). R3 and the PA strobe (decoder 22 cleared) are in group 20 on both bands; group 21's copies (decoder 21 set, R3's next slot, 2 ticks later) were not enabled on either band. Ticks (EL71 / S75 / E71): R1 0x0EF4/0x0EF8/0x0EF8, TXON 0x0F34/0x0F38/0x0F38, T_OUT0 0x0F8C all, CODON 0x0FFE/0x1002/0x0FE4, trigger 25 at T_OUT8 − 0x14, T_OUT8 0x1028/0x102C/0x102C (DCS +2), PA 0x102C/0x1030/0x1030, R3 0x1066/0x106A/0x0FEE, ramp 0x1076/0x107A/0x1072, band pins 0x10C0 both / 0x10C4, 0x10C6 / 0x10C4, 0x10C6, ramp down 0x1372/0x1376/0x1370 (normal 0x1552/0x1556/0x1550), TXOFF 0x13C6/0x13CA/0x13CA (normal 0x15A6/0x15AA/0x15AA), R4 0x1C before it (E71: R6 0x22 and R4 0x0A), T_OUT2/3 cleared 0x1A before it, CODON off 2 after, and 4 after it decoder 22, T_OUT0, T_OUT8 and trigger 25 cleared. A normal burst adds T_OUT12 set at 0x0F2E and cleared at 0x1334 and ADC reads at 0x0FEC (E71 0x0FD4, group 15) and 0x132A (group 1), decoder 10 at 0x13F2 (group 15); an access burst has none of these. **FW89**'s `l1_windows.c` follows the tables (port `l1hw_rf_tx_layout()`): in the emulator its first access and normal bursts match the stock's event for event on GSM900 and DCS1800 (EL71), as do the RF telegrams (R1 0x009881, R3 0x3F81, one R4), the ramp RAM (0xBA … 0x5AA) and the DSP's RACH words. | el71, s75, e71 | flash bytes at the addresses given; emulator TPU/RF/DSP traces | from stock data; verified (emulator) |
| 29 | **The timing advance is an ADVANCE event**, not moved ticks: each transmit window has `TA g1` before its events and another `TA g1 t0` after them (before the monitor). A0BAD9C0 → `l1_apply_timing_advance` A0B1ED44 → `tpu_write_tx_advance` A0A73FC6 stores −8 × TA at 0x3178, and FUN_a0a724a4 writes it into the ADVANCE event's tick (15 bits) when the window is copied: the TPU adds an ADVANCE's tick to the following events (fact 4; the emulator's `tpu.c` replaces the offset with each ADVANCE), so the burst goes out 8 ticks (one bit, 3.69 µs) earlier per TA step. `l1_win_tx()` does the same: ADVANCE(−8 × TA), the events at their nominal ticks, ADVANCE(0). (Adding to each tick instead makes the burst late.) | el71 | Ghidra A0A73FC6, FUN_a0a724a4, A0B1ED44; emulator `tpu.c` | from stock code |

## Interrupts and latency

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 19 | The stock routes no source to FIQ: no VIC_CON write sets the FIQ bit (bit 8), and the FIQ registers are never read. The TPU lines are ordinary IRQs: TPU_INT0 (VIC 119), TPU_INT1 (VIC 120) and VIC 114 (GP1, raised about 1435 times), all at priority 8. For comparison: DSP lines and USART RX 0x0A, SCCU 0x0B, USB/CGU/GPTU0 0x0E ([interrupts.md](interrupts.md): bits 3:0 priority, higher wins). | el71 | T-EL71-IDLE (`VIC`) | verified |
| 20 | The stock's frame work runs in two places: in the TPU interrupt shortly after frame start, which publishes the next window, and in the INT1 handler at tick 9000. From 2 s on, the next frame's TGER write lands at median tick 65 (30 µs after frame start), 99th percentile tick 446 (206 µs), maximum tick 811 (374 µs). The INT1 handler's TGER write is at tick 9003–9010. One mid-frame republish happens at tick 7213 (PC A0A73F30). A window must be complete before the frame ends (tick 9999). The hard deadline is the end of the frame; the first event the window needs is at tick 0x003C (fact 16). | el71 | T-EL71-IDLE (COUNTER read nearest the write) | verified (emulated time) |
| 21 | FW89's test publishes every window from the INT0 interrupt (VIC 119, priority 8). Measured by reading COUNTER: the handler is entered at tick ≤ 2 and its last TGER write is done by tick 48 at most, 36 on average (22 µs emulated). | el71, s75 | gsm-sync diagnostics | verified (emulated time) |
| 22 | **A transmit block's frames** (T-EL71-IDLE): the uplink block's words go to the DSP at the start of T3 36 (8.3998 s), CCH_TX at the start of T3 37 (8.4044 s, its frame carries no transmit window), and the transmit windows (TXON 0x0F34, CODON 0x0FFE) are in the four frames after it, T3 38-41 (8.4090-8.4248 s), which is where the DSP puts the bursts (fact 18's window). The emulator's BTS credits an uplink burst to the frame before the phone's: the stock's SABM lands on its SDCCH/4 block 37-40. FW89's camp publishes at INT1, so a window decided for `fn + 1` there runs in that frame's successor, and the stock's rule comes out of the plain block position. **Both RF banks carry the transmit slots** (R1 0x00045EF1 in slots 4 and 24, R3 0x0001FC0B 170 µs later; [gsm-l1-rf.md](gsm-l1-rf.md) fact 9): with the slots written into one bank only, the bursts in the other bank's frames go out on the receive tuning and are lost. | el71 | T-EL71-IDLE; emulator `--trace-log TPU --trace-io DSP --trace DSP.TCG` on the gsm-l1 test | verified |
| 35 | **No uplink block of a signalling channel stays empty.** Layer 1 asks layer 2 for each block when it is due and always gets one: the queued frame, else a fixed one. The SDCCH's and FACCH's (A0CE8DFA, for `l1_submit_cch_tx_block` A0BAE31E) is LAPDm's fill frame 01 03 01 2B… (A0DA5F7E); the SACCH's (A0CE8DC4, for A0BAE506 and A0BAE592, which put the power level and the timing advance in front) is 01 03 01 2B… behind that header (A0DA653C). DTX leaves out bursts of speech only (A0BB0B5C). In its trace of a sign-off every block of the SDCCH and of its SACCH goes out. FW89 does the same from layer 2's first block on the channel, the SABM. On the SACCH FW89 sends the last measurement report again in place of the fill frame: the stock's layer 3 has a new one for every block, FW89's can be late by one, and the network expects a report in each. After 20 SACCH periods (9.6 s) without any block of layer 3 FW89 fills nothing more and publishes no transmit window on any dedicated channel, a call's included (`l1_layer3_dead()`): its layer 3 is dead then, and the network releases the silent channel. | el71 | Ghidra EL71v45; trace | verified (emulated) |
| 30 | **The idle monitor rotation: each round the BA list once, then the serving cell.** Each idle monitor (three per monitor frame, two banks of three 0x12-byte slots at A8F1CA10, the ARFCN at +2; FUN_a0b1d908 fills them) takes its carrier from FUN_a0b1cea4: five lists of 0x18 bytes at A8F1B788 (+4 the round's quota, +6 the list's rotating index, +8 its size, +0x10 its items, +0x14 the carrier table: ARFCN in bits 0–10). It takes the current list (index A8F1C82E) while its quota lasts, counting it down, and moves to the next list with quota when it reaches 0; **past the last list (index 5) it takes list 0, which holds the serving cell** (one item: in the emulator the carrier 0x08AF, ARFCN 0xAF = A8F1E75C). The round is set up by FUN_a0b1cdde (from FUN_a0b1d84a ← FUN_a0a6f754 ← FUN_a0a6f262, a handler of the idle table at A0C6A488, entry at A0C6A544): FUN_a0b1c9ac clears every quota, gives the neighbour list in use (A8F1C82F: list 1 when it has items, else list 3; FUN_a0b1d230/FUN_a0b1d262) **its size as quota**, list 0 its size, then FUN_a0b1cdde clears list 0's quota and caps the neighbour quota at **6** while bit 0 of A8F1CADC \| A8F1CAE0 is clear (the stock camped in the emulator: 0 and 0x2822). So a round measures up to six BA carriers once each, continuing the list's rotation from round to round, and **every later monitor of the round measures the serving cell**. The serving cell's results go to the same handlers as the neighbours' (FUN_a0bb4cd8 from `l1_consume_tagged_monitor` A0B1D99A, FUN_a0bb4d66 from A0B1DB2A: the serving ARFCN branch, A8F1E768 when the serving record's count A8F1E5C8 is 1); the paging block's own bursts feed it too (FUN_a0b22c9a from the burst handlers FUN_a0a6ec3a and FUN_a0a6f42e, word 0x8A >> 2 through FUN_a0b20142). **The round's length**: in the emulator (stock EL71v45, built-in cell, BS_PA_MFRMS 2) the round counter (A8F1C850 high nibble, + 1 per FUN_a0b1cdde) steps every 0.94 s of STM time (11 rounds measured, 0.80–0.95 s with the polling's jitter), i.e. **every 204 frames**: four multiframes or two paging periods of this cell, not told apart (only BS_PA_MFRMS 2 was available). With the built-in cell's empty BA list every monitor slot measured the serving cell (all six slots 0x00AF). **FW89** (`l1_camp.c`): the free frames of the idle camp measure, in rounds of 204 frames, the next min(BA size, 6) neighbours, three a frame, the spare slots of the round's last neighbour frame and every later free frame's monitor the serving cell (its level to RXLEV and to the AFC learning's level variability), on every board; host `test_l1_camp_tx` (`check_monitor_round`). A neighbour's NEIGH_PM_IND still averages 8 of its samples. | el71 | Ghidra /EL71 FUN_a0b1cea4, FUN_a0b1d908, FUN_a0b1cdde, FUN_a0b1c9ac, FUN_a0b1d230, FUN_a0b1d262, FUN_a0b1d84a, A0B1DB2A, FUN_a0bb4cd8, FUN_a0bb4d66, FUN_a0b22c9a, FUN_a0a6ec3a, FUN_a0a6f42e, FUN_a0b20142; emulator RAM (`mon xp` A8F1B788, A8F1CA10, A8F1C82E, A8F1C850, A8F1CADC; STM_TIM0) | from stock code; verified (emulated RAM) |
| 31 | **PCS 1900 transmits in DCS 1800's band group, GSM 850 in GSM 900's.** TGER is the OR of the words at 0x3184 and 0x3188. The window builders take the first from the group table at A0CAFB30 (pointer at A8EA2F68) by layer 1's band index (0 GSM 900, 1 DCS 1800, 2 PCS 1900, 3 GSM 850); its transmit words are +0x78 0x80100007 (band 0), +0x7C 0x8010000B (band 1) and +0x80 0x8010000B (band 2), and band 3 takes band 0's (FUN_a0a73ffa). The multislot builder FUN_a0a72830 ORs +0xEC = 0x4 (group 2) for bands 0 and 3 and +0xF0 = 0x8 (group 3) for the others. So PCS 1900 clears T_OUT8 and sets T_OUT3 (fact 28). FW89 does the same. Not checked on the S75 and E71, whose templates have the same two groups. | el71 | Ghidra, the addresses given | from stock code; not traced on PCS 1900 |
| 32 | **The power scan's readings and their mean.** *Channels*: the ranges of the bands asked for (A0BB1DB0), one after the other, four a frame (A0BB1CF0); the frame that starts a new pass is marked (A0B19E5A). *The first scan since the start* runs for channels × 5 / 4 + 1 frames, at least 650 (5 is A8F1E780 for AGC 3): 847 channels, GSM 900, DCS and PCS, take 1,060 frames, the trace's (fact 13). *Every later one* (A8F439A1 set; A0B19EA6) makes one pass, then up to ten more over the channels with fewer than two readings. *A reading* (A0B23CEE): a negative word is dropped; any other moves the channel's gain (gsm-l1-rf.md fact 13) and is converted with the gain it was taken at (−dBm × 8, 0–1000). It counts only when twice its distance from the monitor reference is below a limit, the table A0C88D00 by A8F1E76C (A0B227D6): 96 (12 dB) in the first two passes, 256 (32 dB) from the third on (A0B23D7C counts the marks), so the readings of a gain that is still moving stay out. *The result* (A0B23C60): the sum divided by the count, in −dBm × 2, 1–250; 250 without a reading. At the highest gain (state 0xAD) A0B227D6 also takes the distance off a second time, which shows a channel weaker than the reference weaker still. **FW89** (`l1_sync.c`): the same passes, limits and mean for each range layer23 asks for, one after the other, without the 650 frames (they would come once for each range); a new pass waits until the last one's readings are in; the second subtraction is left out, because layer23 compares the level with the network's limits. | el71 | Ghidra A0BB1DB0, A0BB1CF0, A0BB1E32, A0B19E5A, A0B19EA6, A0B23CEE, A0B23C60, A0B23D7C, A0B227D6, A0B22488 | from stock code; verified (the frame count, T-EL71-IDLE) |
| 33 | **The search for a cell's FCCH and SCH**, step by step (`l1_sync_frame_step` A0A6BF00 runs one step a frame and adds the frame's length to the elapsed time A8EF396C). *Start* (A0A6BE3E): threshold 0x73, four tries, 6 frames of reception, then FC_INIT (MODE 0, the threshold, HYST 0x23) with the FCCH window from the next frame on (A0A6BE0E). *A try* (A0A6BD5A) lasts twelve windows. *Nothing found* (A0A6BF3A): the threshold goes down by 11, one try is gone, and FC_INIT goes out in the same frame. *An FCCH* (A0A6C070): the threshold becomes its quality (word 91) − 7, and the SCH is received a frame later, whatever the frequency. The threshold always stays within 0x6F–0x7D (A0A6BACC): so 0x73, then 0x6F after a miss, 0x7D after a good burst (the S75's second FC_INIT, gsm-l1-dsp.md fact 5). *After the SCH* (A0A6BC22): with a decoded SCH and a frequency within ±0x167 the search is over, and the frequency goes to the AFC. Otherwise FC_INIT goes out again and a try is given back, and: **(a)** if the SCH decoded, or this FCCH and the one kept from before are both valid and lie a FCCH distance apart (A0A6BB32: the times' difference modulo 51 frames modulo 10 frames is 0 or 1 frame within ±30 bits), the frequency goes to the AFC, the next try waits 6 frames, five more tries are given and this FCCH is kept; **(b)** else the AFC gets nothing, and the better one of the two is kept (A0A6BF98: this one if its quality isn't lower; else the kept one's quality goes down by 4, not under 0x6F). So one false burst never moves the frequency. *The end* (A0A6BAAA): no try left, or more than 0x120160 ticks (118 frames). **FW89** (`l1_fcch.c`, `l1_sync.c`) follows this. Its FC_INIT waits until the DSP has taken it, one or two frames. | el71 | Ghidra A0A6BF00, A0A6BE3E, A0A6BE0E, A0A6BD5A, A0A6BF3A, A0A6C070, A0A6BACC, A0A6BC22, A0A6BB32, A0A6BF98, A0A6BAAA, A0A756A0 | from stock code |
| 34 | **Where the frames are cut in that search.** The frame in which the FCCH's result is there is cut so that the next one starts 48 ticks before the SCH (A0A6BD5A). **Below 2500 ticks (0x9C4) the stock makes it a whole frame longer**, and so misses that SCH. The SCH's frame is then cut at 0x0E8A (A0A6C070), and **the long frame that puts the phone in step with the cell comes only after a good SCH** (A0A6BC22). After a bad one the frames stay where they are, so the next FCCH starts at tick 6320, ten frames on, and its SCH is received. **Traced**: one frame of the stock's power scan made longer (its adjustment word, DTCM 0x315A, through the emulator's gdb server) moves the cell's phase. A correction due at 2623 was written as such, and the SCH was good; those due at 2423, 1023, 31 and 9919 (the last a result that came a frame late) were written as 12423, 11023, 10031 and 9919, then 3722, 6271 or 6279, 3722, and the long frame: found with the second FCCH, 50 ms after the first. **FW89** (`l1_sync.c`) does the same. A phone that is put in step after a bad SCH finds each further FCCH at tick 48 of its frame: the frame to cut is then some 30 ticks long, the SCH window isn't out in time, and all tries fail. | el71 | Ghidra A0A6BD5A, A0A6C070, A0A6BC22, A0A6BBD0; emulator traces (`--trace-io TPU`) 2026-12-27 | from stock code; verified (emulated); host `test_l1_search` (`check_phases`) |

## Sequence

A cell search as the stock does it (T-EL71-IDLE) and as `gsm_sync.c` repeats it. The DSP side is in
[gsm-l1-dsp.md](gsm-l1-dsp.md).

1. Boot the DSP with the stock stream. Send the GSM set-up commands (gsm-l1-dsp.md fact 3).
2. RF pins, rails and AFC: gsm-l1-rf.md facts 1–4.
3. TPU: CLC, GSMCLK1–3, OVERFLOW 0x270F, OFFSET 0, INT0 0, SRC0 SRE|CLRR, RFCON1 1, RFCON2 0. Then
   the power-up window (fact 11), PARAM = TINI|FDIS, frame interrupt on.
4. Frame by frame: the RF init window (fact 12), two quiet frames, RF init again. The telegram slots
   0–9 hold the init telegrams while those windows run.
5. Power scan (fact 13). Per request, write four channel and four gain telegrams and set the
   monitor index (shared word 191) to 4. Publish the window in two consecutive frames and read
   words 196–199 in the third.
6. Pick the strongest channel. BB_OFF. Two quiet RF init windows, then one with TGER 0x8000C00A.
7. FCCH (fact 14): two prepare frames, FC_INIT, start, then hold until COM_STATUS bits 3 and 4 are
   clear and word 89 is 2.
8. In that same interrupt: CORRECTION = phase tick − 1, then publish the SCH window (fact 15). The
   next frame starts just before the frame after the FCCH burst.
9. Next interrupt, once COM_STATUS bit 3 is clear: CORRECTION = 0x0E8A. One interrupt later, read
   the SCH result (words 112–115 and 103).
10. From the SCH: BSIC and frame number. Then continue with the normal-burst windows (fact 16) and
    CCH_RX.

11. The packet channel ([gsm-l1-dsp.md](gsm-l1-dsp.md) sequence 8, facts 38–43): as the stock,
    the DSP's packet mode carries it from one PDCH command, and the TPU frame runs on
    the timeslot (as for a traffic channel, fact 23), so the windows keep timeslot 0's places:
    the receive and the monitor in every frame, the transmit in the four frames of a block
    whose uplink record is set. Every block is received and the uplink goes in consecutive
    blocks. A control block goes out in the block it was asked for or not at all, also when a new USF
    restarts the DSP's channel right before it ([DSP facts 64 and 65](gsm-l1-dsp.md)).
    A release of the channel keeps a control block still waiting (data blocks are dropped)
    and ends after it with BB_OFF, then the frame back on timeslot 0. The final Packet Downlink
    Ack/Nack is asked for a few frames before the upper layers let the channel go; if it were
    dropped, the network would keep the downlink TBF and address the next uplink assignment to a
    TFI the stack no longer knows. A RESET_REQ keeps the channel running
    until a block is read and stops the DSP right after it (BB_OFF, the frame back) with the idle
    window published at once, as the stock's stop step selects the idle groups before the same
    interrupt writes TGER (A0BAF178, A0A6FC6A); requests wait for it. OsmocomBB's app asks for that reset before every cell search
    (`modem_sync_to_cell`, after every TBF release): while the layer is camped
    (`gsm_l1_camped()`) `src/l1.c` holds the reset and answers the FBSB_REQ that follows, for the
    same cell, without a search, then replays the BCCH's cached SI1, SI3, SI4 and SI13 to layer 23.
    Access bursts on a combined cell go out in T3 4–5, 14–36 and 45–46 of the uplink's timeslot 0
    only (`l1_rach_frame_ok()`); the others belong to the SDCCH/4 there.

12. A traffic channel (`l1_tch.c`, fact 23): the assignment's DM_EST_REQ names it (chan_nr 0x08 | tn).
    The frame interrupt sends BB_OFF, then TCH_26 once the DSP took it, and moves the frame onto
    the timeslot with the stock's correction. From then every frame's window is the receive, the
    transmit (moved by the timing advance) and the monitor; the associated control channels are
    block buffers of the DSP ([gsm-l1-dsp.md](gsm-l1-dsp.md) facts 35, 36), read and written at
    the mid-frame interrupt. A release sends IDLE and moves the frame back at the next frame
    start; a channel asked for again on the same timeslot takes the command once more, on another
    timeslot it goes back first. The speech frames stay in the DSP.

## Comparison with the bsp

The bsp's `unit/dsp/hle/gsm-l1/gsm-l1.c` and `board/siemens-x85.c` (MIT) reproduce the same trace.
Where they differ from the stock:

| bsp | stock (T-EL71-IDLE) | FW89 |
|---|---|---|
| boots from its embedded `user-rom*.inc` | stock stream from flash | the stream bundled in the image (D12, D29, D124) |
| channel telegrams from a copy of the stock table at A0CAFCDA | table | computed (gsm-l1-rf.md fact 6): no Siemens tables in FW89 |
| initial FCCH search with FC_INIT mode 1 (0x21), then a refinement with mode 0 (0x23) | only mode 0 (`0000 0073 0023`) seen | mode 0 |
| sets COM flag 7 before an FCCH search; increments shared word 0x500 before BB_OFF | neither (COM_SET only 0x0001/2/4/0x200; word 0x500 written once, at boot) | neither |
| 16 scan passes, stride 8 (each channel about twice) | five passes in the first scan (4.9 s), two readings a channel later (fact 32) | the same, for each range layer23 asks for |
| phase tick = (start mod 1250) × 8 − 72 | from (word 90 − 6) × 8 plus frame-state terms (Ghidra `dsp_fc_get_start_adjusted` A0A754F4, `l1_sync_fc_result_process` A0A6BD5A) | the bsp's formula; the stock's other terms are not resolved (open question 2) |

## Cell broadcast on EL71

Ghidra, EL71v45. The RR process creator at A0D469FC registers
`RR_CBCh` as 0x4066 with callback A0DA7D34. The callback selects a
handler through A1001DC4 using the byte at A8F37930. A0DA7D5A sets
that state. The three handlers A0E39C30, A0E39C3E and A0E39C4E
dispatch six, four and nine messages respectively. A0D44ECC sends
message 0x0B to 0x4040 and enters state 2 when its guard permits.
A0D44E90 sends 0x0D to the same destination and returns to state 1.

The start guard calls `GBS_CountQueuedMessagesById` at A00919C2 with
0x4B. It walks the current process queue under the group lock, counting
matches returned by A0099D12, which checks the message ID and A0094C06.
A nonzero count suppresses startup. The dispatch tables at A100C3BC
and A100C3DC map 0x4B to `rr_cbch_reset_state_1` at A0D4508C and
`rr_cbch_reset_state_2` at A0D44F70 respectively. Both return to state
0 after state-specific cleanup.

In state 2, message 0x4A selects `rr_cbch_update_active_config` at
A0D44F7E. Failed validation or a zero word at A8F37E28 sends 0x0D and
resets to state 0. For valid input the handler compares 0x160 bytes
with the current configuration. An identical configuration leaves
reception alone. A change sends 0x0D followed by 0x0B with the replacement
configuration.

### Layer 1 receive schedule

In the EL71 Ghidra project, A098466A (`l1_create_state_machine`)
registers 0x4040 as L1_STATE_MACHINE. A0984552
(`l1_state_machine_dispatch`) indexes A0C6A904 by state and searches
the message and handler pairs at A0C6A98C. States 9 and 30 both
dispatch these requests. The separate A0985106
(`l1_allocate_controller_clock_client`) allocates the L1CTRL clock
client.

| Request | Handler | Effect |
|---|---|---|
| 0x0B | A0A71F30 `l1_cbch_start_request` | Calls A0B1EFE8 `l1_cbch_start` with the configuration pointer and sends 0x30000037 to RR process 0x4065 with that pointer. |
| 0x0C | A0A71F4A `l1_cbch_update_request` | A0B1F044 `l1_cbch_update` passes the low 16 bits of the argument to A098366C `l1_cbch_update_schedule`. It sets the active count to one, resets the cursor and replaces A8EA27EA. |
| 0x0D | A0A71F56 `l1_cbch_stop_request` | A0B1F062 `l1_cbch_stop` calls A098368E `l1_cbch_disable_schedule` to clear A8EA2894. The handler sends 0x30000038 to RR. |

A0B1EFE8 chooses frame 8 for configuration halfword +0x1A equal
to 8, otherwise frame 32. It subtracts the serving timeslot (byte
+0x1D through A8EF4440) from the configured timeslot at the same
offset. A negative difference wraps by eight slots and moves the
frame one earlier. A0983606 (`l1_cbch_set_schedule`) stores the
relative slot times 1250 at A8EA27C8 and the upper-half selection
(slots 4–7) at A8EA27EC. A0982436 uses these for decoder selector
5 with tables A0C6A4EC and A0C6A518 respectively.

The four scheduler entries at A8EA2850 start **one frame before**
the adjusted frame and are spaced by 51. For zero relative slot the
first entries are 7 or 31. A098254C compares them against the
multiframe index at A8EA29E4 times 51 plus A8EA29E6. It computes
the next distance modulo 408. Initially only the first entry is
active. On a match with no previously selected decoder, it selects
5 and expands to four entries when A8EA27EA is zero. A0983A56 also
advances the cursor and recomputes the distance. These are scheduler
times. The combined TN0 receive test below confirms the following
frame as the first burst on both emulated boards.

In the fetched Layer 23 sources, `src/common/sysinfo.c` parses the SI4
CBCH description and optional allocation. `src/common/l1ctl.c` excludes
both CBCH channel types from LAPDm. FW89 routes combined TN0 CBCH
blocks directly to its broadcast assembler. EL71 decoded frames 4928,
4979, 5030 and 5081, and S75 decoded 5336, 5387, 5438 and 5489.
Each sequence starts at frame 32 modulo 408. Both had good CRCs and
headers 20, 21, 22, 33 in hexadecimal. See the
[paired test](../gsm.md#cell-broadcast-on-the-combined-channel).

A098254C gives already selected jobs 0–4 priority over job 5. It
checks the closest upcoming job at A8EA27DA before dispatch. If job
2 or 4 is less than eight frames away, or any of A8EA281C, A8EA2820,
A8EA2818 or A8EA27F2 indicates a conflict, it reports the missed
opportunity through A0A71480 instead of starting selector 5.
On an SDCCH/8 cell the CBCH block at frames 8–11 overlaps the end
of the CCCH block starting at frame 6. A receiver that listens to all
CCCH blocks needs an explicit paging and access policy there.

### CBCH slot correction on EL71

A0982436 passes the relative timeslot expressed in TPU ticks to
A0A719F0. The first halfword of the queued job at A8EF44EC holds this
offset. The two receive tables start the block through A0A6F1BA or
A0A6F232. Both call A0A6F386 (`l1_apply_receive_slot_offset`), which
sets the pending correction to 9999 plus the offset. Count values in
this register are one below the frame length.

After the four receive windows the lower-slot table calls A0A6F1F6.
A0A6F39E (`l1_restore_receive_slot_offset`) requests 9999 minus the
offset and schedules INT1 for 9000 minus the offset. The upper-slot
table calls A0A6F242 instead. A0A6F3C8
(`l1_restore_receive_slot_and_skip_frame`) requests 19998 minus the
offset, steps the frame counters and calls A098254C. A lower-slot
restore cannot be used for slots 4–7. These are general receive
tables. [TS 45.002 table 3](https://www.etsi.org/deliver/etsi_ts/145000_145099/145002/18.00.00_60/ts_145002v180000p.pdf#page=85)
restricts SDCCH/8 CBCH to TN0–3. On the serving carrier TN0 already
carries CCCH, leaving TN1–3. OsmoBSC 1.15.0 `gsm_bts_get_cbch`
in `bts.c` searches only TN0–3. Configuring TN4 produced SI4 without
a CBCH description and the BSC rejected the broadcast command.

In an EL71 DSP trace on a two-cell Osmocom network, the SI3 control
description at F60011C0 (7.093121 s) has CCCH_CONF 1 and
BS_AG_BLKS_RES 1. The first CCCH block is reserved for grants
([TS 45.002 section 6.5](https://www.etsi.org/deliver/etsi_TS/145000_145099/145002/08.00.00_60/ts_145002v080000p.pdf#page=56)).
SI4 at F60011C2–F60011C6 (7.328506 s) describes fixed SDCCH/8
subchannel 2 on TN1 with the serving ARFCN. Layer 23 starts T3126 for
five seconds after access (`gsm48_rr.c`, both calls to
`start_rr_t3126`). An access request or grant wait therefore precludes
using this block for CBCH. A zero grant reservation leaves possible
paging at frame 6.

### Paging overlap with CBCH on EL71

EL71 v45 `l1_start_idle_paging` at A0B1F288 uses the nine block
start frames at A0C82D9C (6, 12, 16, 22, 26, 32, 36, 42, 46).
Offset 0x16 selects nine blocks when zero and three otherwise.
Offset 0x19 is the primary block index. For the extended page the
routine adds two to that index. Each wrap increments the multiframe
and resumes after the reserved blocks at offset 0x15.

A098313C `l1_set_paging_frames` takes the period at 0x14 (2 through
9 multiframes) and the primary multiframe at 0x18. A8EA27E0 receives
51 times the period. A8EA27DC and A8EA27DE hold the normal and extended
start frames minus one, each relative to its multiframe. A8EA286C
enables normal paging. A09831BE sets A8EA2874 to arm the extended
position separately. A098254C runs the due page before selector 5,
calls A0982436 with 4 or 3 respectively and clears A8EA2874 after
the extended position. Reserving both possible positions conservatively
also protects an extended page when its trigger has not been decoded.

A0B1F288 installs both positions from the idle cell parameters in
one call to A098313C. In FW89 the serving SI3 can be selected again
before L1 finishes returning from a neighbour search. The scheduler
discards paging updates outside camp. Wait for serving synchronisation
before advertising these positions to L1, even when the ARFCN and
paging group have stayed the same.

### CBCH decoder and delivery on EL71

The following addresses and function names are from the stock EL71
Ghidra project. This is a static trace. Live CBCH timing on a handset
remains unverified.

* A098254C decrements A8EA27EA and skips decoder 5 when that counter
  is positive. Otherwise A0982436 snapshots A8EF3F78 via A0A6FBEE
  before starting the job. Initially A0A6FB80 clears this word.
  A0A6F20E calls A0A6FBF4 after a completed block to set it to 7.
* For the lower relative slots, A0C6A4EC selects A0A6F1BA, which calls
  A0A6F2D4 (`l1_start_scheduled_cch_rx`) with the job in A8EF44EC.
  It uses the saved word at job offset 2. The upper-slot table A0C6A518
  selects A0A6F232 and A0A6F31A (`l1_start_cch_rx_zero_offset`),
  which forces zero. Both paths pass the selector at offset 6 to
  A0B19DDA (`l1_cch_rx_burst_parameters`). Selector 5 gives 0x0404.
  A0A74EAC splits this into two bytes. Thus the ongoing camp command
  on TN0 after a completed block is CCH_RX with 0xFFFF, channel TSC,
  2, 7, 0, 4, 4. See [DSP fact 6](gsm-l1-dsp.md).
* A0A6F566 (`l1_finish_cch_rx`) reserves a result via A0CE8D08
  (`l1_reserve_rx_result`). Success copies twelve words from F60011B6
  with A0A75D90 (`dsp_read_cch_block`) and sets result 2. CRC failure
  gives result 3 and increments A8EF45FC for selector 5. A0A714A4
  posts to 0x400A. The DSP status is acknowledged with 3.
* A0D43EE8 (`l1_drain_rx_results`) uses A0CE8CDC
  (`l1_dequeue_rx_result`) for the four-slot ring at A8EA3F2C.
  A0D43E98 (`l1_dispatch_rx_result`) uses table A0FF41C0.
  Entry 5, A0DA62E4 (`rr_forward_cbch_result`), sends 0x30000043
  on success or 0x30000029 on failure to 0x406A.
* A0DB1600 (`rr_sap0_dispatch`) uses A0DA6340 and table A10008E0
  to select A0DA6220 (`rr_copy_cbch_block`). It copies 23 bytes
  from payload offset 4. A0E3D9FE and A0E3D91C route success to
  0x4066 as event 0x39. A0E3B2BC routes errors as 0x40 in the
  supported RR states. In CBCH state 2, A0D44E26 (`rr_cbch_data_ind`)
  passes data to A0D9A914 (`rr_cbch_process_block`) when A8EFA864
  is zero. A0D44E3A (`rr_cbch_error_ind`) calls A0D9ABC4 instead.

### Block and subscription checks

* A0E28E88 (`cb_decode_block_header`) requires bits 6–5 to be 01.
  Bit 4 marks the final block. Sequence numbers 0–3 carry text, 8
  begins schedule handling and 15 denotes an empty block. A0D9A914
  checks the 23-byte length and compares the low three sequence bits
  against the multiframe index modulo eight via A0D8310E, except for
  15. A0E28EC2 (`cb_decode_page_header`) reads six bytes after the
  block header and rejects page or count zero and page above count.
  A0E28F08 (`cb_append_block_payload`) takes 16 bytes from offset 7
  in block zero and 22 from offset 1 thereafter.
* A0D40CB4 (`cb_accept_page_header`) checks for an unrestricted
  subscription through A0D40C8E. Otherwise A0D4091A
  (`cb_match_subscriptions`) walks 20-byte entries and A0D9A70E
  (`cb_find_cached_header`) tests all six header bytes for repeats.
  Bit 1 of the flags at A8EFA1D8 bypasses filtering. A0D40858
  (`cb_match_identifier`) uses header bytes 2 and 3 in network order.
  A0D4082E supports a callback or A0D40E68
  (`cb_match_identifier_range`), which uses inclusive limits and
  inverts the match for flag bit 2. Bit 11 additionally restricts
  the ten-bit message code to 0x2AA.
* A0D40894 (`cb_match_language_mask`) accepts any coding if mask bit
  15 is set. Coding group 0 selects the bit indexed by the low nibble,
  group 2 selects that bit plus 16, and group 15 accepts a nonzero
  mask. Other groups fail without the wildcard.

### CBCH early completion on EL71

A0D9A914 handles a null block (sequence 15), the final block and
rejected page headers. A0D9ABC4 (`rr_cbch_process_error`) handles
reception errors. A0D9A884 (`cb_remaining_pages`) derives the page
count remaining from octet 6 of the page header and the block index.
A0D9A2B2 calls A0D9A1DE (`cb_request_schedule_update`) and A0D9A8FC
(`cb_clear_partial_page`). The former sends 0x30000048 to 0x4066
unless the count is zero and block 3 has already arrived.

The state 2 entry at A100C40C dispatches message 0x48 to A0D44EAE
(`rr_cbch_forward_schedule_update`). It forwards the count to 0x4040
as request 0x0C. A098366C reduces the schedule to one position, resets
the cursor and stores the count. For zero, A098254C restores the
four-position schedule at the next first position. This permits
dropping the unused tail of a page without losing the next first
block. Nonzero counts can suppress entire later pages and require
additional handling.

### Whole-page skips and schedule messages on EL71

A0D9A914 branches to case 2 when A0D40CB4 rejects a page header by
subscription or duplicate match. The latter records repeated first
pages via A0D9A2D6 (`cb_count_rejected_first_page`). For a valid new
header at block zero, A0D9A884 returns the low nibble of header byte
5 minus the high nibble, the number of pages after this page. The
0x48 update reaches A098366C. While the count is nonzero A098254C
decrements it on each scheduled first block, even in the conflict
path, and does not start decoder 5. The first opportunity after the
count runs out restores the four-block schedule.

Sequence 8 has a different path. In this EL71 build the only callers
of A0D9A1D8 (`cb_schedule_decode_stub`), A0D9A2A8
(`cb_schedule_context_stub`) and A0D9A1DC (`cb_schedule_append_stub`)
are in A0D9A914 at A0D9AA92, A0D9AA9A and A0D9AAB6 respectively.
The first returns 3, the second returns zero and the last does nothing.
Case 5 therefore reaches A0D9A2BE (`cb_reset_schedule_reception`)
and requests zero more pages to skip. This build ignores schedule
payloads and listens again at the next first block.

### Broadcast payload lifetime on EL71

On completion A0D9A914 (`rr_cbch_process_block`) calls A0D40D48
(`cb_deliver_received_page`). A0D9A3B8 (`cb_copy_page_payload`)
copies 82 bytes from A8F36B10 into the page's own buffer at the
pointer in offset 12. Delivery to `cb_match_subscriptions` follows
the copy. The partial receive context and a delivered page have
separate storage. These functions do not set a lifetime for the
SieGSM API's latest complete bulletin.

## Idle camp on EL71

### Idle synchronisation between scheduled jobs on EL71

EL71 v45 A0B1AEA8, A0B1AEF6 and A0B1AF1C pass cell records and
modes 3, 5 and 1 respectively to A0983900 `l1_queue_idle_sync`.
It stores the cell at A8EA27FC and the mode at A8EA27C6 and sets
A8EA27C4. A0983918 `l1_cancel_queued_idle_sync` clears that flag.

With a pending request A098254C recomputes the schedule. It takes
the minimum frame distance at A8EA2872 + 8 × index across enabled
jobs 0 through 8, including CBCH (5). The sentinel 0x7FFF becomes
zero. It starts sync only when the current job is -1, the distance
is zero or greater than 17 and A8EF44DA, A8EA2810, A8EA2818 and
A8EA27F2 are clear. A0A71748 selects the queued record separately
from the serving pointer A8EF4440. A0A6FB0C `l1_start_idle_sync`
logs `aufsync` and enters A0A6C8B8.

For unknown timing (record +0x10 equals 0xFFFF), A0A6C710 clears
the unsuccessful-window counter and selects A0A6C61A
`l1_idle_sync_init_fc`. This sets up the band and channel and calls
A0A74E5E `dsp_fc_prepare` (signals 0x80) before A0A74E70
`dsp_fc_init(0, 0x21, 0x73)`. The latter writes command 1 and
serialises the parameters as (first argument == 0), third argument,
second argument. The idle neighbour words are 1, 0x73, 0x21.
The initial acquisition trace uses 0, 0x73, 0x23.
A0A6C57E schedules INT1 at 5000. A0A754E6 masks the low two
status bits from A0A754C6, which consults COM_STATUS bits 3 and
4 before reading the result.
A0A6C4DE `l1_idle_sync_check_fc` repeats the window until detection
or the twelfth failure. A0A6C3C4 reports failure and calls
`SwitchToIdle`. A0A6C33E schedules the inverse correction after
the SCH window and A0A6C31C returns to idle. The 12-window limit
applies to this idle search, independently of initial cell selection.

### Idle neighbour ranking on EL71

Ghidra, EL71 v45. These are the ordinary idle selection
paths. The packet branch at A0E39F1C also dispatches to A0EFB724.

* A0DAD2C6 stores the signed reselection offset in dB at cell offset
  0x15, ten times the temporary offset at 0x17 and penalty time at
  0x1B. A0DAD38E `rr_cell_normalize_penalty` maps 70 to 255.
  Penalty 31 clears the temporary term and negates the signed offset.
* A0DAC56A `rr_cell_calculate_c1` subtracts the positive part of
  allowed transmit power minus handset power from the reception margin.
  A0DAC5F0 `rr_cell_calculate_c2` preserves C1 in r0 and stores C2
  through r1's original destination. C2 adds the signed offset and
  subtracts the temporary term only while age at 0x20 is strictly
  below 20 times (penalty time + 1).
* A0DAFCAE clears age on insertion into the monitored set. A0DAFD0E
  clears it on removal. A0DB0528 sets the serving age to 620.
  A0DAF416 `rr_update_cell_ages` accounts for each elapsed 216-frame interval. A0DAF4CC
  `rr_cell_age_tick` saturates the age at 620 and decrements a separate
  positive holdoff at 0x1E.
* A0DB0342 `rr_cell_compare_candidate` requires C1 above zero. It checks the holdoff and compares
  C2 against the best score with an adjustment when the LAC at 0x22
  changes. A0E39E34 `rr_idle_rank_neighbours` clears byte 0x18 when the candidate fails and
  increments it on successive wins. A0E39F48 passes the larger of
  four and the integer quotient of 25 by the paging period (2 to 9,
  default 3). A0FBC694 divides r1 by r0. FW89 counts fresh measurement
  sets. Their cadence relative to stock still needs a two-signal test.

## Dedicated channels on EL71

### Timing advance at dedicated assignment

EL71 v45 A0BAD9C0 reads the new channel's timing advance at offset
0x13E and calls A0B1ED44 `l1_apply_timing_advance` at A0BAD9F2.
The latter skips 0x7F, bounds other values to 63, calls A0A73FC6
`tpu_write_tx_advance` with minus eight ticks per bit and updates the
channel chain through A0DAD7BA `l1_set_context_timing_advance`.
A0BAE506 uses the same field in the SACCH header. A0B1EA80
`l1_adjust_frame_for_timeslot` uses the previous applied TN and steps
the frame counter when the correction wraps below zero.

Layer23's `gsm48_rr_activate_channel` requests timing and power before
DM EST, so DM EST must not zero it. A failed assignment can send DM REL
and restore the previous control channel in the same scheduler turn
(`gsm48_rr_rel_cnf`). The previous shifted frame must be undone before
SDCCH takes over (host-tested). Physical burst
placement with propagation delay remains unmeasured.

### Dedicated monitor timing on EL71

In EL71v45, `l1_select_dedicated_schedules` (A0BADC94) selects by
channel type at +1A, subchannel at +1C and timeslot at +1D.
`l1_run_active_frame_schedules` (A0B1A998) and `l1_run_frame_schedule`
(A0B1AA48) index halfword schedules using the period at +8, phase at
+12 and counter referenced at +16. The sequence list at A0C7F4E0 indexes
handlers at A0C7E2B4. The following positions are relative to the shifted
schedule counter. They are **not** raw air frame numbers.

| Channel | Prepare / collect schedules | Period | Phase source | Positions without prepare | Positions without collect |
|---|---|---|---|---|---|
| SDCCH/4 | A0C7FCF0 / A0C7FC24 | 102 | A0CB9868 by subchannel, 4 apart within each half | 1–15 | 3–17 |
| SDCCH/8 | A0C7FE88 / A0C7FDBC | 102 | A0CB9870 by subchannel, 4 apart within each half | 86–100 | 88–101 and 0 |
| TCH/F | A0C804F2 / A0C80422 | 104 | A0CB9860, 13 times TN | 23–24 modulo 26 | 25 and 0 modulo 26 |

Handler AC, `l1_prepare_dedicated_monitor` (A0B1DD1E), calls
`l1_tag_monitor_two_frames_ahead` (A0B1DDD4). The due frame is the
counter at A8F1CABA plus two modulo 52. Its low two bits select one of
four 18-byte records at A8F1CA10. Offset +16 holds the due frame.
A0B1D476 selects a measurement through A0B1CEA4. A0B1DDC0 publishes
channel and gain with result slot zero at +12.

Handler A9, `l1_collect_dedicated_monitor` (A0B1DD4C), selects by the
current counter's low two bits. `l1_consume_tagged_monitor` (A0B1D99A)
reads the slot via A0B2074A only on a matching tag, checks freshness via
A0B20726, converts a fresh sample via A0BB4CD8 and invalidates the tag
with FFFF. Slot zero shares word 192 with the frame handshake. An
unconditional acknowledgement before collection would discard the fresh
sample. Neither schedule handler establishes that it is safe to enable
DSP monitor writes throughout an uplink block (see
[DSP facts 14, 22 and 29](gsm-l1-dsp.md)).

A0983DC4 (`l1_reset_schedule_counters`) clears the schedule counters
at A8EA29D0 onwards. A0983F52 (`l1_step_schedule_counters`) advances
the 104-frame traffic counter at A8EA29D0 and the 102-frame control
counter at A8EA29D1, wrapping with the 26 and 51 frame counters.

### Half-rate schedule selection

A0BADC94 selects channel type 2 using the active channel's +1C byte.
Zero selects the first schedule pair and nonzero the second. The phase
lookup at A0CB9860 rounds the timeslot down to an even number. The same
+1C byte is written to TCH_26 PAR3 (DSP_1018 low halfword) by
`dsp_start_tch26` at A0A74FDC. A0BAEEBC sets A8F43640 to 3 for type 2
and 1 otherwise before starting the traffic channel. This identifies
the role of PAR3 independently of the mode byte at +1F.

Both schedule pairs span 104 frames. In each 26-frame period the
AMR-only handler A0BAD4D0 is scheduled twelve times. It exits early for mode 8. The first schedule
(A0C805C2) runs it on odd positions 1–11 and even positions 14–24.
The second (A0C80762) is one frame later. The four associated
A0BAE2C8 calls occur at position 13 or 0 respectively. In the paired
prepare schedules (A0C80692 and A0C80832), the A0B1DD1E monitor
exclusions are 23–24 for the first and 11–12 for the second. Collection
skips the corresponding positions two frames later. For non-AMR HR, A0BB1832
(`l1_accumulate_half_rate_speech_errors`) reads speech error word 188
and retains its contribution for possible replacement by A0BB189A.
A0BAE070 processes the intervening FACCH or speech blocks. These two
handlers alternate with twelve calls each per 104 frames. A0BAE506
(`l1_submit_sacch_with_power_and_ta`) prepares SACCH at relative
position 10 or 23 respectively. A0BAE4AC takes the result at 91 or 0.

Two stock calls on the Osmocom network (`--codecs hr`) confirm the parameters. `half1`: TCH_H, TN2,
subslot 0, SPEECH_V1; EL71 at 33.336769 s (PC A0A750D6) and S75 at 35.432445 s (PC A0A5B26E) wrote
CHT 9 to F600100C, TN 2 to F6001014 and PAR3 0 to F6001018. `half4`: a fixed TCH/H on timeslot 2 with
subslot 0 taken, so the call got subslot 1; EL71 at 29.690610 s (A0A750D6, A0A750EC) and S75 at
30.457069 s (A0A5B26E, A0A5B284) wrote CHT 9 and PAR3 1, TN still 2. A VTY move to subslot 1 during
a call timed out in WAIT_RLL_RTP_ESTABLISH; neither phone issued a second TCH_26.

For type 2, read the speech count at each fourth traffic position in
the 26-frame cycle, accounting for the two SACCH/idle positions. In
the stock schedule A0BB1832 runs at offsets 4, 12 and 21 modulo 26,
and A0BAE070 at 8, 17 and 25. The latter uses A0BB189A on a FACCH
instead of A0BB1856. For mode 8 that removes the preceding speech
count saved in A8F4390C and adds the FACCH errors without full-rate
scaling. The A0BB148C reporting boundary is shifted by 13 frames
for the second subchannel. The prepare handler at A0A73B2E occurs on
the frame preceding the selected traffic or SACCH burst, alternating
between the two channels. In one 26-frame cycle subchannel 0 has the
even traffic frames before position 12 and the odd traffic frames
after it, plus position 12. Subchannel 1 has the other positions,
including 25. The speech subsets end at air positions 6 and 58 for
the first channel and 20 and 72 for the second, modulo 104. Exclude
speech replaced by FACCH from SUB per [TS 45.008 sections 8.3 and
8.4](https://www.etsi.org/deliver/etsi_ts/145000_145099/145008/09.02.00_60/ts_145008v090200p.pdf#page=50).

### Half-rate subset quality on EL71

A0BADC94 selects the extra 104-frame schedules through A0C829A4
(subchannel 0) and A0C829B0 (subchannel 1). A0B1A998 looks up
the entries at A0C7F4E0 and dispatches through A0C7E2B4. At
positions 8 and 60 of A0C80902 or 18, 26, 70 and 78 of A0C80AA2,
A0BB1954 `l1_count_subset_facch` calls A0A75C76 `dsp_facch_present`
to read word 0x141, independent of block status. A nonzero result
increments A8F438CC. A0BB1948 `l1_accumulate_subset_errors` adds
the most recent error count at 9 and 61 or 22 and 74 respectively.
The primary schedule delivers those speech counts at 8 and 60 or
21 and 73. FW89's result frame numbers are one less than these
schedule positions, as for FACCH (8, 17 and 25 in each 26 frames).

A0BB1706 selects A0BB1C10 `l1_hr_subset_stolen` for mode 8.
A0BB148C starts SUB with the SACCH count. When A8F438CC is zero
it includes both speech counts and uses A0CAF918, the 878-bit
thresholds. Any nonzero count selects A0CAF9DC, the 456-bit thresholds
for SACCH alone, for the entire period. FULL still counts the actual
traffic blocks, replacing the preceding speech count on FACCH/H.

### Uplink FACCH timing on EL71

At A0C7E330, handler 31 is A0BAE0C2 `l1_submit_facch_block`.
It writes through A0A75E06 and requests transmission through A0A74F5E.
A0BAE10A only primes the buffer during channel setup. In the preparation
schedules selected by A0BADC94 and run by A0B1A998, A0C804F2 calls
handler 31 at 1, 5, 10, 14, 18 and 23 modulo 26. The full-rate
timeslot phase is a multiple of 13, which preserves that set.
A0C80692 and A0C80832 both call it at 5, 14 and 23. The half-rate
phase rounds the timeslot down to even before multiplying by 13.

The stock EL71's `half1` and `half4` DSP traces
([above](#half-rate-schedule-selection)) start
TCH_26 on TN2 with word 2 equal to 88 and 6 respectively. For each
subsequent write, subtract the initial 2/8-frame extension before
rounding elapsed time to frames. Add this count to word 2 minus one
(the FW89 frame that issues TCH_26). All 265 and 199 writes to
F600123A and all 11 requests per call to F6001238 land on 5, 14 or
23 modulo 26. Writes to F6001252 land on 10 and 23 respectively.
The full-rate trace in [DSP facts 34 and 36](gsm-l1-dsp.md) has
word 2 equal to 54 and the first request four frames later, position 5.
These are preparation times, distinct from result availability.

### Idle FACCH buffer on EL71

A0BAEE3E calls A0BAF0FA during channel configuration. Its A0BAE10A
`l1_prime_facch_buffer` writes the block through A0A75E06 without
calling the request routine. A0BAEEBC starts TCH_26 and runs the
preparation schedule. A0BAE0C2 writes each scheduled buffer even
when there is no control traffic. It requests a transmission for type
zero or when A0BB0968 returns nonzero.

In the EL71 `half1` and `half4` traces, count complete sets of
twelve writes ending at F600123A by A062C6AC, including setup.
255 and 189 respectively contained the LAPDm fill frame, bytes 01
03 01 followed by twenty 2B bytes and a zero padding byte. None
had a following F6001238 request. Both calls had eleven other
blocks, each with a request, each followed at the next opportunity
by fill. For full rate see [DSP facts 34 and 36](gsm-l1-dsp.md).

### FACCH result acknowledgement

A0C80422 schedules A0BAE070 at positions 4, 8, 12, 17, 21 and 25
modulo 26 on TCH/F. Both half-rate schedules retain only 8, 17 and 25.
`l1_take_facch_result` (A0BAE070) tests presence via A0A75C3E. All
paths converge on A0A75C6E after A0A714A4, including speech with no
FACCH. The ARM writes status 3 to F6001286 at A0A75C72 even if the
presence word at F6001282 is zero. It leaves presence unchanged.

On EL71 from the first CHT 9 command through teardown, the `half1`
trace has 264 writes to F6001286 and only 10 reads there. The first
four writes occur at 33.374763, 33.411685, 33.453224 and 33.494763 s,
eight, nine and nine TDMA frames apart. The `half4` trace has 200
writes and 10 reads. A speech interval therefore requires an
acknowledgement even when no control block was returned.

### First SACCH result on a traffic channel

EL71 A0BADABA `l1_activate_dedicated_schedules` clears A8F43594 when activating dedicated schedules.
A0BAE506 sets it to FFFF at SACCH preparation, position 10 or
23 relative to the channel's timeslot pair. A0BAE4AC writes 3 to
the result status even if the flag is clear. In that case it skips
the status read, payload, quality and indication.

In `half1`, TCH_26 at 33.336769 s precedes the FACCH request at
33.402458 s by 13.983 frames after subtracting the TN2 extension.
The first F60012A2 acknowledgement at 33.476304 s has no preceding
status read. From 33.956304 s the reads repeat at 480 ms intervals.
In `half4`, the initial acknowledgement at 29.788613 s also has
no read. The first F6001252 preparation at 29.894781 s precedes the
first read at 30.268612 s. Across both runs 39 acknowledgements have
37 reads. Their schedule positions are 13 and 26 respectively on TN2,
one after the fourth burst. On FW89 the mid-frame result interrupt
runs before that following frame starts, as for FACCH.

### SACCH power and timing orders on EL71

On successful decoding A0BAE4AC and A0BAE546
`l1_take_sdcch_sacch_result` call A0B1EBD0 `l1_record_sacch_power`
and A0B1ED0E `l1_record_sacch_advance` before passing the LAPDm frame
up. They store the low five and seven bits at A8F1D5C0 and A8F1D5C3.
This applies to SAPI 3 as well as broadcast system information on the
dedicated channel. LAPDm's `send_rslms_rll_l3_ui` supplies RR with
these fields only for format B4.

In the schedules selected by A0BADC94, handlers 201 and 209 prepare
the target and apply the advance. Handler 202 moves the applied power
one level toward the target. Positions are relative to the schedule
phase. Half-rate uses 13 times the even timeslot in the pair. The
two control schedules have phase zero regardless of subchannel.

| Channel | Schedule | Period | Prepare and apply | Power steps |
|---|---|---|---|---|
| TCH/F | A0C804F2 | 104 | 103 | Every 13 from 0 |
| TCH/H 0 | A0C80692 | 104 | 103 | 0 and positions 13 and 25 modulo 26 |
| TCH/H 1 | A0C80832 | 104 | 12 | 13 and 25 modulo 26 |
| SDCCH/4 | A0C80020 | 102 | 35 | 13, 26, 36, 50, 64, 77, 91, 101 |
| SDCCH/8 | A0C801B8 | 102 | 10 | 11, 26, 38, 50, 65, 77, 89, 101 |

Handler 209 enters A0B1ED18, the shared tail of A0B1ED44. It skips
0x7F and clips values above 63 before updating the TPU and context.
A0B1EBE0 `l1_prepare_power_target` saves the pre-step level in
A8F1D5C1 and maps the order through A0C82D06. A0B1EC00
`l1_step_toward_power_target` changes the context level without
overwriting that snapshot. At HR0 position 103 the order of handlers
is 201, 209, 207, 202. A0BAE592
`l1_submit_sdcch_sacch_with_power_and_ta` and A0BAE506 use the
snapshot from A0B1EBDA and the applied advance at context +0x13E.

The EL71's `half1` and `half4` DSP traces pair
F60012A4 reads with F6001252 writes. At each of nine power order
changes, the immediately following transmitted header still reported
the previous level. At the eight changes with another report in the
recording, that next report caught up. Timing advance stayed at zero.

### Handover to another cell on EL71

RR's side is in [gsm-layer3.md](gsm-layer3.md#handover). Layer 1 gets it as separate orders: look for
the cell, start its channel, take the timing advance, or go back.

| Subject | What the stock does | Addresses |
|---|---|---|
| Finding the cell | the search of fact 33, whatever the kind of handover; the AFC starts it from its learned value, as every search | A0E3C2DE, A0B213A0 |
| Starting the channel | one frame with a set of its own, then the channel's schedules with access bursts in the uplink | A0BB07DE, A0BB0664 |
| TCH, uplink | TCH_26 runs from the first frame. Its RACH words are written again for every traffic frame; nothing goes out in the SACCH frame and the idle frame | A0C80F7E, A0C80FB2 (start); A0C80DE2, A0C80E16 |
| TCH, downlink | FACCH and SACCH are received all the while | A0C80C42, A0C80D12 |
| SDCCH, uplink | access bursts in the four frames of its own block, no SACCH | A0C8104E |
| SDCCH, downlink | its own block is received, the other frames measure neighbours | A0C8104E |
| The burst | the handover reference, coded with the new cell's BSIC, timing advance 0 | A0BB08D0 |
| How many | until PHYSICAL INFORMATION; exactly **4** where the advance is known and access is mandatory | A0BB0950, A0BB05F4 |
| Afterwards | the advance is taken and the normal schedules go on in the running multiframe | A0B1F20A, A0BB08B4, A0BB0638 |
| Cipher | set when the channel starts, nothing is done to it in between | A0BADF1A, A0BAF0FA |

**FW89** (`l1_handover.c`) does the same, with these choices of its own:

- The old cell's frame number and frame start are kept count of from the moment the channel is left.
  The way back needs no search: one frame of up to two lengths puts the phone on the old cell's frames.
- The channel is left where the DSP takes it: a TCH when no command waits, an SDCCH after a block, after
  30 frames in any case.
- Access bursts stop by themselves after 217 (a second on a TCH), should no order come.
- The AFC keeps the correction in use instead of the learned value, as FW89's other searches do.

### Neighbours during a call on EL71

The one frame in 26 without a burst of the call's own is too short for a neighbour's burst at an
unknown time. The stock makes it longer at the cost of the frame before it, in which only the call's
own bursts are left.

| Subject | What the stock does | Addresses |
|---|---|---|
| When | multiframe positions 12, 13 and 25: the idle frame of a full-rate channel on an even or odd timeslot and of the half-rate subchannels | A0BADF32, A0B160F8 |
| The frames | three steps: one frame before the idle frame, in it, and two after it | A0C81998, A0C819CC; A0B15D5C, A0B15D7E, A0B15DA0 |
| Their lengths | the idle frame starts **1948 ticks** early (0x4458 − 0x15AC − 10000) and is that much longer; its INT1 is at tick 10948 | A8F1A0E8 |
| FCCH | the DSP's search on pipe 0 with the words 1, 0x73, 0x21; the receiver is open from tick 598 to 0x2E6C, a frame and 160 bits | A0B16474, A0A73C9A, A0CB9A78 |
| Its place | (word 90 − 6) × 8 ticks, taken from −5 bits to 10000 + 32 ticks and clipped at 10000; COM_STATUS bit 3 means nothing found, bit 4 found | A0B15BA8, A0A754C6 |
| How often | up to **11** idle frames; by then every FCCH has gone by once | A0B15926 |
| SCH | two idle frames on, 52 frames, at the same place | A0B16454, A0A73CFC, A0CB99E8 |
| Taken as good | word 113 zero and the metric in word 112 not above 0xC, as in every SCH | `l1_check_sch_result` |
| Which cells | RR asks for the six strongest one after the other, 4 s each; three searches in vain drop a cell. A cell whose frame times are known is read at its next SCH without the FCCH search | A0DB00EE, A0D4540C, A0D461F6, A0DB0274 |
| SDCCH | its free frames are enough for the ordinary search of fact 33, held between two blocks | A0A6CABE, A0A6CCF8 |

**The search's DSP flag on SGOLD2.** EL71 A0A74E5E and A0A74E9A both pass 0x80 to
`dsp_signal_communication_flags` (A0A76344). It can wake the DSP, but A0A76356–A0A76358 test only
the low three bits and branch past **both** the COM_SET write at A0A7635E and the SCU interrupt
pulse at A0A76362–A0A76366 for this value. The 0x80 is also given to the command log at A0A763D0,
where it inhibits idle. The FCCH command itself (A0A74E70, called from A0B16474) uses flag 1
at A0A74E84, then waits for pipe 0 (A0A746E2, budget 100 STM ticks). Layer 1 keeps the DSP awake
across the channel. It leaves the preparation flag alone and tracks the command reply asynchronously.

**FW89** (`l1_neighbour.c`) uses the same frames, windows and limits. Its own choices:

- On SGOLD2 a traffic or packet channel starts preparing the next ordinary window at tick
  8576, after the monitor ends at 8398. The two shifted frames retain their own INT1 times.
  A frame start already past the stock's 2166-tick limit skips the search. The serving
  channel keeps its full frame. The TPU driver reuses unchanged event words and RF slots
  independently in the two banks, invalidated when it clears RAM. A transmit ramp is reused
  only for identical band, power level, channel correction index, antenna, set, battery and
  temperature inputs under the same calibration.
- At release `telephony: sacch missing=... crc_bad=...` distinguishes absent DSP results
  from decoded blocks the DSP marked bad. Both count towards radio link failure.
- Layer 1 picks the cell: of the six strongest in the last report the one searched longest ago. It
  looks for the FCCH each time, so that a cell takes up to 13 idle frames, 1.6 s, and all six 9.4 s.
- After an SCH that couldn't be read the rest of the 11 windows is used before the cell counts as
  not found.
- A search that can't have an idle frame (a change of frequency or of the channel is under way) starts
  its 11 windows again.
- Requests of the upper layers wait during the long frame, one frame at most.
- On an SDCCH nothing is searched: those connections are short, and the BSICs read in idle mode are
  used there.

## Packet channel on EL71

### Packet starting times on EL71

Ghidra on EL71 v45 identifies A0E118E0 `grr_set_tbf_starting_time`.
An absent starting time uses the receive time with a clear presence
flag. A present starting time sets that flag and takes one of two paths.

* Relative values use A0E3D40E `rr_expand_relative_tbf_time`. It adds
  four frames per block and one extra per group of three, then chooses
  a four- or five-frame offset from the current phase modulo 13.
* An absolute time goes through A0E3D3F6 `rr_expand_absolute_tbf_time`
  and A0E3D3C8 `rr_expand_starting_time`. A0D830B4 splits a frame
  number into groups of 1,326 and a remainder, A0D830CA combines
  them, and A0D83058 adds the resulting time with normalization.
  A0E105FC also calls A0E3D3C8 on the assignment path from A0E10688.

A0E3D348 `rr_starting_time_delay` reduces the current FN modulo 0xA5C0
(42,432). A numerically later target contributes its forward difference
only below 0x7C50 (31,824). A smaller target is in the next period when
the backwards difference exceeds 0x2970 (10,608). Equal times and older
targets give zero delay. The two branches are equivalent to accepting
a forward distance modulo 42,432 strictly below 31,824. This is specific
to a starting time. A request reference instead identifies an earlier
access burst.

An assignment on the PACCH without a starting time, or with one less than 13 frames ahead, starts at the block
12 frames after the message's or the next one after that (A0E0E23C), which is the third block after it.

The host tests `osmocom.rlcmac_sba_cycle` and
`osmocom.rlcmac_sba_wrap` reuse the S75 TN7 Immediate Assignment
with its 16-bit starting time set to zero. Sent 35 frames before the
reduced period or the hyperframe ends, the grant is for FN 42432 or
FN 0 respectively; the request-reference expansion would give 2673216 and
2630784, and no Packet Resource Request. `osmocom.rlcmac_sba_boundary`
also checks both sides of the cutoff and elapsed grants.

### Packet frame numbers at hyperframe rollover

EL71 A0D8D13E uses the 52-frame packet multiframe and groups of
13 frames, writes the adjusted frame modulo 0x297000 through its
argument and returns an index modulo 12. A0D8FF8C
(`gsm_forward_frame_distance`) subtracts the second frame from the
first and adds 0x297000 if the result is negative. A0D902D4 also
reduces a stored frame plus a displacement modulo 0x297000.

SieGSM keeps a running frame counter for the TPU. At the packet
interface, frame zero follows 2715647. A near-future request across
that boundary must still reach the DSP before its block, and a late
one from the previous hyperframe must remain late.

### Circuit paging during packet transfer on EL71

A0DA2C9C passes control blocks to A0E1C4D0. On the ordinary
control path A0E1BECC excludes type 0x22 (Packet Paging Request)
from the normal poll response. It sends message 0x60000000 with
the copied block to GPRS_GRR_PROCESS (0x40C1, created by A0D3A966).
A0D3A8BC selects the state via A0FF376C. For example, states 10
through 12 use A0D8C628. A0D90E20 selects forwarding for 0x22,
so A0D8C628 sends the block to GRR_NB_Process (0x40C2, created
by A0D8885C). Other states can discard a block, as in A0D8C94A.

A0E0A584 maps 0x22 through A10094AC to decoded type 0x0E.
A0E0BFE0 and A0E0BFB0 dispatch this type to A0D8ACF4. It walks
the count at +0x0B in 16-byte records starting at +0x0C.
For circuit service, A0CE97DE compares four TMSI bytes when the
location check A0CE981E returns zero. A0CE9718 compares a length
and the IMSI. Match types are 4 and 1 respectively. A0DADE34 stores
the channel needed and match type at A8F384D2 and A8F384D3.
The handler immediately sends 0x4000000D with arguments 4 and
the match type to 0x4064, the same notification as ordinary paging
requests 0x11, 0x12 and 0x13 in A0DAAC5A. Packet service instead
calls A0D8E844 to signal 0x40C5. This establishes when the page is
reported. It does not time TBF release or subsequent random access.

### Failed packet access on EL71

A0DADD42 starts an access and A0DADE6E follows each CHANNEL REQUEST sent: Max retrans + 1 of them,
then a timer of T + 2S slots (A0E3CF10). When it expires, A0E3C920 hands packet causes to A0E0FFC6.
The first failure starts the timer at A8F25AD0 for 13 s (the literal 0x0D at A0E100FC, in frames as
× 1300 / 6); the second in a row, counted by A0D91B28, sends 0xD0000015 with argument 1 to 0x4068
instead. A failed circuit access sends the very same message (A0E3C920), and it starts the same cell
reselection (A0DA9894): up to 10 s, any suitable cell, whatever its C2. No timer runs then.
A0D8BD5C clears the count when a transfer returns to the CCCH. An IMMEDIATE ASSIGNMENT REJECT
starts the same timer with its wait indication in seconds (A0E1005A). While the timer runs,
A0E0FF42 refuses a packet request.

The expiry of T3164 (A0D8B484) counts an attempt and releases the uplink TBF. That of T3168
(A0D8B49E) counts one too. During an access it releases the uplink TBF; otherwise the PACKET
RESOURCE REQUEST goes out again, and after more than three attempts (A0D8DF0A) the TBFs of both
directions are released. In A0E0EA90 the first argument is the cause and the second the direction:
0 uplink, 1 downlink, 2 both.

A channel request in a PACKET DOWNLINK ACK/NACK (A0D8E3AC) starts T3168 when the block is queued
(A0D8D326), not when it is sent. Layer 1 releases a block that is queued too late and tells GRR
nothing (A0A6D722). When T3168 expires with a request still wanted, the expiry only counts an
attempt, and the next acknowledgement carries the request again. The end of the downlink TBF stops
T3168 (A0E0EA90), and back on the CCCH the request starts an access (A0D8BD5C). A finished LLC
frame goes to LLC through a queue and a message (A0E1A5BA), so no poll answer waits for the layers
above.

### The packet channel's quality reports on EL71

A PACKET DOWNLINK ACK/NACK (A0E114C2) carries C, RXQUAL, SIGN_VAR and the interference of the timeslots
measured; a PACKET RESOURCE REQUEST (A0E11258) carries C and the interference, and SIGN_VAR unless it is
the second step of a two-phase access. A0B1C596 collects them, and each collection starts the means of
RXQUAL and SIGN_VAR anew.

* **C** is the filtered level of the power control (A0B1B6B8, −dBm × 8), rounded (+ 4, / 8), then
  111 − level within 0–63 (A0DB07A0).
* **RXQUAL** is the mean of the bit errors (word +0 of the downlink record,
  [gsm-l1-dsp.md](gsm-l1-dsp.md) fact 41) of the good blocks with this phone's TFI (A0B1C894, called with
  the marks of A0BB0156). A CS-4 block counts 60 errors (A0B20204). A0B1C8EA compares errors × 100 / blocks
  with 91, 182, 365, 730, 1460, 2919 and 5837 (A0C82BF8), which are TS 45.008's 0.2 % to 12.8 % of 456 bits.
  Without a block it is 7.
* **SIGN_VAR** (A0B1B134, A0B1B61E): of each block's bursts those on the BCCH carrier or those off it,
  whichever are three or four; the squared deviations from their mean in 1/8 dB, divided by their number
  less one; the mean over the blocks since the last report in steps of 0.25 dB², at most 63. Without a new
  block the last value stays. Entering the packet channel starts over (A0A7113C, A0B1B5AC); a value never
  measured is sent as 63.
* **I_LEVEL** (A0E111F2, A0E11D34) is present for a timeslot measured: 0 for interference stronger than C,
  else half the difference in dB, plus 1, at most 15.

**The interference** is the level of the channel's own carrier in the two frames of a 26-multiframe that
carry no block:

* Frame 12 (A0B1BDC6, only when the PTCCH has no burst for the phone in it, A0BAF732) and frame 25 (when the search for neighbour
  cells leaves it, A0BAF70C). A0B1BF04 takes up to four timeslots in a row from the lowest of the
  transfer's, none past 7.
* The window (event lists A0CBA324 and A0CB9F28, TGER groups 0, 6, 10, 31) has no receive. Group 10 holds
  four monitors at 0x003C + 1250 k on the channel's TPU frame: channel telegram at the base, gain telegram
  at +0xAE, RXON +0x182, MONON +0x21A, clear with R4 +0x42C, RXOFF +0x42E, all from one pair of telegram
  slots. Group 6 holds the neighbour monitor of the frame at 0x2134.
* Word 191 is set to 0 at the start of the frame before (A0B2072E, list 0xFF) and to 8 at the start of the
  frame after (A0B20740): the monitor of the frame before fills word 192, the four words 193–196, the
  neighbour's word 197. In all other frames the index is none of the eight, and the one monitor's result
  goes to word 192 ([gsm-l1-dsp.md](gsm-l1-dsp.md) fact 14).
* A0B1BF8A waits for both frames and takes the stronger level of each timeslot; the mean of the timeslots
  moves the measurement's own gain. A frame on the BCCH carrier doesn't count.
* A0B1BE1C averages them: first the sum of 2^(N/2) + 1 samples divided by 2^(N/2) (table A0C82BAC), so the first
  value is too high, then a running mean with the weight 2^(−N/2). N is the cell's N_AVG_I (A0B1C494); a new value
  starts over (A0A710AA). FW89 starts with the plain mean of 2^(N/2) samples.
* A0D8FFF4 hands a record on to the next transfer on the same carriers while it is younger than
  26 · 2^(N/2) frames (A0D903C2).
* A0A705B2 measures in idle too, but only on a list of channels that nothing in the image sends
  (A0B1FC40 and A0B1FC70 have no caller).

FW89 does the same with the TPU windows of the channel's one timeslot. It always runs the four monitors and
leaves out those past timeslot 7, runs no neighbour monitor beside them, and takes the results at the second
interrupt after the window's: word 191 one interrupt earlier tells whether the DSP had already counted the
four.

### Another cell during a packet transfer on EL71

**Levels.** Each frame of the packet channel has one monitor, at 0x1C52 in group 6 (prepared by A0B1DC5E).
Its carrier is the next one of a round over the serving cell's BCCH carrier and the neighbours (A0B1D5B4,
A0B1CEA4: up to five lists, the first with the serving carrier alone). The result (A0B1D99A, normally word
192) goes into a sum and a count for each carrier (A0B1CC00), so blocks sent or received don't interrupt the
measurements.

**Identity.** Frame 25 of each 26-multiframe searches a neighbour's FCCH and SCH the way
[a call](#neighbours-during-a-call-on-el71) does:

* A0BAF70C calls the same A0B160F8 as the call's A0BADF32, with the timeslot of the packet assignment. The
  steps, the lengths of the two frames, the DSP's words and the limits are therefore the call's. A search
  that goes on over a change of the timeslot moves its window by 1250 ticks a timeslot (A0B15CB6).
* The packet channel's prepare schedule (A0C814B8, period 104, run by A0B1A998) has A0BAF70C at its positions
  22, 48, 74 and 100, three frames before the idle frame. The position after each of them is the only one of a
  block without the monitor (A0B1DC5E): the frame before the idle one, which is cut, keeps the receive and the
  transmit alone, whether a search runs or not. At 10, 36, 62 and 88 A0BAF732 has frame 12, for the PTCCH or
  the interference, never for a search.
* A0B160F8 returns 1 when the frame is the search's. Only at 0, also while it waits for the SCH, does A0BAF70C
  give frame 25 to the [interference](#the-packet-channels-quality-reports-on-el71).

**FW89** searches the packet channel's frame 25 with the code of a call and the same choices. The interference
has frame 12 and the one frame 25 in which a search waits for the SCH. No search runs while the channel starts, ends
or changes; one that a new channel cuts off starts again there. The block before a search is read at the
middle of the long frame if it wasn't decoded at its start, in time for the uplink request with its USF.

**Choice.** A0E0D5D4 runs every 216 frames, about a second (timer message 0x35):

* With NETWORK_CONTROL_ORDER 2 (A0D905FC) the phone only watches the serving cell: more than 10 results in a
  row with C1 below zero (A0EFB8FE) are the loss of the cell.
* Otherwise 5 are enough, and the neighbours are ranked as in idle
  ([above](#idle-neighbour-ranking-on-el71)), but a candidate has to be better 5 times in a row (A0E39F1C,
  A0E39E34, A0DB0342). Its C1 has to be above zero. CELL_RESELECT_HYSTERESIS is added for every cell while GMM
  is READY (A0D8F10C), not only for one of another area; for some time after a reselection at least 5 dB
  (A8F38838). [TS 45.008](https://www.etsi.org/deliver/etsi_ts/145000_145099/145008/) 6.6.2 asks for the same.
* Either way message 0x70000023 (reason 3 or 4) goes to RR, which ends the packet channel
  (A0E0D6B6) and selects the cell as in idle. A cell that asks for it gets a PACKET CELL CHANGE
  NOTIFICATION first. A PBCCH's cells are ranked by C31 and C32 (A0EFB724).

### GPRS attach and PDP retries on EL71

* Attach: A0EF4670 sends the request again on T3310 (15 s), five times in all. A0EF3E2A counts the
  failed attempt; below five (A0D3A262) A0D39C96 starts T3311 (15 s), else A0EF4854 deletes the GPRS
  registration and starts T3302. A0D87BD0 gives T3302: the network's value, 720 s without one
  (A0E0A18C drops the old one when the element is missing).
* Attach reject (A0EF3E84): causes 3, 6, 7 and 8 end GPRS service, 11 to 15 wait for another network
  or area, all others count as a failed attempt.
* Moving, combined procedures and the SIM's files are in
  [gsm-layer3.md](gsm-layer3.md#registration-for-packet-data).
* Routing area update: T3330 five times (A0D874F8), T3311 between five attempts (A0D86AA8), then
  T3302 with the phone still registered. The reject is handled at A0D86B14: 9 and 10 attach again. LLC
  resumes at A0D86CB0, after an accepted update only.
* Detach by the network (A0E091E0): answered, then "re-attach required" attaches at once, an IMSI
  detach and cause 2 leave the phone attached, the other causes act as in a reject.
* Detach by the phone: T3321 five times, then the detach is taken as done (A0EF382A); a power-off
  detach waits for nothing (A0D868E6).
* PDP context: T3380 five times (A0D99164), then the failure is reported. Its end and its changes are in
  [gsm-layer3.md](gsm-layer3.md#the-end-of-a-session).
  A deactivation by the network is accepted (A0D996F0), an unexpected message answered with SM STATUS
  (A0D93BFA). The stock activates a context only for an application, never again by itself.
* A0D3CD80 gives the phone's own transactions the identifiers 0 to 6, and A0E0A7D6 encodes them with
  the flag bit 0: the first octet of the first request is 0x0A.

### Deferring RR establishment for pending packet responses

The EL71 path from `gprs_grr_match_packet_page` at A0D8ACF4 and
`rr_match_ccch_page` at A0DAAC5A shares `rr_save_page_match` at
A0DADE34. A0D446DC registers 0x4064 as MM_Sublayer. For example,
A0D44C04 in state 0x13 dispatches through A0D44618 and A0FF420C.
Substates 1 and 2 handle event 0x0D through A0E38044. With argument
4, A0E3613C `mm_send_rr_establish` sends 0x30000002 with arguments
2 and 0 to RR (0x4065). A0D42F4E then sends 0x3000000D to GMM
(0x40C5, registered by A0D85F94). In substate 3 A0E38078 excludes
the TMSI match. This is a specific accepted-page path.

* A0D46B08 selects RR states 19 and 20 through A0FF4358. Their
  event tables A0FFDDD4 and A0FFDE3C route 2 to A0D8F6D6
  `rr_defer_establish_for_packet_release`. A0E3C86E checks access
  and saves the arguments. A0D8E7DA returns zero, so A0D8F2E0 sends
  0x60000024 with reason 8 to GRR_NB_Process. RR puts the original
  0x30000002 back with GBS_PendMessage.
* A0E0B26C and A0E0B2CE retain the higher priority and send
  0x6000000B to GPRS_GRR_PROCESS. For reason 8 in states 6 and
  9 through 12, A0D8BEEA `gprs_grr_handle_release_request` sets
  both A8F256E8 and A8F256EC, with A8F256DC and A8F256DD both 2.
  If responses have drained it calls A0E0EA90(2, 2) immediately.
  Otherwise A0D93194 starts a 100-tick watchdog.
* A0D8D890 `gprs_grr_responses_drained` requires the counter at
  A8F25828 to be zero and A0D8E566 to find no active timer in the
  ten scheduled-response slots at A8F2592C. A0D8D23A and A0D8D326
  increment via A0D8D22C after A0E1CE10 accepts a record. A0D8CB18
  decrements via A0D8D880 and, when its argument is 1 and the guard
  clears, stops the watchdog via A0D931AA. A0E0F87E then rechecks
  the flags and guard. With both flags set and A8F25720 zero, it
  posts 0xC0000028 to GRR with direction 2 and reason 2.
* In states 10 through 12 watchdog event 0x4D calls A0D8B6A6.
  When A8F25720 is zero this diagnoses the timeout, resets the
  outstanding count via A0D8CD2E and calls A0E0F87E again. The
  scheduled-response timers still participate in the check.
* A009258A GBS_StartTimer passes 100 to A0097AA2 unchanged. That
  routine passes nonzero counts directly to NU_Reset_Timer at
  A009E8FC. IRQ branch 0000025C goes to 000006C8, which increments
  A8E2A574 (GetSessionAge), decrements the timer counters and runs
  the TPU INT0 handler once per frame. At nominal timing the guard
  spans 100 × 60/13 ms, about 462 ms. It applies to in-flight work.
  The page itself has already been delivered to MM.

The corresponding queues in FW89 are the scheduled poll nodes in
libosmo-gprs `sched.ulc` and the control blocks already handed to
the driver. On both boards `l1_pdch.c` drains pending control and
active blocks in PHASE_RELEASE, matching confirmations by the requested
frame. This describes queue ownership. It does not establish that a
specific transmitted response reached the BTS.

## Open questions

1. What decoder codes 21 and 22 do in the transmit window (fact 17). Triggers 48 and 49 are taken to
   send the PA ramp (fact 25). The emulator models none of them
   ([gap](../emu-gaps/2026-12-06-tpu-tx-decoders.md)).
2. The stock's FCCH-to-tick formula: CORRECTION 0x10E7 for start 0x2E15. The bsp formula gives
   0x10CF, 24 ticks (3 bits) earlier. On hardware, measure the SCH equalizer position
   (word 103) with both.
3. The real latency budget on hardware: emulated time runs the handler too fast. The stock's
   design suggests the budget: the window is published within about 400 µs of frame start, and
   the second handler runs at tick 9000.
4. Group 14 is enabled in most windows (TGER bit 14), but no event uses it.
