// SPDX-License-Identifier: MIT
// MP3 synthesis window, command 55. Two 32-sample slots per call.
// For each slot, parameters point at its first two DCT rows (one even,
// one odd) and at the PCM output. Save the next triple's pointer in r7.
.equ CODE 1EB1
.equ ROUTE_MP3 1FE8
.equ BLOCKS 0A00
.equ TAPS 1300
.equ COEFF F600
.equ OUT D380
.equ TOMCU DE10

segment p {CODE}
mp3_window:
	push cfgi
	// The low-half access advances one word. After the high-half
	// multiply advance 63 more to the same column in the next row.
	mov 0x003f cfgi
	mov r0 r7
	bkrep 0x0001u8 0x0000{slot_end}
	mov r7 r0
	mov [r0++] r5
	mov [r0++] b0l
	mov [r0++] r3
	mov r0 r7
	mov 0x{TAPS} r0
	mov 0x{COEFF} r4
phase:
	mov [r0++] a0
	add r5 a0
	mov a0l r1
	mov b0 a0
	add [r0++] a0
	mov a0l r2
	mov 0x0020 a1
	// r1 and r2 alternate between columns in XRAM. r4 streams
	// coefficient pairs in YRAM. Each coefficient uses *signed*
	// low and high halves. The DCT value uses an unsigned low half.
	// MAA adds the high half of the low product before the cross
	// terms. The final shift and high product yield floor(x*c/2^32).
	bkrep 0x0007u8 0x0000{tap_end}
	mpysu [r4] [r1++] a0
	clr a0 always
	maa [r4++] [r1--] a0
	macsu [r4] [r1++] a0
	mac [r4++] [r1++s] a0
	shfi a0 a0 -0x0010
	add p* a0
	add a0 a1
	mpysu [r4] [r2++] a0
	clr a0 always
	maa [r4++] [r2--] a0
	macsu [r4] [r2++] a0
	mac [r4++] [r2++s] a0
	shfi a0 a0 -0x0010
	add p* a0
tap_end:
	add a0 a1
	shfi a1 a0 -0x0006
	cmp 0x7fff a0
	brr {upper_ok} le
	mov 0x7fff a0
upper_ok:
	cmp 0x8000 a0
	brr {lower_ok} ge
	mov 0x8000 a0
lower_ok:
	mov a0l [r3++]
	mov r4 a0
	cmp 0x{COEFF+400} a0
	brr {phase} neq
slot_end:
	nop
	pop cfgi
	mov 0x0004 a0l
	mov a0l [0x{TOMCU}]
	ret always
mp3_end:
segment p {ROUTE_MP3}
	br 0x0000${mp3_window} always
