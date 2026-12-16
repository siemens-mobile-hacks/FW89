// SPDX-License-Identifier: MIT
// Layout of FW89's DSP FLAC decoder (dsp/flac/flac.asm; doc/audiod-decoders.md "FLAC on the DSP").
// Code from P:1A5E (D22); data in XRAM D:0A00-2A5F and D:3800-3A7F, which boot, PCM playback and
// the GSM layer 1 leave alone (doc/hw/dsp-memory-map.md facts 24 and 25); a command group's PCM in shared
// RAM.

.equ FW89_CODE 1A5E			// loaded with WRITE_PROG after the BRANCH
.equ ROUTE_FLAC_FRAME 1FE4		// trampoline of ID 53: P:1FC0 + 2 * (53 - 35)
.equ ROUTE_FLAC_RUN 1FE6		// trampoline of ID 54

.equ CH0 0A00				// first channel's samples, low halves (4608 words)
.equ FRAME 1C00				// window over the frame, big-endian words: FLAC_RUN moves the unread
.equ FRAME_END 2A60			// words down to FRAME and appends the ARM's next ones from OUT
.equ STATE_PAGE 0038			// variables and tables, D:3800-38FF
.equ MASK 3810				// MASK[i] = 0xFFFF >> i, i = 0..15
.equ MASK16 3820			// MASK + 16
.equ MASK32 3830			// MASK + 32
.equ FIXT 3820				// fixed predictors 1-4, four words each (row 1 at FIXT)
.equ COEF 3840				// LPC coefficients (32 words)
.equ WLO 3900				// predictor history, low halves (192 words)
.equ WH 39C0				// and high parts (192 words, to D:3A7F)
.equ HIST 0020				// history words kept in front of a slice
.equ OUT D380				// shared 0x380: input or interleaved PCM (480 words)
.equ BUDGET_MAX 0080			// samples a slice decodes, warm-up samples aside: a slice
					// adds to the stock code's interrupt latency (dsp-boot.md fact 16)
.equ APPEND_BUDGET 0040			// continuation decodes at most 64 samples plus warm-up
.equ APPEND_LIMIT 0120			// room left for 2 * (64 + 32) words
.equ TOMCU DE10				// bit 2 raises the DSP-to-ARM line 2 (INT_TOMCU2)

// Phases (V_PHASE)
.equ PH_SUB 0000			// subframe header next
.equ PH_PART 0001			// residual partition header next
.equ PH_RES 0002			// residual samples
.equ PH_VERB 0003			// verbatim samples
.equ PH_CONST 0004			// constant samples
.equ PH_DONE 0005
.equ PH_ERROR 0006

// Variables: offsets in STATE_PAGE (D:3800-380F and D:3860-388F; the tables sit in between).
// Values ending in D take 0x: dspasm reads a trailing d as decimal.
.equ V_PHASE 0000
.equ V_CHAN 0001
.equ V_NCH 0002
.equ V_ASSIGN 0003
.equ V_BPS 0004
.equ V_BLOCK 0005
.equ V_SBPS 0006			// the subframe's sample bits, wasted bits taken off
.equ V_SH0 0007				// output shift of channel 0 (mid/side: wasted + 1)
.equ V_SH1 0008				// of channel 1 (mid/side: wasted)
.equ V_MSH 0009				// mid/side: 15 - bps
.equ V_ORDER 000A
.equ V_LSHN 000B			// minus the LPC shift
.equ V_K 000C				// Rice parameter
.equ V_K2 0x000D			// k + 2
.equ V_K30N 000E			// k - 30
.equ V_TYPE 000F
.equ V_PLEFT 0060			// samples left in the partition or subframe
.equ V_PARTS 0061			// partitions left
.equ V_KBITS 0062
.equ V_ESC 0063
.equ V_PSIZE 0064
.equ V_END 0065				// last word the subframes may read
.equ V_WIDE 0066			// 1: samples need 17 bits
.equ V_CLO 0067				// constant subframe's value: low half
.equ V_CHI 0068				// and high part
.equ V_BUDGET 0069
.equ V_PTR 006A				// bit reader: word
.equ V_BIT 006B				// and MASK + bit
.equ V_RAW 006C				// escaped partition: bits per residual
.equ V_ESCF 0x006D			// 1: escaped partition
.equ V_ENTRY 006E			// prediction routine's entry for the order
.equ V_WPOS 006F			// next history slot
.equ V_OUTP 0070			// next output word
.equ V_PIPE 0071			// parameter words of the running command
.equ V_CNT 0072
.equ V_CNT0 0073
.equ V_CH0P 0074			// CH0 slot of the sample being output
.equ V_EMIT 0075			// output routine of the channel
.equ V_CBASE 0076			// coefficients: COEF or a FIXT row
.equ V_PFIRST 0077			// 1: next partition is the first
.equ V_TMP 0078
.equ V_TMP2 0079
.equ V_HI 007A
.equ V_Q 007B
.equ V_WASTED 007C
.equ V_HDR 0x007D
.equ V_SP 007E
.equ V_PREC 007F
.equ V_SB0 0080				// sample bits of channel 0 and 1
.equ V_SB1 0081
.equ V_EM0 0082				// output routines of channel 0 and 1
.equ V_EM1 0083
.equ V_FILL 0084			// end of the words in the window
.equ V_LIM 0085				// last word the reader may reach: V_END once the frame's end is in
.equ V_LAST 0086			// bit 0: end in window, bit 1: append PCM
