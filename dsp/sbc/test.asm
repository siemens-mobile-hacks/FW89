// SPDX-License-Identifier: MIT
// The harness sets up the four command parameter lists at D:0340.
segment p 0000
	mov 0x0001 st0
	mov 0x0400 sp
idle:
	mov [0x0354] a0
	cmp 0x0000 a0
	brr {idle} eq
	cmp 0x0005 a0
	brr {single} eq
	cmp 0x0002 a0
	brr {synthesize} eq
	cmp 0x0004 a0
	brr {block} eq
	mov 0x0340 r0
	call 0x00001fec always
	mov 0x0345 r0
	call 0x00001fec always
	mov 0x034a r0
	call 0x00001fec always
	mov 0x034f r0
	call 0x00001fec always
	br 0x0000${done} always
single:
	mov 0x0340 r0
	call 0x00001fec always
	br 0x0000${done} always
synthesize:
	call 0x00001eb1 always
	br 0x0000${done} always
block:
	// The parameter sets to run.
	mov [0x0355] a0
	call 0x00001e64 always
done:
	mov 0x0000 a0l
	mov a0l [0x0354]
	brr {idle} always
