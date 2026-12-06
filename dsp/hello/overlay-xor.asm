// SPDX-License-Identifier: MIT
// Command 54, overlay variant A: XOR of the values (FW89 spike S0.3).
//   parameters: n (0..26), then n 16-bit values
//   reply:      pipe[1] = XOR of the values, pipe[2] = 0x00A1 (variant A); ack -54
// Loaded at run time with WRITE_PROG, together with its route.
.include "layout.inc"

segment p {FW89_OVERLAY}
hello_xor:
	mov r0 r1
	mov [r0++] a0
	clr a1 always
	cmp 0x0000u8 a0
	brr {hello_xor_store} le
	cmp 0x{HELLO_MAX_WORDS}u8 a0
	brr {hello_xor_reject} gt
	dec a0 always
	rep a0l
	xor [r0++] a1
hello_xor_store:
	mov a1l [r1++]
	mov 0x00a1 a0l
	mov a0l [r1]
	ret always
hello_xor_reject:
	clr b1 always
	ret always

segment p {ROUTE_HELLO_OVERLAY}
	br 0x0000${hello_xor} always
