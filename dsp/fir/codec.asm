// SPDX-License-Identifier: MIT
// Command 57. Nonzero tap count selects recursive AMR pitch prediction.
// Parameters: taps, history end, output count - 1, history start.
.equ CODE 1E64
.equ SHARED D380
.equ COEFF F560
segment p {CODE}
codec:
	mov [r0++] a0
	cmp 0x0000 a0
	brr {correlate} eq
	sub 0x0001 a0
	mov a0l r7
	mov 0x{SHARED} r1
	mov 0x{COEFF} r4
	bkrep r7 0x0000${copy}
	mov [r1++] a0l
copy:
	mov a0l [r4++]
	mov [r0++] r2
	mov [r0++] r3
	mov [r0] r0
	mov r7 a0
	cmp 0x0013 a0
	brr {wide} neq
	mov r3 r7
	bkrep r7 0x0000${nb}
	mov r0 r1
	modr [r0++]
	mov 0x{COEFF} r4
	mov 0x4000 a0
	mpyi y0 +0x0000
	rep 0x0013u8
	mac [r4++] [r1++] a0
	add p* a0
	shfi a0 a0 -0x000f
nb:
	mov a0l [r2++]
	brr {reply} always
wide:
	mov r3 r7
	bkrep r7 0x0000${wb}
	mov r0 r1
	modr [r0++]
	mov 0x{COEFF} r4
	mov 0x2000 a0
	mpyi y0 +0x0000
	rep 0x001fu8
	mac [r4++] [r1++] a0
	add p* a0
	shfi a0 a0 -0x000e
wb:
	mov a0l [r2++]
	brr {reply} always
// VisualOn TNS: one lag per command. Shift each signed product before adding.
correlate:
	mov [r0++] r1
	mov [r0++] r7
	mov [r0] r2
	mov 0x{SHARED} r0
	clr a0 always
	bkrep r7 0x0000${term}
	mov [r0++] y0
	mpy y0 [r1++] a1
	clr a1 always
	add p* a1
	shfi a1 a1 -0x0009
term:
	add a1 a0
	mov a0l [r2++]
	mov a0h [r2]
reply:
	mov 0x0004 a0l
	mov a0l [0xde10]
	ret always
codec_end:
segment p 1FEC
	br 0x0000${codec} always
