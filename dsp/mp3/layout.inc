// SPDX-License-Identifier: MIT
// Memory of FW89's MP3 synthesis (doc/mp3-dsp.md). 32-bit values are two words, low half first.

.equ HOOK 00C4				// stub over the start code's last words; the idle loop's first nop calls it
.equ WORKER 1EB1			// resident: checks for a job from the idle loop
.equ SYNTH 1A5E				// the codec overlay: the job program
.equ OVERLAY_END 1E50

// XRAM kept between jobs (D:0A00-2A5F, cleared by a job with the reset flag)
.equ OV0 0A00				// IMDCT overlap, 576 values per channel
.equ OV1 0E80
.equ RING0 1300				// DCT rows: 32 columns of 32 entries (16 slots twice) per channel
.equ RING1 1B00
.equ STATE_END 2300

// XRAM scratch of a job
.equ Y 2300				// IMDCT outputs (18 values)
.equ Z 2330				// windowed outputs (36 values)
.equ E 2380				// folded DCT inputs, u[k] + u[31-k] (16 values)
.equ O 23A0				// u[k] - u[31-k]
.equ V_FLAGS 23C0
.equ V_NCH 23C1
.equ V_CH 23C2
.equ V_X 23C3
.equ V_OV 23C4
.equ V_RING 23C5
.equ V_BLOCK 23C6			// block type | mixed << 2
.equ V_SB 23C7
.equ V_XSB 23C8
.equ V_OVSB 23C9
.equ V_T 23CA
.equ V_POS 23CB			// address of this channel's ring position
.equ V_PCM 23CC
.equ V_DATA 23CD			// the next channel's data in the job
.equ V_LW 23CE				// this subband's long window
.equ V_BASE 23CF			// ring entry of age 0 in column 0
.equ V_SEGS 23D0
.equ V_VALS 23D1
.equ V_W 23D2
.equ V_BLK0 23D3			// block words of both channels: PCM overwrites the job
.equ V_BLK1 23D4
.equ SCRATCH_END 2400

.equ X0 3100				// the granule's spectrum, then its subband samples (576 values)
.equ X1 3580
.equ X_END 3A00

// XRAM tables and control, loaded once (D:62ED-6787)
.equ P43 6300				// q^(4/3) * 2^19, q = 0..255
.equ DCT 6500				// 32 rows of 16 cosines
.equ COLS 6700				// per window output: column offsets of ages 0 and 1
.equ PENDING 6740			// MAGIC while a job waits or runs
.equ DONE 6741				// jobs finished
.equ POS0 6742				// ring positions
.equ POS1 6743
.equ CONTROL_END 6744

.equ JOB 6820				// a job's words, then its PCM (D:681F-738B)
.equ JOB_END 7128

// YRAM tables, for the dual-operand multiplies (doc/hw/dsp-memory-map.md fact 22)
.equ WIN F580				// polyphase window: per output, 8 even then 8 odd ages
.equ IL F780				// IMDCT36, 18 x 18
.equ IS F8C4				// IMDCT12, 6 x 6
.equ LW F8E8				// long windows of block types 0, 1, 3 (36 each)
.equ SW F954				// short window (12)
.equ AL F960				// alias butterflies: cs, -ca, cs, ca
.equ YRAM_END F980

.equ MAGIC 4D33
.equ TOMCU DE10
.equ F_RESET 0001
.equ F_DEQUANT 0002
.equ F_MS 0004
.equ F_STEREO 0008
.equ F_DQMS 0006
