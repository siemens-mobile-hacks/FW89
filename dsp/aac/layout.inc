// SPDX-License-Identifier: MIT
// Memory of FW89's AAC-LC synthesis (doc/aac-dsp.md). 32-bit values are two words, low half first.
// The worker, its control words and the direct output FIFO are MP3's (dsp/mp3/layout.inc): the
// job program replaces MP3's in the codec overlay, and its memory doesn't overlap theirs.

.equ SYNTH 1A5E				// the codec overlay: the job program
.equ OVERLAY_END 1E86			// FIR's program follows (doc/hw/dsp-memory-map.md fact 31)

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
.equ P43 2081				// q^(4/3) * 2^19, q = 0..255
.equ FRAC 2281				// 2^(i/4) * 2^14, i = 0..3
.equ ONE 2285				// 7FFF: a window of ones
.equ ZERO 2286				// 0000: a window of zeros
.equ SHAPES 2288			// per window length and shape: table address and step
.equ TPL 2290				// per window sequence: first run and number of runs
.equ RUNS 2298				// window runs, 4 words each
.equ TABLES_END 2400
.equ KBDL 6300				// the long KBD window's rising half (1024)
.equ KBDL_END 6700

// Variables of a job (D:6700-673F)
.equ V_FLAGS 6700
.equ V_NCH 6701
.equ V_CH 6702
.equ V_X 6703				// this channel's spectrum
.equ V_DATA 6704			// the next words of the job
.equ V_WIN0 6705			// window words of both channels: PCM overwrites the job
.equ V_WIN1 6706
.equ V_TNS0 6707			// TNS words of each channel in the job, and their counts
.equ V_TNS1 6708
.equ V_TNSN0 6709
.equ V_TNSN1 670A
.equ V_N 670B				// loop counters
.equ V_K 670C
.equ V_H 670D
.equ V_M 670E				// transform size: 1024 or 128
.equ V_E 670F				// block exponent of the channel
.equ V_S 6710				// output shift
.equ V_A 6711				// twiddle factors of a butterfly: alpha, beta, -beta
.equ V_B 6712
.equ V_NB 6713
.equ V_BASE 6714
.equ V_STEP 6715
.equ V_TW 6716				// twiddle table position
.equ V_RUN 6717
.equ V_RUNS 6718
.equ V_P 6719				// frame position of the run
.equ V_LEFT 671A			// values of the run still to do
.equ V_RW0 671B				// the run's words
.equ V_RW1 671C
.equ V_RW2 671D
.equ V_YP 671E				// the run's spectrum and window positions
.equ V_WP 671F
.equ V_WS 6720				// window step
.equ V_ORDER 6721
.equ V_DIR 6722
.equ V_I 6723
.equ V_SLOT 6724			// window slots of this channel: address and step of each (6 x 2)
.equ V_END 6730
.equ VARS_END 6740

.equ JOB 6820				// MP3's job area (dsp/mp3/layout.inc): the job's words, then its PCM
.equ JOB_END 7128
.equ T 7020				// one chunk of a run's output (64 values), after the job is read
.equ T_END 70A0

.equ MAGIC 4D33
.equ F_RESET 0001
.equ F_DEQUANT 0002
.equ F_STEREO 0008

// Job header (audiod/aac_synth.h)
.equ J_WIN0 1
.equ J_COUNT0 3
.equ J_SEGS0 5
.equ J_PATCH0 7
.equ J_TNS0 9
.equ J_STEREO 0B
.equ J_HEADER 0C
