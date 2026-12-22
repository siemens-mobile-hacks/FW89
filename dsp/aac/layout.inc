// SPDX-License-Identifier: MIT
// Memory of FW89's AAC-LC synthesis (doc/aac-dsp.md). 32-bit values are two words, low half first.
// The worker, its control words and the direct output FIFO are MP3's (dsp/mp3/layout.inc): the
// job program replaces MP3's in the codec overlay, and its memory doesn't overlap theirs.

.equ SYNTH 1A5E				// the codec overlay: the job program
.equ OVERLAY_END 1E64			// SBC or local EQ follows

// XRAM kept between jobs (cleared by a job with the reset flag)
.equ OV0 0A00				// overlap: 1024 PCM values per channel at half scale, 16 bits
.equ OV1 0E00
.equ STATE_END 1200

// XRAM of a job: the spectra, then the transforms in place (1024 values per channel)
.equ X0 1200
.equ X1 3100
.equ X1_END 3900
.equ C 3900				// overlap of one short window with the next, by position & 127
.equ C_END 3A00

// XRAM tables, loaded once (D:1A00-235F, D:6300-66FF)
.equ SO 1A00				// sin(pi (2n + 1) / 4096), n = 0..1023: the long sine window
.equ SE 1E00				// sin(pi m / 1024), m = 0..512
.equ KBDS 2001				// the short KBD window's rising half (128)
.equ P43_HIGH 3A00			// q=256..351, through D:3ABF (memory map fact 25)
.equ P43 2081				// q^(4/3) * 2^19, q = 0..255
.equ FRAC 2281				// 2^(i/4) * 2^14, i = 0..3
.equ ONE 2285				// 7FFF: a window of ones
.equ ZERO 2286				// 0000: a window of zeros
.equ SHAPES 2288			// per window length and shape: table address and step
.equ TPL 2290				// per window sequence: first run and number of runs
.equ RUNS 2298				// window runs, 4 words each
.equ PARAMS 2368			// transform parameters, long then short: V_M to V_BLK
.equ SLOTS 2376				// window slots: address and step of each (6 x 2), the last two
					// fixed (ONE, ZERO), the others set per channel
.equ TABLES_END 2400
.equ KBDL 6300				// the long KBD window's rising half (1024)
.equ KBDL_END 6700

// Variables of a job (D:6700-673F), addressed through the data page V_PAGE
.equ VARS 6700
.equ VARS_END 6740
.equ V_PAGE 0067
.equ V_FLAGS 0000
.equ V_NCH 0001
.equ V_CH 0002
.equ V_X 0003				// this channel's spectrum
.equ V_DATA 0004			// the next words of the job
.equ V_WIN0 0005			// window words of both channels: PCM overwrites the job
.equ V_WIN1 0006
.equ V_TNS0 0007			// TNS words of each channel in the job, and their counts
.equ V_TNS1 0008
.equ V_TNSN0 0009
.equ V_TNSN1 000A
.equ V_CNT 000B				// a channel's values, segments and patches; stereo bands
.equ V_SEGS 000C
.equ V_PATCH 0x000D
.equ V_FIRST 000E			// a segment's, band's or filter's first coefficient, length and
.equ V_LEN 000F				// windows still to do
.equ V_WINS 0010
.equ V_A 0011				// twiddle factors: alpha, beta, -beta
.equ V_B 0012
.equ V_NB 0013
.equ V_Y 0014				// the DCT-IV: its values, size, input shift
.equ V_M 0015				// (V_M to V_BLK: one of the PARAMS)
.equ V_E 0016
.equ V_PF 0017				// pre-twiddle tables: first sine, step, first cosine
.equ V_FS 0018
.equ V_PB 0019
.equ V_QS 001A				// post-twiddle step
.equ V_BLK 001B				// transforms in the frame
.equ V_I 001C
.equ V_J 0x001D
.equ V_H 001E				// FFT stage: butterfly span, its words, stride, twiddle step,
.equ V_H4 001F				// butterflies per twiddle
.equ V_STR 0020
.equ V_TS 0021
.equ V_JN 0022
.equ V_T 0023
.equ V_PA 0024
.equ V_N 0025				// complex values of the FFT
.equ V_OV 0026				// this channel's overlap and PCM
.equ V_PCM 0027
.equ V_RUN 0028				// window runs: the next, how many left, the run's words
.equ V_RUNS 0029
.equ V_RW0 002A
.equ V_RW1 002B
.equ V_RW2 002C
.equ V_P 0x002D
.equ V_TMP 002E
.equ V_ORDER 002F			// TNS: order, end of the filters, coefficients, offsets of the
.equ V_TEND 0030			// previous and the next value
.equ V_CO 0031
.equ V_DPREV 0032
.equ V_DNEXT 0033
.equ A_WIN 6705
.equ A_TNS 6707
.equ A_TNSN 6709
.equ A_PARAMS 6715
.equ VARS_USED 6734

.equ JOB 6820				// MP3's job area (dsp/mp3/layout.inc): the job's words, then its PCM
.equ JOB_END 7128
.equ T 7020				// rounding terms of PCM and overlap runs (64 values each), after the job
.equ T2 70A0				// is read
.equ T_END 7120

.equ MAGIC 4D33
.equ F_RESET 0001
.equ F_DEQUANT 0002
.equ F_STEREO 0008
.equ F_TNS_DOWN 0100

// Window run words (dsp/aac/aac_tables.py)
.equ Y_BACK 4000			// word 0: the spectrum backwards, the product negated
.equ NEG 8000
.equ W_BACK 4000			// word 1: the window backwards
.equ R_ADD 4000				// word 2: add the carry, or keep the result as the carry
.equ R_CARRY 8000

// Job header (audiod/aac_synth.h)
.equ J_WIN0 1
.equ J_COUNT0 3
.equ J_SEGS0 5
.equ J_PATCH0 7
.equ J_TNS0 9
.equ J_STEREO 0B
.equ J_HEADER 0C
