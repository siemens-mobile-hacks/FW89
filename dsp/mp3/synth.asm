// SPDX-License-Identifier: MIT
// FW89's MP3 synthesis job (doc/mp3-dsp.md), run by core.asm from the stock idle loop. The C
// model services/audiod/decoder/src/mp3_synth.c does the same operations in the same order.
//
// A 32-bit value x times a Q15 coefficient c is formed as (c * low half) >> 16 (maa) plus
// c * high half (macsu): x * c / 65536. Sums stay below 2^35, so the 36-bit accumulator holds
// them exactly; stores keep the low 32 bits. At most two block repeats are nested, leaving
// levels for the interrupt handlers.
.include "layout.inc"

segment p {SYNTH}
job:
	push cfgi
	push cfgj
	push sv
	mov [0x{JOB+1}] a0
	mov a0l [0x{V_BLK0}]
	mov [0x{JOB+2}] a0
	mov a0l [0x{V_BLK1}]
	mov [0x{JOB}] a0
	mov a0l [0x{V_FLAGS}]
	tst0 0x{F_RESET} a0l
	brr {no_reset} eq
	clr a0 always
	mov 0x{OV0} r0
	mov 0x18ff r7
	bkrep r7 0x0000${clear_end}
clear_end:
	mov a0l [r0++]
	mov a0l [0x{POS0}]
	mov a0l [0x{POS1}]
no_reset:
	mov 0x0001 a0
	mov [0x{V_FLAGS}] a1
	tst0 0x{F_STEREO} a1l
	brr {mono} eq
	mov 0x0002 a0
mono:
	mov a0l [0x{V_NCH}]
	mov 0x{JOB+7} a0
	mov a0l [0x{V_DATA}]
	clr a0 always
	mov a0l [0x{V_CH}]
	call 0x0000${load} always
	mov [0x{V_NCH}] a0
	cmp 0x0002 a0
	brr {loaded} neq
	mov 0x0001 a0
	mov a0l [0x{V_CH}]
	call 0x0000${load} always
	mov [0x{V_FLAGS}] a1
	and 0x{F_DQMS} a1
	cmp 0x{F_DQMS} a1
	brr {loaded} neq
	call 0x0000${midside} always
loaded:
	clr a0 always
	mov a0l [0x{V_CH}]
	call 0x0000${synth} always
	mov [0x{V_NCH}] a0
	cmp 0x0002 a0
	brr {done} neq
	mov 0x0001 a0
	mov a0l [0x{V_CH}]
	call 0x0000${synth} always
done:
	pop sv
	pop cfgj
	pop cfgi
	ret always

// Channel V_CH: its spectrum from the job into X0 or X1.
load:
	mov [0x{V_CH}] a1
	mov 0x{X0} a0
	tst0 0x0001 a1l
	brr {load_x0} eq
	mov 0x{X1} a0
load_x0:
	mov a0l [0x{V_X}]
	mov a0l r0
	add 0x{JOB+3} a1
	mov a1l r1
	mov [r1] a0
	mov a0l [0x{V_VALS}]
	modr [r1++]
	modr [r1++]
	mov [r1] a0
	mov a0l [0x{V_SEGS}]
	mov [0x{V_FLAGS}] a1
	tst0 0x{F_DEQUANT} a1l
	brr {dequant} neq
	// Coefficients: count pairs of words, then zeros.
	mov [0x{V_DATA}] a0
	mov a0l r1
	mov [0x{V_VALS}] a0
	shfi a0 a0 +0x0001
	add [0x{V_DATA}] a0
	mov a0l [0x{V_DATA}]
	mov [0x{V_VALS}] a0
	shfi a0 a0 +0x0001
	sub 0x0001 a0
	brr {copy_none} lt
	mov a0l r7
	bkrep r7 0x0000${copy_end}
	mov [r1++] a0
copy_end:
	mov a0l [r0++]
copy_none:
	mov [0x{V_VALS}] a1
	shfi a1 a1 +0x0001
	mov 0x047f a0
	sub a1 a0
	brr {copy_full} lt
	mov a0l r7
	clr a0 always
	bkrep r7 0x0000${zero_end}
zero_end:
	mov a0l [r0++]
copy_full:
	ret always

dequant:
	clr a0 always
	mov 0x047f r7
	bkrep r7 0x0000${dq_zero}
dq_zero:
	mov a0l [r0++]
	mov [0x{V_DATA}] a0
	mov a0l r2
	mov [0x{V_SEGS}] a1
	shfi a1 a1 +0x0002
	add a1 a0
	mov a0l r1
	add [0x{V_VALS}] a0
	mov a0l [0x{V_DATA}]
	mov [0x{V_SEGS}] a0
	sub 0x0001 a0
	brr {dq_end} lt
	mov a0l r7
	bkrep r7 0x0000${seg_end}
	mov [r2++] a0
	sub 0x0001 a0
	brr {seg_skip} lt
	mov a0l r7
	mov [r2++] a1
	mov 0x0001 cfgi
	tst0 0x8000 a1l
	brr {seg_step} eq
	mov 0x0005 cfgi
seg_step:
	and 0x7fff a1
	shfi a1 a1 +0x0001
	add [0x{V_X}] a1
	mov a1l r0
	mov [r2++] y0
	mov [r2++] a0
	neg a0 always
	mov a0l sv
	bkrep r7 0x0000${value_end}
	mov [r1++] a1l
	mov a1l r7
	and 0x00ff a1
	shfi a1 a1 +0x0001
	add 0x{P43} a1
	mov a1l r3
	clr a0 always
	mpysu y0 [r3++] a0
	maa y0 [r3] a0
	add p* a0
	shfc a0 a0 always
	tst0 0x8000 r7
	neg a0 neq
	mov a0l [r0++]
value_end:
	mov a0h [r0++s]
	brr {seg_end} always
seg_skip:
	modr [r2++]
	modr [r2++]
	modr [r2++]
seg_end:
	nop
dq_end:
	ret always

// Mid/side of the dequantized pair: X0 = m + s, X1 = m - s.
midside:
	mov 0x{X0} r0
	mov 0x{X1} r1
	mov 0x023f r7
	bkrep r7 0x0000${ms_end}
	mov [r0++] y0
	mov [r0--] a0h
	or y0 a0
	mov [r1++] y0
	mov [r1--] a1h
	or y0 a1
	add a1 a0
	mov a0l [r0++]
	mov a0h [r0++]
	shfi a1 a1 +0x0001
	sub a1 a0
	mov a0l [r1++]
ms_end:
	mov a0h [r1++]
	ret always

// Channel V_CH: alias reduction, IMDCT, polyphase filter.
synth:
	mov [0x{V_CH}] a1
	mov 0x{X0} a0
	tst0 0x0001 a1l
	brr {synth_x0} eq
	mov 0x{X1} a0
synth_x0:
	mov a0l [0x{V_X}]
	mov 0x{OV0} a0
	tst0 0x0001 a1l
	brr {synth_ov0} eq
	mov 0x{OV1} a0
synth_ov0:
	mov a0l [0x{V_OV}]
	mov 0x{RING0} a0
	tst0 0x0001 a1l
	brr {synth_ring0} eq
	mov 0x{RING1} a0
synth_ring0:
	mov a0l [0x{V_RING}]
	mov 0x{POS0} a0
	add a1 a0
	mov a0l [0x{V_POS}]
	mov 0x{JOB} a0
	add a1 a0
	mov a0l [0x{V_PCM}]
	add 0x{V_BLK0} a1
	mov a1l r0
	mov [r0] a0
	mov a0l [0x{V_BLOCK}]
	call 0x0000${alias} always
	call 0x0000${imdct} always
	call 0x0000${poly} always
	ret always

alias:
	mov [0x{V_BLOCK}] a0
	and 0x0003 a0
	mov 0x001e r7
	cmp 0x0002 a0
	brr {alias_go} neq
	mov [0x{V_BLOCK}] a0
	tst0 0x0004 a0l
	brr {alias_none} eq
	mov 0x0000 r7
alias_go:
	mov [0x{V_X}] a0
	add 0x0022 a0
	mov a0l r0
	add 0x0002 a0
	mov a0l r1
	mov 0x007d cfgi
	bkrep r7 0x0000${alias_sb}
	mov 0x{AL} r4
	bkrep 0x0007u8 0x0000${alias_pair}
	clr a0 always
	mpysu [r4] [r0++] a0
	maa [r4++] [r0--] a0
	macsu [r4] [r1++] a0
	maa [r4++] [r1--] a0
	add p* a0
	shfi a0 a0 +0x0001
	clr a1 always
	mpysu [r4] [r1++] a1
	maa [r4++] [r1--] a1
	macsu [r4] [r0++] a1
	maa [r4++] [r0--] a1
	add p* a1
	shfi a1 a1 +0x0001
	mov a0l [r0++]
	mov a0h [r0++s]
	mov a1l [r1++]
alias_pair:
	mov a1h [r1++]
	mov r0 a0
	add 0x0034 a0
	mov a0l r0
	mov r1 a0
	add 0x0014 a0
alias_sb:
	mov a0l r1
alias_none:
	ret always

imdct:
	clr a0 always
	mov a0l [0x{V_SB}]
	mov [0x{V_X}] a0
	mov a0l [0x{V_XSB}]
	mov [0x{V_OV}] a0
	mov a0l [0x{V_OVSB}]
imdct_sb:
	mov [0x{V_XSB}] a0
	mov a0l r3
	mov [0x{V_BLOCK}] a0
	and 0x0003 a0
	cmp 0x0002 a0
	brr {imdct_long} neq
	mov [0x{V_BLOCK}] a0
	tst0 0x0004 a0l
	br 0x0000${imdct_short} eq
	mov [0x{V_SB}] a0
	cmp 0x0002 a0
	br 0x0000${imdct_short} ge
	clr a0 always
imdct_long:
	// a0: block type; its window, 0 for types 0 and 2
	mov 0x{LW} a1
	cmp 0x0001 a0
	brr {imdct_lw} neq
	mov 0x{LW+24} a1
imdct_lw:
	cmp 0x0003 a0
	brr {imdct_lw3} neq
	mov 0x{LW+48} a1
imdct_lw3:
	mov a1l [0x{V_LW}]
	mov 0x{IL} r4
	mov 0x{Y} r2
	bkrep 0x0011u8 0x0000${long_out}
	mov r3 r0
	clr a0 always
	mpysu [r4] [r0++] a0
	maa [r4++] [r0++] a0
	bkrep 0x0010u8 0x0000${long_term}
	macsu [r4] [r0++] a0
long_term:
	maa [r4++] [r0++] a0
	add p* a0
	mov a0l [r2++]
long_out:
	mov a0h [r2++]
	mov [0x{V_LW}] a0
	mov a0l r4
	mov 0x{Z} r3
	mov 0x007d cfgi
	mov 0x{Y+10} r2
	bkrep 0x0008u8 0x0000${long_z1}
	clr a0 always
	mpysu [r4] [r2++] a0
	maa [r4++] [r2++s] a0
	add p* a0
	mov a0l [r3++]
long_z1:
	mov a0h [r3++]
	mov 0x{Y} r2
	bkrep 0x0011u8 0x0000${long_z2}
	clr a0 always
	mpysu [r4] [r2++] a0
	maa [r4++] [r2++] a0
	add p* a0
	mov a0l [r3++]
long_z2:
	mov a0h [r3++]
	mov 0x{Y+22} r2
	bkrep 0x0008u8 0x0000${long_z3}
	clr a0 always
	mpysu [r4] [r2++] a0
	maa [r4++] [r2++s] a0
	add p* a0
	mov a0l [r3++]
long_z3:
	mov a0h [r3++]
	br 0x0000${imdct_overlap} always

imdct_short:
	clr a0 always
	mov 0x{Z} r0
	bkrep 0x0047u8 0x0000${short_clear}
short_clear:
	mov a0l [r0++]
	mov 0x{Z+C} r1
	mov 0x0002 a0
	mov a0l [0x{V_W}]
short_window:
	mov 0x{IS} r4
	mov 0x{Y} r2
	mov 0x0005 cfgi
	bkrep 0x0005u8 0x0000${short_out}
	mov r3 r0
	clr a0 always
	mpysu [r4] [r0++] a0
	maa [r4++] [r0++s] a0
	bkrep 0x0004u8 0x0000${short_term}
	macsu [r4] [r0++] a0
short_term:
	maa [r4++] [r0++s] a0
	add p* a0
	mov a0l [r2++]
short_out:
	mov a0h [r2++]
	mov 0x{SW} r4
	mov 0x007d cfgi
	mov 0x{Y+4} r2
	bkrep 0x0002u8 0x0000${short_z1}
	mov [r1++] y0
	mov [r1--] a0h
	or y0 a0
	mpysu [r4] [r2++] a0
	maa [r4++] [r2++s] a0
	add p* a0
	mov a0l [r1++]
short_z1:
	mov a0h [r1++]
	mov 0x{Y} r2
	bkrep 0x0005u8 0x0000${short_z2}
	mov [r1++] y0
	mov [r1--] a0h
	or y0 a0
	mpysu [r4] [r2++] a0
	maa [r4++] [r2++] a0
	add p* a0
	mov a0l [r1++]
short_z2:
	mov a0h [r1++]
	mov 0x{Y+A} r2
	bkrep 0x0002u8 0x0000${short_z3}
	mov [r1++] y0
	mov [r1--] a0h
	or y0 a0
	mpysu [r4] [r2++] a0
	maa [r4++] [r2++s] a0
	add p* a0
	mov a0l [r1++]
short_z3:
	mov a0h [r1++]
	// The next window starts six values on, in the input (one value) and in z (6 of 12).
	mov r1 a0
	sub 0x000c a0
	mov a0l r1
	mov r3 a0
	add 0x0002 a0
	mov a0l r3
	mov [0x{V_W}] a0
	sub 0x0001 a0
	mov a0l [0x{V_W}]
	br 0x0000${short_window} ge

imdct_overlap:
	mov [0x{V_SB}] a0
	mov a0l r7
	mov 0x{Z} r0
	mov 0x{Z+24} r1
	mov [0x{V_OVSB}] a0
	mov a0l r2
	mov [0x{V_XSB}] a0
	mov a0l r3
	bkrep 0x0008u8 0x0000${overlap_pair}
	mov [r0++] y0
	mov [r0++] a0h
	or y0 a0
	mov [r2++] y0
	mov [r2--] a1h
	or y0 a1
	add a1 a0
	mov [r1++] y0
	mov y0 [r2++]
	mov [r1++] y0
	mov y0 [r2++]
	mov a0l [r3++]
	mov a0h [r3++]
	mov [r0++] y0
	mov [r0++] a0h
	or y0 a0
	mov [r2++] y0
	mov [r2--] a1h
	or y0 a1
	add a1 a0
	mov [r1++] y0
	mov y0 [r2++]
	mov [r1++] y0
	mov y0 [r2++]
	tst0 0x0001 r7
	neg a0 neq
	mov a0l [r3++]
overlap_pair:
	mov a0h [r3++]
	mov [0x{V_XSB}] a0
	add 0x0024 a0
	mov a0l [0x{V_XSB}]
	mov [0x{V_OVSB}] a0
	add 0x0024 a0
	mov a0l [0x{V_OVSB}]
	mov [0x{V_SB}] a0
	add 0x0001 a0
	mov a0l [0x{V_SB}]
	cmp 0x0020 a0
	brr {imdct_more} ge
	br 0x0000${imdct_sb} always
imdct_more:
	ret always

poly:
	clr a0 always
	mov a0l [0x{V_T}]
poly_slot:
	// Fold: E[k] = u[k] + u[31-k], O[k] = u[k] - u[31-k], u[k] = X[18k + t].
	mov [0x{V_T}] a0
	shfi a0 a0 +0x0001
	add [0x{V_X}] a0
	mov a0l r0
	add 0x045c a0
	mov a0l r4
	mov 0x0023 cfgi
	mov 0x005b cfgj
	mov 0x{E} r2
	mov 0x{O} r3
	bkrep 0x000fu8 0x0000${fold_end}
	mov [r0++] y0
	mov [r0++s] a0h
	or y0 a0
	mov [r4++] y0
	mov [r4++s] a1h
	or y0 a1
	add a1 a0
	mov a0l [r2++]
	mov a0h [r2++]
	shfi a1 a1 +0x0001
	sub a1 a0
	mov a0l [r3++]
fold_end:
	mov a0h [r3++]
	// The new row goes to entries pos and pos + 16 of each column.
	mov [0x{V_POS}] a0
	mov a0l r0
	mov [r0] a0
	add 0x0001 a0
	and 0x000f a0
	mov a0l [r0]
	shfi a0 a0 +0x0001
	add [0x{V_RING}] a0
	mov a0l r2
	add 0x0020 a0
	mov a0l r3
	mov a0l [0x{V_BASE}]
	mov 0x003f cfgi
	mov 0x{DCT} r5
	bkrep 0x000fu8 0x0000${dct_pair}
	mov 0x{E} r0
	mov [r5++] y0
	clr a0 always
	mpysu y0 [r0++] a0
	maa y0 [r0++] a0
	bkrep 0x000eu8 0x0000${dct_even}
	mov [r5++] y0
	macsu y0 [r0++] a0
dct_even:
	maa y0 [r0++] a0
	add p* a0
	mov a0l [r2++]
	mov a0h [r2++s]
	mov a0l [r3++]
	mov a0h [r3++s]
	mov 0x{O} r0
	mov [r5++] y0
	clr a0 always
	mpysu y0 [r0++] a0
	maa y0 [r0++] a0
	bkrep 0x000eu8 0x0000${dct_odd}
	mov [r5++] y0
	macsu y0 [r0++] a0
dct_odd:
	maa y0 [r0++] a0
	add p* a0
	mov a0l [r2++]
	mov a0h [r2++s]
	mov a0l [r3++]
dct_pair:
	mov a0h [r3++s]
	// Window: per output, ages 0, 2, .. 14 of column a, then 1, 3, .. 15 of column b.
	mov 0x007b cfgi
	mov [0x{V_NCH}] a0
	mov a0l cfgj
	mov [0x{V_PCM}] a0
	mov a0l r5
	mov 0x{WIN} r4
	mov 0x{COLS} r3
	mov 0x{V_BASE} r0
	bkrep 0x001fu8 0x0000${window_out}
	mov [r3++] a0
	add [r0] a0
	mov a0l r1
	mov [r3++] a0
	add [r0] a0
	mov a0l r2
	mov 0x0020 a0
	mpysu [r4] [r1++] a0
	maa [r4++] [r1++s] a0
	bkrep 0x0006u8 0x0000${window_a}
	macsu [r4] [r1++] a0
window_a:
	maa [r4++] [r1++s] a0
	bkrep 0x0007u8 0x0000${window_b}
	macsu [r4] [r2++] a0
window_b:
	maa [r4++] [r2++s] a0
	add p* a0
	shfi a0 a0 -0x0006
	cmp 0x7fff a0
	brr {window_hi} le
	mov 0x7fff a0
window_hi:
	cmp 0x8000 a0
	brr {window_lo} ge
	mov 0x8000 a0
window_lo:
	nop
window_out:
	mov a0l [r5++s]
	mov r5 a0
	mov a0l [0x{V_PCM}]
	mov [0x{V_T}] a0
	add 0x0001 a0
	mov a0l [0x{V_T}]
	cmp 0x0012 a0
	brr {poly_more} ge
	br 0x0000${poly_slot} always
poly_more:
	ret always
synth_end:
