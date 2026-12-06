// SPDX-License-Identifier: MIT
// Command 53 HELLO_SUM (FW89 spike S0.3).
//   parameters: n (0..26), then n 16-bit values
//   reply:      pipe[1] = low word, pipe[2] = high word of the unsigned sum; ack -53
//               n > 26 is rejected (ack 0)
// Called by the mask ROM's pipe dispatcher with r0 pointing at pipe[1] and b1 = -53, the ack it
// writes back after the return (doc/hw/dsp-memory-map.md, "Command handlers").
.include "layout.inc"

segment p {FW89_CODE}
hello_sum:
	mov r0 r1
	mov [r0++] a0
	clr a1 always
	cmp 0x0000u8 a0
	brr {hello_sum_store} le
	cmp 0x{HELLO_MAX_WORDS}u8 a0
	brr {hello_sum_reject} gt
	dec a0 always
	rep a0l
	addl [r0++] a1
hello_sum_store:
	mov a1l [r1++]
	mov a1h [r1]
	ret always
hello_sum_reject:
	clr b1 always
	ret always

segment p {ROUTE_HELLO_SUM}
	br 0x0000${hello_sum} always
