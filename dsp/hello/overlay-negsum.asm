// SPDX-License-Identifier: MIT
// Command 54, overlay variant B: negated sum of the values (FW89 spike S0.3).
//   parameters: n (0..26), then n 16-bit values
//   reply:      pipe[1] = low word of -(sum), pipe[2] = 0x00B2 (variant B); ack -54
// Loaded at run time with WRITE_PROG over variant A. The route of ID 54 stays as A loaded it.
.include "layout.inc"

segment p {FW89_OVERLAY}
hello_negsum:
	mov r0 r1
	mov [r0++] a0
	clr a1 always
	cmp 0x0000u8 a0
	brr {hello_negsum_store} le
	cmp 0x{HELLO_MAX_WORDS}u8 a0
	brr {hello_negsum_reject} gt
	dec a0 always
	rep a0l
	subl [r0++] a1
hello_negsum_store:
	mov a1l [r1++]
	mov 0x00b2 a0l
	mov a0l [r1]
	ret always
hello_negsum_reject:
	clr b1 always
	ret always
