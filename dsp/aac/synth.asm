// SPDX-License-Identifier: MIT
// FW89's AAC-LC synthesis job (doc/aac-dsp.md), run by dsp/mp3/core.asm's worker from the stock
// idle loop in MP3's codec overlay. The C model services/audiod/decoder/src/aac_synth.c does the
// same operations in the same order.
//
// A 32-bit value x times a Q15 coefficient c is (c * low half) >> 16 (mpysu, then maa) plus
// c * high half (macsu or add p): floor(x * c / 65536). Sums stay below 2^35, so the 36-bit
// accumulator holds them exactly; stores keep the low 32 bits. Shifts by sv are clamped to
// -32..32. At most two block repeats are nested. The variables are on data page V_PAGE.
.include "layout.inc"

segment p {SYNTH}
job:
	push cfgi
	push cfgj
	push sv
	push st1
	load 0x{V_PAGE}u8 page
	mov [0x{JOB}] a0
	mov a0l [page:0x{V_FLAGS}u8]
	mov 0x0001 a1
	tst0 0x{F_STEREO} a0l
	brr {job_mono} eq
	mov 0x0002 a1
job_mono:
	mov a1l [page:0x{V_NCH}u8]
	mov [0x{JOB+1}] a0
	mov a0l [page:0x{V_WIN0}u8]
	mov [0x{JOB+2}] a0
	mov a0l [page:0x{V_WIN1}u8]
	mov 0x{JOB+C} a0
	mov a0l [page:0x{V_DATA}u8]
	clr a0 always
	tst0 0x{F_RESET} [page:0x{V_FLAGS}u8]
	brr {job_kept} eq
	mov 0x{OV0} r0
	mov 0x07ff r7
	bkrep r7 0x0000${job_clear}
job_clear:
	mov a0l [r0++]
job_kept:
	mov a0l [page:0x{V_CH}u8]
	call 0x0000${load} always
	mov [page:0x{V_NCH}u8] a0
	cmp 0x0002 a0
	brr {job_loaded} neq
	mov 0x0001 a0
	mov a0l [page:0x{V_CH}u8]
	call 0x0000${load} always
	call 0x0000${stereo} always
job_loaded:
	clr a0 always
	mov a0l [page:0x{V_CH}u8]
job_tns:
	call 0x0000${tns} always
	mov [page:0x{V_CH}u8] a0
	add 0x0001 a0
	mov a0l [page:0x{V_CH}u8]
	cmp [page:0x{V_NCH}u8] a0
	brr {job_tns} lt
	// The rounding terms of PCM and overlap runs, then the channels' transforms.
	mov 0x{T} r0
	mov 0x0400 a0
	clr a1 always
	bkrep 0x003fu8 0x0000${job_t}
	mov a0l [r0++]
job_t:
	mov a1l [r0++]
	mov 0x0800 a0
	bkrep 0x003fu8 0x0000${job_t2}
	mov a0l [r0++]
job_t2:
	mov a1l [r0++]
	clr a0 always
	mov a0l [page:0x{V_CH}u8]
job_transform:
	call 0x0000${transform} always
	mov [page:0x{V_CH}u8] a0
	add 0x0001 a0
	mov a0l [page:0x{V_CH}u8]
	cmp [page:0x{V_NCH}u8] a0
	brr {job_transform} lt
	// Mono PCM went to every other word: close the gaps.
	cmp 0x0001 a0
	brr {job_done} neq
	mov 0x0002 cfgi
	mov 0x{JOB} r0
	mov 0x{JOB} r1
	mov 0x03ff r7
	bkrep r7 0x0000${job_pack}
	mov [r0++s] a0
job_pack:
	mov a0l [r1++]
job_done:
	pop st1
	pop sv
	pop cfgj
	pop cfgi
	ret always

// sv = a0, clamped to -32..32.
set_sv:
	cmp 0x0020 a0
	brr {sv_high} le
	mov 0x0020 a0
sv_high:
	cmp 0xffe0 a0
	brr {sv_low} ge
	mov 0xffe0 a0
sv_low:
	mov a0l sv
	ret always

// a0 = br alpha + bi beta, a1 = bi alpha - br beta: r0 = br, r1 = bi.
cmul:
	clr a0 always
	clr a1 always
	mov [page:0x{V_A}u8] y0
	mpysu y0 [r0++] a0
	maa y0 [r0--] a0
	macsu y0 [r1++] a0
	maa y0 [r1--] a1
	mov [page:0x{V_B}u8] y0
	macsu y0 [r1++] a1
	maa y0 [r1--] a0
	mov [page:0x{V_NB}u8] y0
	macsu y0 [r0++] a0
	maa y0 [r0--] a1
	add p* a1
	ret always

// V_X = X0 or X1 for channel V_CH, also in a0; a1 = V_CH.
channel:
	mov [page:0x{V_CH}u8] a1
	mov 0x{X0} a0
	tst0 0x0001 a1l
	brr {channel_x0} eq
	mov 0x{X1} a0
channel_x0:
	mov a0l [page:0x{V_X}u8]
	ret always

// Channel V_CH: its spectrum from the job into X0 or X1, zeros elsewhere.
load:
	call 0x0000${channel} always
	mov a0l r0
	clr a0 always
	mov 0x07ff r7
	bkrep r7 0x0000${load_zero}
load_zero:
	mov a0l [r0++]
	mov a1 a0
	add 0x{A_TNS} a0
	mov a0l r2
	add 0x{JOB+3} a1
	mov a1l r1
	mov [r1++] a0
	mov a0l [page:0x{V_CNT}u8]
	modr [r1++]
	mov [r1++] a0
	mov a0l [page:0x{V_SEGS}u8]
	modr [r1++]
	mov [r1++] a0
	mov a0l [page:0x{V_PATCH}u8]
	modr [r1++]
	mov [r1] a0
	modr [r2++]
	modr [r2++]
	tst0 0x{F_DEQUANT} [page:0x{V_FLAGS}u8]
	brr {load_coef} eq
	mov a0l [r2]
	br 0x0000${dequant} always
load_coef:
	// An exponent per 16 coefficients, then the mantissas; no TNS.
	clr a0 always
	mov a0l [r2]
	mov [page:0x{V_DATA}u8] r1
	mov [page:0x{V_DATA}u8] a0
	add [page:0x{V_SEGS}u8] a0
	mov a0l r2
	mov [page:0x{V_X}u8] r0
	mov [page:0x{V_CNT}u8] a1
coef_group:
	cmp 0x0000 a1
	brr {coef_done} le
	mov [r1++] sv
	mov a1 a0
	cmp 0x0010 a0
	brr {coef_n} le
	mov 0x0010 a0
coef_n:
	sub 0x0001 a0
	mov a0l r7
	bkrep r7 0x0000${coef_value}
	mov [r2++] a0
	shfc a0 a0 always
	mov a0l [r0++]
coef_value:
	mov a0h [r0++]
	sub 0x0010 a1
	brr {coef_group} always
coef_done:
	mov r2 [page:0x{V_DATA}u8]
	ret always

dequant:
	mov [page:0x{V_DATA}u8] r2
	mov [page:0x{V_SEGS}u8] a0
	mov a0 a1
	shfi a1 a1 +0x0001
	add a1 a0
	add [page:0x{V_DATA}u8] a0
	mov a0l r1
dq_segment:
	mov [page:0x{V_SEGS}u8] a0
	sub 0x0001 a0
	br 0x0000${dq_patches} lt
	mov a0l [page:0x{V_SEGS}u8]
	mov [r2++] a0
	mov a0 a1
	and 0x0fff a0
	mov a0l [page:0x{V_FIRST}u8]
	shfi a1 a1 -0x000c
	and 0x000f a1
	mov a1l [page:0x{V_WINS}u8]
	mov [r2++] a0
	mov a0l [page:0x{V_LEN}u8]
	mov [r2++] a0
	mov a0 a1
	and 0x0003 a1
	add 0x{FRAC} a1
	mov a1l r3
	mov [r3] y0
	shfi a0 a0 -0x0002
	sub 0x000c a0
	call 0x0000${set_sv} always
dq_window:
	mov [page:0x{V_FIRST}u8] a0
	shfi a0 a0 +0x0001
	add [page:0x{V_X}u8] a0
	mov a0l r0
	mov [page:0x{V_LEN}u8] a0
	sub 0x0001 a0
	brr {dq_next} lt
	mov a0l r7
	bkrep r7 0x0000${dq_value}
	mov [r1++] a1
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
dq_value:
	mov a0h [r0++]
dq_next:
	mov [page:0x{V_FIRST}u8] a0
	add 0x0080 a0
	mov a0l [page:0x{V_FIRST}u8]
	mov [page:0x{V_WINS}u8] a0
	sub 0x0001 a0
	mov a0l [page:0x{V_WINS}u8]
	brr {dq_window} ge
	br 0x0000${dq_segment} always
dq_patches:
	mov [page:0x{V_PATCH}u8] a1
dq_patch:
	sub 0x0001 a1
	brr {dq_tns} lt
	mov [r1++] a0
	shfi a0 a0 +0x0001
	add [page:0x{V_X}u8] a0
	mov a0l r0
	mov [r1++] a0
	mov a0l [r0++]
	mov [r1++] a0
	mov a0l [r0++]
	brr {dq_patch} always
dq_tns:
	// The TNS filters stay in the job until tns runs: their address and words.
	mov [page:0x{V_CH}u8] a0
	add 0x{A_TNS} a0
	mov a0l r0
	mov r1 [r0]
	modr [r0++]
	modr [r0++]
	mov r1 a0
	add [r0] a0
	mov a0l [page:0x{V_DATA}u8]
	ret always

// Mid/side and intensity bands: X0 and X1.
stereo:
	mov [0x{JOB+B}] a0
	mov a0l [page:0x{V_CNT}u8]
	mov [page:0x{V_DATA}u8] r2
st_band:
	mov [page:0x{V_CNT}u8] a0
	sub 0x0001 a0
	br 0x0000${st_done} lt
	mov a0l [page:0x{V_CNT}u8]
	mov [r2++] a0
	mov a0 a1
	and 0x0fff a0
	mov a0l [page:0x{V_FIRST}u8]
	shfi a1 a1 -0x000c
	and 0x000f a1
	mov a1l [page:0x{V_WINS}u8]
	mov [r2++] a0
	mov a0l [page:0x{V_LEN}u8]
	mov [r2++] a0
	mov a0l [page:0x{V_TMP}u8]
	mov a0l y0
	mov [r2++] a0
	call 0x0000${set_sv} always
st_window:
	mov [page:0x{V_FIRST}u8] a0
	shfi a0 a0 +0x0001
	mov a0 a1
	add 0x{X0} a0
	mov a0l r0
	add 0x{X1} a1
	mov a1l r1
	mov [page:0x{V_LEN}u8] a0
	sub 0x0001 a0
	brr {st_next} lt
	mov a0l r7
	tst0 0xffff [page:0x{V_TMP}u8]
	brr {st_intensity} neq
	bkrep r7 0x0000${st_ms}
	clr a0 always
	addl [r0++] a0
	addh [r0--] a0
	mov a0 a1
	addl [r1++] a0
	addh [r1--] a0
	subl [r1++] a1
	subh [r1--] a1
	mov a0l [r0++]
	mov a0h [r0++]
	mov a1l [r1++]
st_ms:
	mov a1h [r1++]
	brr {st_next} always
st_intensity:
	bkrep r7 0x0000${st_is}
	clr a0 always
	mpysu y0 [r0++] a0
	maa y0 [r0++] a0
	add p* a0
	shfc a0 a0 always
	mov a0l [r1++]
st_is:
	mov a0h [r1++]
st_next:
	mov [page:0x{V_FIRST}u8] a0
	add 0x0080 a0
	mov a0l [page:0x{V_FIRST}u8]
	mov [page:0x{V_WINS}u8] a0
	sub 0x0001 a0
	mov a0l [page:0x{V_WINS}u8]
	brr {st_window} ge
	br 0x0000${st_band} always
st_done:
	ret always

// Channel V_CH's TNS filters, each x[n] += (sum of a[j] x[n - (j + 1) step]) << shift.
tns:
	call 0x0000${channel} always
	mov a1 a0
	add 0x{A_TNS} a0
	mov a0l r0
	mov [r0++] r1
	modr [r0++]
	mov r1 a0
	add [r0] a0
	mov a0l [page:0x{V_TEND}u8]
tns_filter:
	mov r1 a0
	cmp [page:0x{V_TEND}u8] a0
	brr {tns_go} lt
	ret always
tns_go:
	mov [r1++] a0
	shfi a0 a0 +0x0001
	add [page:0x{V_X}u8] a0
	mov a0l r3
	mov [r1++] a0
	mov a0l [page:0x{V_LEN}u8]
	mov [r1++] a1
	mov [r1++] a0
	call 0x0000${set_sv} always
	mov r1 [page:0x{V_CO}u8]
	mov a1 a0
	and 0x00ff a0
	mov a0l [page:0x{V_ORDER}u8]
	mov r1 a0
	add [page:0x{V_ORDER}u8] a0
	mov a0l r1
	// Upwards the previous value is two words below and the walk steps -3 after a high half;
	// downwards two words above, +1, and the next value four words below the stored one.
	mov 0x007d cfgi
	mov 0xfffe a0
	mov a0l [page:0x{V_DPREV}u8]
	clr a0 always
	mov a0l [page:0x{V_DNEXT}u8]
	tst0 0x{F_TNS_DOWN} a1l
	brr {tns_up} eq
	mov 0x0001 cfgi
	mov 0x0002 a0
	mov a0l [page:0x{V_DPREV}u8]
	mov 0xfffc a0
	mov a0l [page:0x{V_DNEXT}u8]
	clr a0 always
tns_up:
	mov a0l [page:0x{V_I}u8]
tns_value:
	mov [page:0x{V_LEN}u8] a0
	sub 0x0001 a0
	brr {tns_filter} lt
	mov a0l [page:0x{V_LEN}u8]
	mov r3 a0
	add [page:0x{V_DPREV}u8] a0
	mov a0l r0
	clr a1 always
	mov [page:0x{V_I}u8] a0
	cmp [page:0x{V_ORDER}u8] a0
	brr {tns_terms} le
	mov [page:0x{V_ORDER}u8] a0
tns_terms:
	sub 0x0001 a0
	brr {tns_add} lt
	mov a0l r7
	mov [page:0x{V_CO}u8] r4
	mpyi y0 +0x0000
	bkrep r7 0x0000${tns_term}
	mov [r4++] y0
	macsu y0 [r0++] a1
tns_term:
	maa y0 [r0++s] a1
	add p* a1
	shfc a1 a1 always
tns_add:
	addl [r3++] a1
	addh [r3--] a1
	mov a1l [r3++]
	mov a1h [r3++]
	mov r3 a0
	add [page:0x{V_DNEXT}u8] a0
	mov a0l r3
	addv 0x0001 [page:0x{V_I}u8]
	brr {tns_value} always

// Channel V_CH: IMDCT and overlap, PCM to JOB + channel, every other word.
transform:
	call 0x0000${channel} always
	mov a0l [page:0x{V_Y}u8]
	mov 0x{OV0} a0
	tst0 0x0001 a1l
	brr {tr_ov0} eq
	mov 0x{OV1} a0
tr_ov0:
	mov a0l [page:0x{V_OV}u8]
	mov 0x{JOB} a0
	add a1 a0
	mov a0l [page:0x{V_PCM}u8]
	add 0x{A_WIN} a1
	mov a1l r0
	mov [r0] a0
	mov a0l [page:0x{V_TMP}u8]
	and 0x0003 a0
	mov 0x{PARAMS} a1
	cmp 0x0002 a0
	brr {tr_long} neq
	mov 0x{PARAMS+7} a1
tr_long:
	mov a1l r0
	mov 0x{A_PARAMS} r1
	bkrep 0x0006u8 0x0000${tr_params}
	mov [r0++] a0
tr_params:
	mov a0l [r1++]
tr_block:
	mov [page:0x{V_M}u8] a0
	shfi a0 a0 -0x0001
	mov a0l [page:0x{V_N}u8]
	call 0x0000${dct4} always
	mov [page:0x{V_M}u8] a0
	shfi a0 a0 +0x0001
	add [page:0x{V_Y}u8] a0
	mov a0l [page:0x{V_Y}u8]
	mov [page:0x{V_BLK}u8] a0
	sub 0x0001 a0
	mov a0l [page:0x{V_BLK}u8]
	brr {tr_block} gt
	// Window slots 0-3 (long previous, long current, short previous, short current shape).
	mov 0x{SLOTS} r1
	clr a0 always
	mov a0l [page:0x{V_I}u8]
tr_slot:
	mov [page:0x{V_TMP}u8] a1
	shfi a1 a1 -0x0002
	tst0 0x0001 a0l
	brr {tr_cur} neq
	shfi a1 a1 -0x0001
tr_cur:
	and 0x0001 a1
	and 0x0002 a0
	add a1 a0
	shfi a0 a0 +0x0001
	add 0x{SHAPES} a0
	mov a0l r0
	mov [r0++] a0
	mov a0l [r1++]
	mov [r0] a0
	mov a0l [r1++]
	mov [page:0x{V_I}u8] a0
	add 0x0001 a0
	mov a0l [page:0x{V_I}u8]
	cmp 0x0004 a0
	brr {tr_slot} lt
	mov [page:0x{V_TMP}u8] a0
	and 0x0003 a0
	shfi a0 a0 +0x0001
	add 0x{TPL} a0
	mov a0l r0
	mov [r0++] a0
	mov a0l [page:0x{V_RUN}u8]
	mov [r0] a0
	mov a0l [page:0x{V_RUNS}u8]
tr_run:
	mov [page:0x{V_RUNS}u8] a0
	sub 0x0001 a0
	brr {tr_next} ge
	ret always
tr_next:
	mov a0l [page:0x{V_RUNS}u8]
	mov [page:0x{V_RUN}u8] r5
	mov [r5++] a0
	mov a0l [page:0x{V_RW0}u8]
	mov [r5++] a0
	mov a0l [page:0x{V_RW1}u8]
	mov [r5++] a0
	mov a0l [page:0x{V_RW2}u8]
	mov [r5++] a0
	mov a0l [page:0x{V_P}u8]
	mov r5 [page:0x{V_RUN}u8]
	// The spectrum, forwards or backwards.
	mov [page:0x{V_RW0}u8] a0
	mov a0 a1
	and 0x03ff a0
	shfi a0 a0 +0x0001
	add [page:0x{V_X}u8] a0
	mov a0l r0
	mov 0x0001 cfgi
	tst0 0x{Y_BACK} a1l
	brr {tr_forward} eq
	mov 0x007d cfgi
tr_forward:
	// The window: its slot's table at offset * step, forwards or backwards.
	mov [page:0x{V_RW1}u8] a1
	mov a1 a0
	shfi a0 a0 -0x000a
	and 0x000e a0
	add 0x{SLOTS} a0
	mov a0l r1
	mov [r1++] a0
	and 0x07ff a1
	mov a1l y0
	mpy y0 [r1] a1
	add p* a0
	mov a0l r4
	mov [r1] a0
	tst0 0x{W_BACK} [page:0x{V_RW1}u8]
	brr {tr_wforward} eq
	neg a0 always
tr_wforward:
	and 0x007f a0
	mov a0l cfgj
	mov [page:0x{V_RW2}u8] a0
	and 0x03ff a0
	mov a0l [page:0x{V_LEN}u8]
	// Chunks of 64 values: the rounding term, or the carry of the previous short window.
tr_chunk:
	mov [page:0x{V_P}u8] a0
	mov 0x{T} a1
	cmp 0x0400 a0
	brr {tr_pcm_term} lt
	mov 0x{T2} a1
tr_pcm_term:
	mov a1l r1
	and 0x007f a0
	shfi a0 a0 +0x0001
	add 0x{C} a0
	tst0 0x{R_ADD} [page:0x{V_RW2}u8]
	brr {tr_no_add} eq
	mov a0l r1
tr_no_add:
	tst0 0x{R_CARRY} [page:0x{V_RW2}u8]
	brr {tr_out} eq
	mov a0l r3
	clr a0 always
	bkrep 0x003fu8 0x0000${tr_carry}
	mov [r4++s] y0
	mpysu y0 [r0++] a0
	maa y0 [r0++s] a0
	add p* a0
	tst0 0x{NEG} [page:0x{V_RW0}u8]
	neg a0 neq
	addl [r1++] a0
	addh [r1++] a0
	mov a0l [r3++]
	mov a0h [r3++]
tr_carry:
	clr a0 always
	br 0x0000${tr_more} always
tr_out:
	mov [page:0x{V_P}u8] a0
	cmp 0x0400 a0
	brr {tr_overlap} ge
	mov a0 a1
	add [page:0x{V_OV}u8] a1
	mov a1l r2
	shfi a0 a0 +0x0001
	add [page:0x{V_PCM}u8] a0
	mov a0l r3
	clr a0 always
	bkrep 0x003fu8 0x0000${tr_pcm}
	mov [r4++s] y0
	mpysu y0 [r0++] a0
	maa y0 [r0++s] a0
	add p* a0
	tst0 0x{NEG} [page:0x{V_RW0}u8]
	neg a0 neq
	addl [r1++] a0
	addh [r1++] a0
	mov [r2++] a1
	shfi a1 a1 +0x000c
	add a1 a0
	shfi a0 a0 -0x000b
	cmp 0x7fff a0
	brr {tr_pcm_high} le
	mov 0x7fff a0
tr_pcm_high:
	cmp 0x8000 a0
	brr {tr_pcm_low} ge
	mov 0x8000 a0
tr_pcm_low:
	mov a0l [r3++]
	modr [r3++]
tr_pcm:
	clr a0 always
	brr {tr_more} always
tr_overlap:
	sub 0x0400 a0
	add [page:0x{V_OV}u8] a0
	mov a0l r2
	clr a0 always
	bkrep 0x003fu8 0x0000${tr_ov}
	mov [r4++s] y0
	mpysu y0 [r0++] a0
	maa y0 [r0++s] a0
	add p* a0
	tst0 0x{NEG} [page:0x{V_RW0}u8]
	neg a0 neq
	addl [r1++] a0
	addh [r1++] a0
	shfi a0 a0 -0x000c
	cmp 0x7fff a0
	brr {tr_ov_high} le
	mov 0x7fff a0
tr_ov_high:
	cmp 0x8000 a0
	brr {tr_ov_low} ge
	mov 0x8000 a0
tr_ov_low:
	mov a0l [r2++]
tr_ov:
	clr a0 always
tr_more:
	mov [page:0x{V_P}u8] a0
	add 0x0040 a0
	mov a0l [page:0x{V_P}u8]
	mov [page:0x{V_LEN}u8] a0
	sub 0x0040 a0
	mov a0l [page:0x{V_LEN}u8]
	br 0x0000${tr_chunk} gt
	br 0x0000${tr_run} always

// The DCT-IV of V_M values at V_Y: pre-twiddle, complex FFT of V_N, post-twiddle.
dct4:
	mov [page:0x{V_E}u8] a0
	mov a0l sv
	mov [page:0x{V_FS}u8] a0
	mov a0l cfgj
	neg a0 always
	and 0x007f a0
	mov a0l cfgi
	mov [page:0x{V_PF}u8] r4
	mov [page:0x{V_PB}u8] r2
	call 0x0000${ends} always
	bkrep r7 0x0000${pre_end}
	mov [r4++s] a0
	mov a0l [page:0x{V_B}u8]
	neg a0 always
	mov a0l [page:0x{V_NB}u8]
	mov [r2++s] a0
	mov a0l [page:0x{V_A}u8]
	mov r3 r0
	mov r5 r1
	modr [r1--]
	call 0x0000${cmul} always
	shfc a0 a0 always
	shfc a1 a1 always
	mov a0l [r3++]
	mov a0h [r3++]
	mov a1 a0
	mov a0 b0
	mov [r4++s] a0
	mov a0l [page:0x{V_A}u8]
	mov [r2++s] a0
	mov a0l [page:0x{V_B}u8]
	neg a0 always
	mov a0l [page:0x{V_NB}u8]
	mov r5 r0
	modr [r0--]
	modr [r0--]
	modr [r0--]
	mov r3 r1
	call 0x0000${cmul} always
	shfc a0 a0 always
	shfc a1 a1 always
	mov a1h [r5--]
	mov a1l [r5--]
	mov a0h [r5--]
	mov a0l [r5--]
	mov b0 a1
	mov a1l [r3++]
pre_end:
	mov a1h [r3++]

	// Bit reversal of the complex values: j (a1) counts in reverse, from the top bit V_JN.
	mov 0x0004 cfgi
	mov [page:0x{V_Y}u8] r0
	clr a1 always
	mov a1l [page:0x{V_I}u8]
	mov [page:0x{V_N}u8] a0
	shfi a0 a0 -0x0001
	mov a0l [page:0x{V_JN}u8]
	shfi a0 a0 +0x0001
	sub 0x0001 a0
	mov a0l r7
	bkrep r7 0x0000${rev_end}
	cmp [page:0x{V_I}u8] a1
	brr {rev_skip} le
	mov a1 a0
	shfi a0 a0 +0x0002
	add [page:0x{V_Y}u8] a0
	mov a0l r1
	mov r0 r2
	bkrep 0x0003u8 0x0000${rev_swap}
	mov [r1] a0
	mov [r2] y0
	mov a0l [r2++]
rev_swap:
	mov y0 [r1++]
rev_skip:
	addv 0x0001 [page:0x{V_I}u8]
	mov [page:0x{V_JN}u8] a0
rev_bit:
	tst0 a0l a1
	brr {rev_set} eq
	xor a0l a1
	shfi a0 a0 -0x0001
	brr {rev_bit} neq
rev_set:
	or a0l a1
rev_end:
	modr [r0++s]

	// Radix-2 stages: span h, twiddle k * 1024 / h of SE for the butterflies k, k + 2h, ..
	// V_JN: butterflies per twiddle - 1.
	mov 0x007d cfgi
	mov 0x0001 a0
	mov a0l [page:0x{V_H}u8]
	mov 0x0400 a0
	mov a0l [page:0x{V_TS}u8]
	mov [page:0x{V_JN}u8] a0
	sub 0x0001 a0
	mov a0l [page:0x{V_JN}u8]
fft_stage:
	mov [page:0x{V_H}u8] a0
	cmp [page:0x{V_N}u8] a0
	br 0x0000${post} ge
	shfi a0 a0 +0x0002
	mov a0l [page:0x{V_H4}u8]
	shfi a0 a0 +0x0001
	sub 0x0004 a0
	mov a0l [page:0x{V_STR}u8]
	clr a0 always
	mov a0l [page:0x{V_T}u8]
	mov [page:0x{V_Y}u8] a0
	mov a0l [page:0x{V_PA}u8]
	mov [page:0x{V_H}u8] a0
	sub 0x0001 a0
	mov a0l r7
	bkrep r7 0x0000${fft_k}
	mov [page:0x{V_T}u8] a0
	mov 0x{SE+200} a1
	cmp 0x0200 a0
	brr {fft_second} gt
	sub a0 a1
	add 0x{SE} a0
	mov a1l r1
	mov a0l r3
	mov [r1] a0
	mov a0l [page:0x{V_A}u8]
	mov [r3] a0
	brr {fft_twiddle} always
fft_second:
	sub a0 a1
	add 0x0200 a1
	add 0x{SE-200} a0
	mov a0l r1
	mov a1l r3
	mov [r1] a0
	neg a0 always
	mov a0l [page:0x{V_A}u8]
	mov [r3] a0
fft_twiddle:
	mov a0l [page:0x{V_B}u8]
	neg a0 always
	mov a0l [page:0x{V_NB}u8]
	mov [page:0x{V_PA}u8] a0
	mov a0l r2
	add [page:0x{V_H4}u8] a0
	mov a0l r0
	mov [page:0x{V_JN}u8] r7
	bkrep r7 0x0000${fft_j}
	// r0 = b, r2 = a: a1 = b * w / 2 (real), a0 its imaginary part; then a + 2S, a - 2S.
	clr a0 always
	clr a1 always
	mov [page:0x{V_A}u8] y0
	mpysu y0 [r0++] a1
	maa y0 [r0++] a1
	macsu y0 [r0++] a1
	maa y0 [r0--] a0
	mov [page:0x{V_B}u8] y0
	macsu y0 [r0++] a0
	maa y0 [r0++s] a1
	mov [page:0x{V_NB}u8] y0
	macsu y0 [r0++] a1
	maa y0 [r0--] a0
	add p* a0
	mov a0 b0
	shfi a1 a0 +0x0001
	addl [r2++] a0
	addh [r2--] a0
	mov a0l [r2++]
	mov a0h [r2++]
	shfi a1 a1 +0x0002
	sub a1 a0
	mov a0l [r0++]
	mov a0h [r0++]
	mov b0 a1
	shfi a1 a0 +0x0001
	addl [r2++] a0
	addh [r2--] a0
	mov a0l [r2++]
	mov a0h [r2++]
	shfi a1 a1 +0x0002
	sub a1 a0
	mov a0l [r0++]
	mov a0h [r0++]
	mov r2 a0
	add [page:0x{V_STR}u8] a0
	mov a0l r2
	add [page:0x{V_H4}u8] a0
fft_j:
	mov a0l r0
	addv 0x0004 [page:0x{V_PA}u8]
	mov [page:0x{V_T}u8] a0
	add [page:0x{V_TS}u8] a0
fft_k:
	mov a0l [page:0x{V_T}u8]
	mov [page:0x{V_H}u8] a0
	shfi a0 a0 +0x0001
	mov a0l [page:0x{V_H}u8]
	mov [page:0x{V_TS}u8] a0
	shfi a0 a0 -0x0001
	mov a0l [page:0x{V_TS}u8]
	mov [page:0x{V_JN}u8] a0
	shfi a0 a0 -0x0001
	mov a0l [page:0x{V_JN}u8]
	br 0x0000${fft_stage} always

	// Post-twiddle, from SE forwards and backwards.
post:
	mov [page:0x{V_QS}u8] a0
	mov a0l cfgj
	neg a0 always
	and 0x007f a0
	mov a0l cfgi
	mov 0x{SE} r4
	mov 0x{SE+200} r2
	call 0x0000${ends} always
	bkrep r7 0x0000${post_end}
	mov [r4++s] a0
	mov a0l [page:0x{V_A}u8]
	mov [r2++s] a0
	mov a0l [page:0x{V_B}u8]
	neg a0 always
	mov a0l [page:0x{V_NB}u8]
	mov r3 r1
	mov r3 r0
	modr [r0++]
	modr [r0++]
	call 0x0000${cmul} always
	mov a0l [r3++]
	mov a0h [r3++]
	mov a1 a0
	mov a0 b0
	mov [r2] a0
	mov a0l [page:0x{V_A}u8]
	mov [r4] a0
	mov a0l [page:0x{V_B}u8]
	neg a0 always
	mov a0l [page:0x{V_NB}u8]
	mov r5 r0
	modr [r0--]
	mov r5 r1
	modr [r1--]
	modr [r1--]
	modr [r1--]
	call 0x0000${cmul} always
	mov a1l [r3++]
	mov a1h [r3++]
	mov b0 a1
	mov a1h [r5--]
	mov a1l [r5--]
	mov a0h [r5--]
post_end:
	mov a0l [r5--]
	ret always

// r3 = V_Y (the low half of the first value), r5 = the high half of the last, r7 = V_M / 4 - 1.
ends:
	mov [page:0x{V_Y}u8] r3
	mov [page:0x{V_M}u8] a0
	shfi a0 a0 +0x0001
	add [page:0x{V_Y}u8] a0
	sub 0x0001 a0
	mov a0l r5
	mov [page:0x{V_M}u8] a0
	shfi a0 a0 -0x0002
	sub 0x0001 a0
	mov a0l r7
	ret always
synth_end:
