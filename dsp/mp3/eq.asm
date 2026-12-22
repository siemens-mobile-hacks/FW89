// SPDX-License-Identifier: MIT
// Direct form I. Each pass filters one channel of the 320 stereo pairs
// at PCMBUF. Five signed Q13 taps and one saved quantization residue.
// r6 and the idle loop's configuration registers are never touched.
.include "layout.inc"
segment p {EQ_CODE}
eq_filter:
	sub 0x0001 a0
	mov a0l r7
	mov 0x{EQ_STATE} r3
	mov 0x{EQ_COEFF} r4
	bkrep r7 0x0000${stage_done}
	mov [r4++] r1
	mov r4 r5
	mov [r3] a1
	mov 0x013f a0
	mov a0l r7
	bkrep r7 0x0000${pair_done}
	mov r3 r0
	mov [r1] y0
	mov y0 [r0]
	mov r5 r4
	mpyi y0 +0x0000
	mov a1 a0
	rep 0x0004u8
	mac [r4++] [r0++] a0
	add p* a0
	shfi a0 a0 +0x0003
	lim a0 a0
	clr a1 always
	mov a0l a1l
	shfi a1 a1 -0x0003
	mov a0h [r1++]
	modr [r1++]
	modr [r0--]
	mov r0 r2
	modr [r0--]
	mov [r0--] y0
	mov y0 [r2--]
	mov a0h [r2--]
	modr [r0--]
	mov [r0--] y0
	mov y0 [r2--]
	mov [r0] y0
pair_done:
	mov y0 [r2]
	mov a1l [r3++]
	modr [r3++]
	modr [r3++]
	modr [r3++]
stage_done:
	modr [r3++]
	ret always
eq_end:
