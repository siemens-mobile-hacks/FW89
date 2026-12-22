// SPDX-License-Identifier: MIT
// Resident part of FW89's MP3 synthesis. The stock idle loop calls `worker` (hook.asm) each time
// it wakes, with interrupts enabled. A job waits when PENDING holds MAGIC; the worker runs it,
// counts it in DONE and raises INT_TOMCU2. Interrupt handlers save what they use and don't
// save r6 (doc/hw/dsp-boot.md), so this code never touches r6. The job program at SYNTH saves
// cfgi, cfgj and sv, which the idle loop keeps.
//
// Direct output (doc/mp3-dsp.md): after a job the worker appends COUNT words of its PCM, from
// FROM on, to a FIFO; PENDING = SILENCE appends COUNT zeros without a job, PENDING = APPEND COUNT
// words of the last job's PCM (an AAC frame's second half, doc/aac-dsp.md). When REQ differs from
// ACK, the worker answers the stock player's block request: TAKE words from the FIFO into its
// buffer at gain (stereo, or mono written to both channels), zeros after them, then ACK = REQ and
// INT_TOMCU3.
.include "layout.inc"

segment p {WORKER}
worker:
	mov [0x{REQ}] a0
	mov [0x{ACK}] a1
	cmp a1 a0
	brr {no_request} eq
	call 0x0000${answer} always
no_request:
	mov [0x{PENDING}] a0
	cmp 0x{MAGIC} a0
	brr {run} eq
	cmp 0x{SILENCE} a0
	brr {silence} eq
	cmp 0x{APPEND} a0
	brr {append} eq
	ret always
run:
	call 0x0000${SYNTH} always
	br 0x0000${append} always
silence:
	clr a0 always
	mov a0l [0x{FROM}]
	mov [0x{COUNT}] a1
	cmp 0x0000 a1
	brr {append} eq
	sub 0x0001 a1
	mov a1l r7
	mov 0x{JOB} r0
	rep r7
	mov a0l [r0++]
append:
	mov [0x{FROM}] a0
	add 0x{JOB} a0
	mov a0l r1
	mov [0x{COUNT}] a0
	mov a0l [0x{LEFT}]
append_more:
	mov [0x{LEFT}] a0
	cmp 0x0000 a0
	brr {append_end} eq
	mov [0x{WR}] a0
	call 0x0000${seg} always
	mov a0l r0
	mov [0x{LEFT}] a0
	cmp a1 a0
	brr {append_fit} le
	mov a1 a0
append_fit:
	mov a0l [0x{CHUNK}]
	sub 0x0001 a0
	mov a0l r7
	bkrep r7 0x0000${append_word}
	mov [r1++] a0
append_word:
	mov a0l [r0++]
	mov [0x{CHUNK}] a1
	mov [0x{LEFT}] a0
	sub a1 a0
	mov a0l [0x{LEFT}]
	mov [0x{WR}] a0
	call 0x0000${advance} always
	mov a0l [0x{WR}]
	br 0x0000${append_more} always
append_end:
	clr a0 always
	mov a0l [0x{PENDING}]
	mov [0x{DONE}] a0
	add 0x0001 a0
	mov a0l [0x{DONE}]
	mov 0x0004 a0l
	mov a0l [0x{TOMCU}]
	ret always

// a0 = a logical FIFO position: a0 = its address, a1 = words to the end of its range.
seg:
	cmp 0x{FIFO_A_WORDS} a0
	brr {seg_b} ge
	mov 0x{FIFO_A_WORDS} a1
	sub a0 a1
	add 0x{FIFO_A} a0
	ret always
seg_b:
	mov 0x{FIFO_WORDS} a1
	sub a0 a1
	add 0x{FIFO_B_BIAS} a0
	ret always

// a0 = position + a1 (CHUNK), wrapped.
advance:
	add a1 a0
	cmp 0x{FIFO_WORDS} a0
	brr {advance_end} lt
	sub 0x{FIFO_WORDS} a0
advance_end:
	ret always

// The block request: the gain moves from CUR towards GAIN by STEP each frame (a 512th of the
// difference, rounded towards zero; at once when closer than 512), so a block never passes the
// target. Then TAKE words, then zeros.
answer:
	mov [0x{REQ}] a0
	mov a0l [0x{V_REQ}]
	mov [0x{GAIN}] a0
	mov [0x{CUR}] a1
	sub a1 a0
	cmp 0x0000 a0
	brr {ramp_down} lt
	shfi a0 a0 -0x0009
	brr {ramp_check} always
ramp_down:
	neg a0 always
	shfi a0 a0 -0x0009
	neg a0 always
ramp_check:
	mov a0l [0x{STEP}]
	cmp 0x0000 a0
	brr {ramp} neq
	mov [0x{GAIN}] a0
	mov a0l [0x{CUR}]
ramp:
	mov 0x{PCMBUF} r1
	mov 0x{CUR} r2
	mov 0x{STEP} r3
	mov [0x{TAKE}] a0
	mov a0l [0x{LEFT}]
take_more:
	mov [0x{LEFT}] a0
	cmp 0x0000 a0
	br 0x0000${take_end} eq
	mov [0x{RD}] a0
	call 0x0000${seg} always
	mov a0l r0
	mov [0x{LEFT}] a0
	cmp a1 a0
	brr {take_fit} le
	mov a1 a0
take_fit:
	mov a0l [0x{CHUNK}]
	mov [0x{NCH}] a1
	cmp 0x0002 a1
	brr {take_mono} neq
	shfi a0 a0 -0x0001
	sub 0x0001 a0
	mov a0l r7
	bkrep r7 0x0000${take_stereo}
	mov [r0++] y0
	mpysu y0 [r2] a0
	clr a0 always
	add p* a0
	shfi a0 a0 -0x000e
	mov a0l [r1++]
	mov [r0++] y0
	mpysu y0 [r2] a0
	clr a0 always
	add p* a0
	shfi a0 a0 -0x000e
	mov a0l [r1++]
	mov [r2] a1
	add [r3] a1
take_stereo:
	mov a1l [r2]
	br 0x0000${take_next} always
take_mono:
	sub 0x0001 a0
	mov a0l r7
	bkrep r7 0x0000${take_word}
	mov [r0++] y0
	mpysu y0 [r2] a0
	clr a0 always
	add p* a0
	shfi a0 a0 -0x000e
	mov a0l [r1++]
	mov a0l [r1++]
	mov [r2] a1
	add [r3] a1
take_word:
	mov a1l [r2]
take_next:
	mov [0x{CHUNK}] a1
	mov [0x{LEFT}] a0
	sub a1 a0
	mov a0l [0x{LEFT}]
	mov [0x{RD}] a0
	call 0x0000${advance} always
	mov a0l [0x{RD}]
	br 0x0000${take_more} always
take_end:
	mov [0x{TAKE}] a1
	mov [0x{NCH}] a0
	cmp 0x0002 a0
	brr {take_words} eq
	shfi a1 a1 +0x0001
take_words:
	mov 0x{BLOCK} a0
	sub a1 a0
	cmp 0x0000 a0
	brr {padded} eq
	sub 0x0001 a0
	mov a0l r7
	clr a0 always
	rep r7
	mov a0l [r1++]
padded:
	mov [0x{EQ_COUNT}] a0
	cmp 0x0000 a0
	brr {bypass} eq
	call 0x0000${EQ_CODE} always
bypass:
	mov [0x{V_REQ}] a0
	mov a0l [0x{ACK}]
	mov 0x0008 a0l
	mov a0l [0x{TOMCU}]
	ret always
worker_end:
