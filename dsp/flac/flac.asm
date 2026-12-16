// SPDX-License-Identifier: MIT
// FLAC subframe decoder on the TeakLite (doc/audiod-decoders.md "FLAC on the DSP").
//
// The ARM frames the stream, checks each frame's CRC-16 and copies the frame's first words into
// the window at D:FRAME with WRITE_DSP (layer 1's DSP code leaves too little XRAM for a whole
// frame, doc/hw/dsp-memory-map.md facts 24, 25). Then:
//   53 FLAC_FRAME  assignment, bps, header bytes, frame bytes, block size, words in the window
//                  sets the frame up; rejected (ack 0) for a channel assignment it can't do
//   54 FLAC_RUN    budget, new words, flags
//                  with new words: moves the window's unread words down to FRAME and appends the
//                  new words from OUT (the ARM sends them only when few are left unread, so a move
//                  is short). Bit 0 marks the end of the frame in the window. Bit 1 appends the
//                  PCM of a continuation with no new words. Decodes up to budget
//                  samples (plus a subframe's warm-up samples) and writes their 16-bit PCM to OUT,
//                  interleaved;
//                  reply: pipe[1] = 0 more to come, 1 frame done, 2 error; pipe[2] = total PCM
//                  frames in OUT;
//                  pipe[3] = unread words left in the window
//                  then raises INT_TOMCU2
// A slice that would read past the window's words before the frame's end has arrived fails like
// a broken frame (the ARM decodes it); a window of FRAME_END - FRAME words is far more than a
// slice reads.
// Output follows dr_flac's s16 conversion bit for bit; only the first channel's low 16 bits are
// kept (test/host/audio/flacmodel.c is the C model).
//
// Registers while a slice runs: r0 bit reader word, r1 MASK + bit; r2 next history slot (low
// halves), r5 the same in WH; r3 history read, or the CH0 slot (V_CH0P) while a sample is output;
// r4 coefficients or output. r6 and b1 belong to the stock code and the dispatcher (b1 holds the
// ack). Only r0-r5 can address memory on the TeakLite (doc/hw/dsp-memory-map.md fact 23). Both
// handlers keep the caller's st1: the stock command interrupt reloads sp through its data page on
// the way out (doc/hw/dsp-boot.md fact 24).
.include "layout.inc"

segment p {FW89_CODE}

// ---- 53 FLAC_FRAME
flac_frame:
	push st1
	load 0x0038u8 page
	mov [r0++] a0
	mov a0l [page:0x{V_ASSIGN}u8]
	mov [r0++] a0
	mov a0l [page:0x{V_BPS}u8]
	mov [r0++] a0
	mov a0 a1
	and 0x0001 a1
	shfi a1 a1 +0x0003
	add 0x{MASK} a1
	mov a1l [page:0x{V_BIT}u8]
	shfi a0 a0 -0x0001
	add 0x{FRAME} a0
	mov a0l [page:0x{V_PTR}u8]
	mov [r0++] a0
	shfi a0 a0 -0x0001
	add 0x{FRAME+1} a0
	mov a0l [page:0x{V_END}u8]
	mov [r0++] a0
	mov a0l [page:0x{V_BLOCK}u8]
	mov [r0++] a0
	add 0x{FRAME} a0
	mov a0l [page:0x{V_FILL}u8]

	// channel 0: emit_mono for a mono frame, CH0 otherwise
	mov [page:0x{V_BPS}u8] a1
	mov a1l [page:0x{V_SB0}u8]
	mov a1l [page:0x{V_SB1}u8]
	mov 0x000f a0
	sub a1 a0
	mov a0l [page:0x{V_MSH}u8]
	mov [page:0x{V_ASSIGN}u8] a0
	cmp 0x0000u8 a0
	brr {ff_stereo} neq
	mov 0x0001 a1
	mov a1l [page:0x{V_NCH}u8]
	mov 0x{emit_mono} a1
	mov a1l [page:0x{V_EM0}u8]
	brr {ff_tables} always
ff_stereo:
	mov 0x0002 a1
	mov a1l [page:0x{V_NCH}u8]
	mov 0x{emit_ch0} a1
	mov a1l [page:0x{V_EM0}u8]
	mov 0x{emit_ind} a1
	cmp 0x0001u8 a0
	brr {ff_em1} eq
	mov 0x{emit_ls} a1
	cmp 0x0008u8 a0
	brr {ff_side1} eq
	mov 0x{emit_ms} a1
	cmp 0x000au8 a0
	brr {ff_side1} eq
	mov 0x{emit_rs} a1
	cmp 0x0009u8 a0
	brr {ff_reject} neq
	addv 0x0001 [page:0x{V_SB0}u8]
	brr {ff_em1} always
ff_side1:
	addv 0x0001 [page:0x{V_SB1}u8]
ff_em1:
	mov a1l [page:0x{V_EM1}u8]

ff_tables:
	// MASK[i] = 0xFFFF >> i
	mov 0x{MASK} r4
	mov 0xffff a0l
	mov 0x0010 a1
ff_mask:
	mov a0l [r4++]
	shfi a0 a0 -0x0001
	dec a1 always
	brr {ff_mask} neq
	// fixed predictors {1}, {2, -1}, {3, -3, 1}, {4, -6, 4, -1}; r4 = FIXT
	clr a1 always
	mov 0x0001 a0
	mov a0l [r4++]
	mov a1l [r4++]
	mov a1l [r4++]
	mov a1l [r4++]
	mov 0x0002 a0
	mov a0l [r4++]
	mov 0xffff a0l
	mov a0l [r4++]
	mov a1l [r4++]
	mov a1l [r4++]
	mov 0x0003 a0
	mov a0l [r4++]
	mov 0xfffd a0l
	mov a0l [r4++]
	mov 0x0001 a0
	mov a0l [r4++]
	mov a1l [r4++]
	mov 0x0004 a0
	mov a0l [r4++]
	mov 0xfffa a0l
	mov a0l [r4++]
	mov 0x0004 a0
	mov a0l [r4++]
	mov 0xffff a0l
	mov a0l [r4++]

	mov a1l [page:0x{V_PHASE}u8]
	mov a1l [page:0x{V_CHAN}u8]
	mov 0x{WLO+20} a0
	mov a0l [page:0x{V_WPOS}u8]
	mov 0x{CH0} a0
	mov a0l [page:0x{V_CH0P}u8]
	pop st1
	ret always
ff_reject:
	clr b1 always
	pop st1
	ret always

// ---- 54 FLAC_RUN
flac_run:
	push st1
	load 0x0038u8 page
	mov r0 [page:0x{V_PIPE}u8]
	// without new words nothing moves: a move's DSP time adds to the stock player's interrupt
	// latency (doc/hw/dsp-boot.md fact 16)
	mov r0 r3
	modr [r3++]
	mov [r3] a0
	cmp 0x0000u8 a0
	brr {fr_moved} eq
	// the window: the words before V_PTR are read; the rest moves down to FRAME
	mov [page:0x{V_PTR}u8] a0
	sub 0x{FRAME} a0
	brr {fr_moved} le
	mov a0l [page:0x{V_TMP}u8]
	mov [page:0x{V_FILL}u8] a1
	sub [page:0x{V_PTR}u8] a1
	cmp 0x0000u8 a1
	brr {fr_move0} gt
	mov [page:0x{V_PTR}u8] a1
	mov a1l [page:0x{V_FILL}u8]
	brr {fr_shifted} always
fr_move0:
	mov [page:0x{V_PTR}u8] r4
	mov 0x{FRAME} r3
fr_move:
	mov [r4++] a0
	mov a0l [r3++]
	dec a1 always
	brr {fr_move} neq
fr_shifted:
	mov [page:0x{V_TMP}u8] a1
	mov [page:0x{V_END}u8] a0
	sub a1 a0
	mov a0l [page:0x{V_END}u8]
	mov [page:0x{V_FILL}u8] a0
	sub a1 a0
	mov a0l [page:0x{V_FILL}u8]
	mov 0x{FRAME} a0
	mov a0l [page:0x{V_PTR}u8]
fr_moved:
	// the new words from OUT
	mov r0 r3
	modr [r3++]
	mov [r3++] a1
	mov [r3] a0
	mov a0l [page:0x{V_LAST}u8]
	mov [page:0x{V_FILL}u8] r4
	mov [page:0x{V_FILL}u8] a0
	add a1 a0
	mov a0l [page:0x{V_FILL}u8]
	mov 0x{OUT} r3
	cmp 0x0000u8 a1
	brr {fr_appended} le
fr_append:
	mov [r3++] a0
	mov a0l [r4++]
	dec a1 always
	brr {fr_append} neq
fr_appended:
	mov [page:0x{V_END}u8] a0
	tst0 0x0001 [page:0x{V_LAST}u8]
	brr {fr_lim} neq
	mov [page:0x{V_FILL}u8] a0
	sub 0x0002 a0
fr_lim:
	mov a0l [page:0x{V_LIM}u8]

	mov [r0] a0
	cmp 0x0001u8 a0
	brr {fr_lo} ge
	mov 0x0001 a0
fr_lo:
	cmp 0x{BUDGET_MAX} a0
	brr {fr_hi} le
	mov 0x{BUDGET_MAX} a0
fr_hi:
	mov a0l [page:0x{V_BUDGET}u8]
	mov sp a0
	mov a0l [page:0x{V_SP}u8]
	// Continuations append PCM, returning the cumulative frame count.
	tst0 0x0002 [page:0x{V_LAST}u8]
	brr {fr_reset} eq
	mov [page:0x{V_BUDGET}u8] a0
	cmp 0x{APPEND_BUDGET}u8 a0
	brr {fr_reset} gt
	mov [page:0x{V_OUTP}u8] a0
	sub 0x{OUT} a0
	brr {fr_reset} lt
	cmp 0x{APPEND_LIMIT} a0
	brr {fr_keep} le
fr_reset:
	mov 0x{OUT} a0l
	mov a0l [page:0x{V_OUTP}u8]
fr_keep:
	// keep the last HIST samples of history in front of the slice
	mov [page:0x{V_WPOS}u8] a0
	sub 0x{HIST} a0
	mov a0l r4
	add 0x00c0 a0
	mov a0l r3
	mov 0x{WLO} r2
	mov 0x{WH} r5
	mov 0x{HIST} a1
fr_slide:
	mov [r4++] a0
	mov a0l [r2++]
	mov [r3++] a0
	mov a0l [r5++]
	dec a1 always
	brr {fr_slide} neq
	mov [page:0x{V_PTR}u8] r0
	mov [page:0x{V_BIT}u8] r1

phase_loop:
	mov [page:0x{V_BUDGET}u8] a0
	cmp 0x0000u8 a0
	brr {run_exit} le
	mov [page:0x{V_PHASE}u8] a0
	cmp 0x{PH_RES}u8 a0
	br 0x0000${ph_res} eq
	cmp 0x{PH_PART}u8 a0
	br 0x0000${ph_part} eq
	cmp 0x{PH_SUB}u8 a0
	br 0x0000${ph_sub} eq
	cmp 0x{PH_VERB}u8 a0
	br 0x0000${ph_verb} eq
	cmp 0x{PH_CONST}u8 a0
	br 0x0000${ph_const} eq

run_exit:
	mov r0 [page:0x{V_PTR}u8]
	mov r1 [page:0x{V_BIT}u8]
	mov r2 [page:0x{V_WPOS}u8]
	mov [page:0x{V_PIPE}u8] r4
	clr a1 always
	mov [page:0x{V_PHASE}u8] a0
	cmp 0x{PH_DONE}u8 a0
	brr {re_status} lt
	inc a1 always
	cmp 0x{PH_DONE}u8 a0
	brr {re_status} eq
	inc a1 always
re_status:
	mov a1l [r4++]
	mov [page:0x{V_OUTP}u8] a0
	sub 0x{OUT} a0
	mov [page:0x{V_NCH}u8] a1
	cmp 0x0001u8 a1
	brr {re_frames} eq
	shfi a0 a0 -0x0001
re_frames:
	mov a0l [r4++]
	mov [page:0x{V_FILL}u8] a0
	sub [page:0x{V_PTR}u8] a0
	mov a0l [r4]
	mov 0x0004 a0l
	mov a0l [0x{TOMCU}]
	pop st1
	ret always

// Unwinds a slice to run_exit with PH_ERROR, from any call depth.
flac_fail:
	mov [page:0x{V_SP}u8] a0
	mov a0l sp
	mov 0x{PH_ERROR} a0
	mov a0l [page:0x{V_PHASE}u8]
	brr {run_exit} always

// ---- subframe header
ph_sub:
	mov 0x{CH0} a0
	mov a0l [page:0x{V_CH0P}u8]
	mov [page:0x{V_SB0}u8] a1
	mov [page:0x{V_EM0}u8] a0
	tst0 0x0001 [page:0x{V_CHAN}u8]
	brr {sub_ch} eq
	mov [page:0x{V_SB1}u8] a1
	mov [page:0x{V_EM1}u8] a0
sub_ch:
	mov a1l [page:0x{V_SBPS}u8]
	mov a0l [page:0x{V_EMIT}u8]
	mov 0x0008 a1
	call 0x0000${getbits} always
	mov a0l [page:0x{V_HDR}u8]
	tstb a0l 0x0007
	br 0x0000${flac_fail} eq
	clr a1 always
	tstb a0l 0x0000
	brr {sub_w} neq
	call 0x0000${unary} always
	inc a0 always
	mov a0 a1
sub_w:
	mov a1l [page:0x{V_WASTED}u8]
	mov [page:0x{V_SBPS}u8] a0
	sub a1 a0
	br 0x0000${flac_fail} le
	mov a0l [page:0x{V_SBPS}u8]
	clr a1 always
	cmp 0x0010 a0
	brr {sub_nw} le
	mov 0x0001 a1
sub_nw:
	mov a1l [page:0x{V_WIDE}u8]
	// output shift: wasted + 16 - bps; mid/side: wasted (+ 1 for the mid channel)
	mov [page:0x{V_WASTED}u8] a0
	mov [page:0x{V_ASSIGN}u8] a1
	cmp 0x000au8 a1
	brr {sub_ms} eq
	add 0x0010 a0
	sub [page:0x{V_BPS}u8] a0
	brr {sub_sh} always
sub_ms:
	tst0 0x0001 [page:0x{V_CHAN}u8]
	inc a0 eq
sub_sh:
	tst0 0x0001 [page:0x{V_CHAN}u8]
	brr {sub_sh1} neq
	mov a0l [page:0x{V_SH0}u8]
	brr {sub_type} always
sub_sh1:
	mov a0l [page:0x{V_SH1}u8]
sub_type:
	mov [page:0x{V_HDR}u8] a0
	shfi a0 a0 -0x0001
	and 0x003f a0
	mov a0l [page:0x{V_TYPE}u8]
	cmp 0x0000u8 a0
	brr {sub_const} eq
	cmp 0x0001u8 a0
	brr {sub_verb} eq
	cmp 0x0020u8 a0
	brr {sub_lpc} ge
	sub 0x0008 a0
	br 0x0000${flac_fail} lt
	cmp 0x0004u8 a0
	br 0x0000${flac_fail} gt
	// fixed: row order - 1 of FIXT, no shift
	mov a0 a1
	shfi a1 a1 +0x0002
	add 0x{FIXT-4} a1
	mov a1l [page:0x{V_CBASE}u8]
	clr a1 always
	mov a1l [page:0x{V_LSHN}u8]
	brr {sub_pred} always
sub_lpc:
	sub 0x001f a0
	mov 0x{COEF} a1
	mov a1l [page:0x{V_CBASE}u8]
	brr {sub_pred} always
sub_const:
	mov [page:0x{V_SBPS}u8] a1
	call 0x0000${getbits_s} always
	mov a0l [page:0x{V_CLO}u8]
	call 0x0000${high_part} always
	mov a1l [page:0x{V_CHI}u8]
	mov 0x{PH_CONST} a1
	brr {sub_whole} always
sub_verb:
	mov 0x{PH_VERB} a1
sub_whole:
	mov a1l [page:0x{V_PHASE}u8]
	mov [page:0x{V_BLOCK}u8] a0
	mov a0l [page:0x{V_PLEFT}u8]
	br 0x0000${phase_loop} always

// a0 = order
sub_pred:
	mov a0l [page:0x{V_ORDER}u8]
	mov [page:0x{V_BLOCK}u8] a1
	cmp a0 a1
	br 0x0000${flac_fail} lt
	mov 0x{lpc_tail} a1
	sub a0 a1
	sub a0 a1
	mov a1l [page:0x{V_ENTRY}u8]
	mov a0l [page:0x{V_CNT}u8]
	cmp 0x0000u8 a0
	brr {sub_wu_done} eq
sub_wu:
	mov [page:0x{V_SBPS}u8] a1
	call 0x0000${getbits_s} always
	call 0x0000${put} always
	subv 0x0001 [page:0x{V_CNT}u8]
	brr {sub_wu} neq
sub_wu_done:
	mov [page:0x{V_BUDGET}u8] a0
	sub [page:0x{V_ORDER}u8] a0
	mov a0l [page:0x{V_BUDGET}u8]
	tstb [page:0x{V_TYPE}u8] 0x0005
	brr {sub_resid} neq
	// LPC: precision, shift, coefficients
	mov 0x0004 a1
	call 0x0000${getbits} always
	inc a0 always
	cmp 0x0010 a0
	br 0x0000${flac_fail} eq
	mov a0l [page:0x{V_PREC}u8]
	mov 0x0005 a1
	call 0x0000${getbits_s} always
	cmp 0x0000u8 a0
	br 0x0000${flac_fail} lt
	neg a0 always
	mov a0l [page:0x{V_LSHN}u8]
	mov [page:0x{V_ORDER}u8] a0
	mov a0l [page:0x{V_CNT}u8]
	mov 0x{COEF} r4
sub_coef:
	mov [page:0x{V_PREC}u8] a1
	call 0x0000${getbits_s} always
	mov a0l [r4++]
	subv 0x0001 [page:0x{V_CNT}u8]
	brr {sub_coef} neq
sub_resid:
	mov 0x0002 a1
	call 0x0000${getbits} always
	cmp 0x0001u8 a0
	br 0x0000${flac_fail} gt
	mov a0 a1
	add 0x0004 a0
	mov a0l [page:0x{V_KBITS}u8]
	shfi a1 a1 +0x0004
	add 0x000f a1
	mov a1l [page:0x{V_ESC}u8]
	mov 0x0004 a1
	call 0x0000${getbits} always
	// partition size = block >> order, which must divide the block and cover the warm-up
	mov a0l [page:0x{V_TMP}u8]
	neg a0 always
	mov a0l sv
	mov [page:0x{V_BLOCK}u8] a1
	shfc a1 a1 always
	mov a1l [page:0x{V_PSIZE}u8]
	mov [page:0x{V_TMP}u8] sv
	shfc a1 a1 always
	cmp [page:0x{V_BLOCK}u8] a1
	br 0x0000${flac_fail} neq
	mov [page:0x{V_PSIZE}u8] a1
	cmp [page:0x{V_ORDER}u8] a1
	br 0x0000${flac_fail} lt
	mov 0x0001 a1
	shfc a1 a1 always
	mov a1l [page:0x{V_PARTS}u8]
	mov 0x0001 a1
	mov a1l [page:0x{V_PFIRST}u8]
	mov 0x{PH_PART} a1
	mov a1l [page:0x{V_PHASE}u8]
	br 0x0000${phase_loop} always

// ---- partition header
ph_part:
	mov [page:0x{V_PARTS}u8] a0
	cmp 0x0000u8 a0
	brr {sub_done} eq
	dec a0 always
	mov a0l [page:0x{V_PARTS}u8]
	mov [page:0x{V_KBITS}u8] a1
	call 0x0000${getbits} always
	mov [page:0x{V_PSIZE}u8] a1
	tst0 0x0001 [page:0x{V_PFIRST}u8]
	brr {part_count} eq
	sub [page:0x{V_ORDER}u8] a1
part_count:
	mov a1l [page:0x{V_PLEFT}u8]
	clr a1 always
	mov a1l [page:0x{V_PFIRST}u8]
	cmp [page:0x{V_ESC}u8] a0
	brr {part_esc} eq
	mov a1l [page:0x{V_ESCF}u8]
	mov a0l [page:0x{V_K}u8]
	mov a0 a1
	add 0x0002 a1
	mov a1l [page:0x{V_K2}u8]
	sub 0x001e a0
	mov a0l [page:0x{V_K30N}u8]
	brr {part_go} always
part_esc:
	inc a1 always
	mov a1l [page:0x{V_ESCF}u8]
	mov 0x0005 a1
	call 0x0000${getbits} always
	mov a0l [page:0x{V_RAW}u8]
part_go:
	mov 0x{PH_RES} a1
	mov a1l [page:0x{V_PHASE}u8]
	br 0x0000${phase_loop} always

// the channel's subframe is complete
sub_done:
	mov [page:0x{V_CHAN}u8] a0
	inc a0 always
	mov a0l [page:0x{V_CHAN}u8]
	mov 0x{PH_SUB} a1
	cmp [page:0x{V_NCH}u8] a0
	brr {sub_next} lt
	mov 0x{PH_DONE} a1
sub_next:
	mov a1l [page:0x{V_PHASE}u8]
	br 0x0000${phase_loop} always

// a0 = min(left, budget) into V_CNT and V_CNT0; eq when it is 0
take:
	mov [page:0x{V_PLEFT}u8] a0
	mov [page:0x{V_BUDGET}u8] a1
	cmp a1 a0
	brr {take_n} le
	mov a1 a0
take_n:
	mov a0l [page:0x{V_CNT}u8]
	mov a0l [page:0x{V_CNT0}u8]
	cmp 0x0000u8 a0
	ret always

// left and budget less V_CNT0; fails past the frame's end
account:
	mov [page:0x{V_CNT0}u8] a1
	mov [page:0x{V_PLEFT}u8] a0
	sub a1 a0
	mov a0l [page:0x{V_PLEFT}u8]
	mov [page:0x{V_BUDGET}u8] a0
	sub a1 a0
	mov a0l [page:0x{V_BUDGET}u8]
	mov r0 a0
	cmp [page:0x{V_LIM}u8] a0
	br 0x0000${flac_fail} gt
	ret always

// ---- residual samples
ph_res:
	call 0x0000${take} always
	brr {res_done} eq
res_loop:
	tst0 0x0001 [page:0x{V_ESCF}u8]
	brr {res_rice} eq
	mov [page:0x{V_RAW}u8] a1
	call 0x0000${getbits_s} always
	mov a0 b0
	brr {res_pred} always
res_rice:
	call 0x0000${rice} always
res_pred:
	mov [page:0x{V_CBASE}u8] r4
	clr a0 always
	mpyi y0 +0x0000
	tst0 0x0001 [page:0x{V_WIDE}u8]
	brr {res_lo} eq
	mov r5 r3
	modr [r3--]
	mov [page:0x{V_ENTRY}u8] a1
	calla a1l
	shfi a0 a0 +0x0010
	mov [page:0x{V_CBASE}u8] r4
	mpyi y0 +0x0000
res_lo:
	mov r2 r3
	modr [r3--]
	mov [page:0x{V_ENTRY}u8] a1
	calla a1l
	mov [page:0x{V_LSHN}u8] sv
	shfc a0 a0 always
	mov b0 a1
	add a1 a0
	call 0x0000${put} always
	subv 0x0001 [page:0x{V_CNT}u8]
	brr {res_loop} neq
	call 0x0000${account} always
	mov [page:0x{V_PLEFT}u8] a0
	cmp 0x0000u8 a0
	br 0x0000${phase_loop} neq
res_done:
	mov 0x{PH_PART} a1
	mov a1l [page:0x{V_PHASE}u8]
	br 0x0000${phase_loop} always

// ---- verbatim samples
ph_verb:
	call 0x0000${take} always
	br 0x0000${sub_done} eq
verb_loop:
	mov [page:0x{V_SBPS}u8] a1
	call 0x0000${getbits_s} always
	call 0x0000${put} always
	subv 0x0001 [page:0x{V_CNT}u8]
	brr {verb_loop} neq
	call 0x0000${account} always
	br 0x0000${phase_loop} always

// ---- constant samples
ph_const:
	call 0x0000${take} always
	br 0x0000${sub_done} eq
const_loop:
	mov [page:0x{V_CHI}u8] a0
	shfi a0 a0 +0x0010
	mov [page:0x{V_CLO}u8] a1
	add a1 a0
	call 0x0000${put} always
	subv 0x0001 [page:0x{V_CNT}u8]
	brr {const_loop} neq
	call 0x0000${account} always
	br 0x0000${phase_loop} always

// ---- one sample: a0 = its value
put:
	mov a0l [r2++]
	tst0 0x0001 [page:0x{V_WIDE}u8]
	brr {put_narrow} eq
	call 0x0000${high_part} always
	mov a1l [r5++]
	brr {put_emit} always
put_narrow:
	modr [r5++]
put_emit:
	mov [page:0x{V_EMIT}u8] a1
	calla a1l
	ret always

// a1 = (a0 - (signed) a0l) >> 16
high_part:
	mov a0 a1
	shfi a1 a1 -0x0010
	tstb a0l 0x000f
	inc a1 eq
	ret always

// Output routines: a0 = the channel's sample, V_CH0P = its slot in CH0, V_OUTP = next PCM word.
emit_ch0:
	mov [page:0x{V_CH0P}u8] r3
	mov a0l [r3++]
	mov r3 [page:0x{V_CH0P}u8]
	ret always

emit_mono:
	mov [page:0x{V_SH0}u8] sv
	shfc a0 a0 always
	mov [page:0x{V_OUTP}u8] r4
	mov a0l [r4++]
	mov r4 [page:0x{V_OUTP}u8]
	ret always

// independent: L = c0 << sh0, R = c1 << sh1
emit_ind:
	mov [page:0x{V_SH1}u8] sv
	shfc a0 a1 always
	mov [page:0x{V_CH0P}u8] r3
	mov [r3++] a0
	mov r3 [page:0x{V_CH0P}u8]
	mov [page:0x{V_SH0}u8] sv
	shfc a0 a0 always
	brr {emit_pair} always

// left/side: L = c0 << sh0, R = L - (c1 << sh1)
emit_ls:
	mov [page:0x{V_SH1}u8] sv
	shfc a0 a1 always
	mov [page:0x{V_CH0P}u8] r3
	mov [r3++] a0
	mov r3 [page:0x{V_CH0P}u8]
	mov [page:0x{V_SH0}u8] sv
	shfc a0 a0 always
	mov [page:0x{V_OUTP}u8] r4
	mov a0l [r4++]
	sub a1 a0
	mov a0l [r4++]
	mov r4 [page:0x{V_OUTP}u8]
	ret always

// right/side: R = c1 << sh1, L = (c0 << sh0) + R
emit_rs:
	mov [page:0x{V_SH1}u8] sv
	shfc a0 a1 always
	mov [page:0x{V_CH0P}u8] r3
	mov [r3++] a0
	mov r3 [page:0x{V_CH0P}u8]
	mov [page:0x{V_SH0}u8] sv
	shfc a0 a0 always
	add a1 a0
	brr {emit_pair} always

// mid/side: s = c1 << w1, mid = (c0 << (w0 + 1)) + (s & 1), L/R = (mid +/- s) << (15 - bps)
emit_ms:
	mov [page:0x{V_SH1}u8] sv
	shfc a0 a1 always
	mov [page:0x{V_CH0P}u8] r3
	mov [r3++] a0
	mov r3 [page:0x{V_CH0P}u8]
	mov [page:0x{V_SH0}u8] sv
	shfc a0 a0 always
	mov a1 b0
	and 0x0001 a1
	add a1 a0
	mov b0 a1
	sub a1 a0
	shfi a1 a1 +0x0001
	add a0 a1
	mov [page:0x{V_MSH}u8] sv
	shfc a0 a0 always
	shfc a1 a1 always
	mov [page:0x{V_OUTP}u8] r4
	mov a1l [r4++]
	mov a0l [r4++]
	mov r4 [page:0x{V_OUTP}u8]
	ret always

// a0 = left, a1 = right
emit_pair:
	mov [page:0x{V_OUTP}u8] r4
	mov a0l [r4++]
	mov a1l [r4++]
	mov r4 [page:0x{V_OUTP}u8]
	ret always

// ---- bit reader
// getbits: a1 = n (0..16) -> a0 = the next n bits; uses a1, sv
getbits:
	mov [r0++] a0l
	and [r1] a0
	shfi a0 a0 +0x0010
	or [r0--] a0
	add r1 a1
	mov a1l r1
	sub 0x{MASK32} a1
	mov a1l sv
	shfc a0 a0 always
	mov r1 a1
	cmp 0x{MASK16} a1
	brr {gb_done} lt
	modr [r0++]
	sub 0x0010 a1
	mov a1l r1
gb_done:
	ret always

// getbits_s: a1 = n (0..32) -> a0 = the next n bits as a signed number
getbits_s:
	cmp 0x0010 a1
	brr {gbs_wide} gt
	mov a1l [page:0x{V_TMP2}u8]
	call 0x0000${getbits} always
	mov [page:0x{V_TMP2}u8] a1
	dec a1 always
	mov a1l sv
	mov 0x0001 a1
	shfc a1 a1 always
	mov a1l [page:0x{V_TMP}u8]
	xor [page:0x{V_TMP}u8] a0
	subl [page:0x{V_TMP}u8] a0
	ret always
gbs_wide:
	sub 0x0010 a1
	call 0x0000${getbits_s} always
	mov a0l [page:0x{V_HI}u8]
	mov 0x0010 a1
	call 0x0000${getbits} always
	mov [page:0x{V_HI}u8] a1
	shfi a1 a1 +0x0010
	add a1 a0
	ret always

// getbits_u: a1 = n (0..30) -> a0 = the next n bits
getbits_u:
	cmp 0x0010 a1
	br 0x0000${getbits} le
	sub 0x0010 a1
	call 0x0000${getbits} always
	mov a0l [page:0x{V_HI}u8]
	mov 0x0010 a1
	call 0x0000${getbits} always
	mov [page:0x{V_HI}u8] a1
	shfi a1 a1 +0x0010
	add a1 a0
	ret always

// unary: a0 = zero bits before the next 1, which is consumed; uses a1, sv
unary:
	clr a1 always
un_loop:
	mov [r0++] a0l
	and [r1] a0
	shfi a0 a0 +0x0010
	or [r0--] a0
	brr {un_found} neq
	add 0x{MASK32} a1
	sub r1 a1
	modr [r0++]
	modr [r0++]
	mov 0x{MASK} r1
	cmp 0x7000 a1
	br 0x0000${flac_fail} gt
	mov a1 a0
	mov r0 a1
	cmp [page:0x{V_LIM}u8] a1
	br 0x0000${flac_fail} gt
	mov a0 a1
	brr {un_loop} always
un_found:
	mov a1l [page:0x{V_Q}u8]
	exp a0 a1
	mov a1 a0
	add 0x{MASK+2} a1
	add 0x{MASK+1} a0
	sub r1 a0
	add [page:0x{V_Q}u8] a0
	cmp 0x{MASK16} a1
	brr {un_n} lt
	modr [r0++]
	sub 0x0010 a1
	cmp 0x{MASK16} a1
	brr {un_n} lt
	modr [r0++]
	sub 0x0010 a1
un_n:
	mov a1l r1
	ret always

// rice: b0 = the next Rice-coded residual (parameter V_K)
rice:
	mov [r0++] a0l
	and [r1] a0
	shfi a0 a0 +0x0010
	or [r0--] a0
	brr {rice_slow} eq
	exp a0 a1
	add [page:0x{V_K30N}u8] a1
	brr {rice_slow} gt
	// the quotient's 1 and the remainder are in the window: a0 = 2^k + remainder
	mov a1l sv
	shfc a0 a0 always
	add 0x{MASK32} a1
	mov a1 b0
	sub r1 a1
	sub [page:0x{V_K2}u8] a1
	mov [page:0x{V_K}u8] sv
	shfc a1 a1 always
	add a1 a0
	mov b0 a1
	cmp 0x{MASK16} a1
	brr {rice_n} lt
	modr [r0++]
	sub 0x0010 a1
	cmp 0x{MASK16} a1
	brr {rice_n} lt
	modr [r0++]
	sub 0x0010 a1
rice_n:
	mov a1l r1
rice_zigzag:
	shfi a0 a1 -0x0001
	tstb a0l 0x0000
	not a1 eq
	mov a1 b0
	ret always
rice_slow:
	call 0x0000${unary} always
	mov [page:0x{V_K}u8] sv
	shfc a0 a0 always
	mov a0 b0
	mov [page:0x{V_K}u8] a1
	call 0x0000${getbits_u} always
	mov b0 a1
	or a1 a0
	brr {rice_zigzag} always

// ---- prediction: entry = lpc_tail - 2 order; r4 coefficients, r3 newest history word. The
// dual-operand mac would be one word per tap, but it reads its r4/r5 operand from YRAM only
// (doc/hw/dsp-memory-map.md fact 22), and both tables are in XRAM.
lpc_body:
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
	mov [r4++] y0
	mac y0 [r3--] a0
lpc_tail:
	add p* a0
	ret always
flac_end:

// Routes of IDs 53 and 54, adjacent (ROUTE_FLAC_RUN = ROUTE_FLAC_FRAME + 2)
segment p {ROUTE_FLAC_FRAME}
	br 0x0000${flac_frame} always
	br 0x0000${flac_run} always
