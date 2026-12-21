// SPDX-License-Identifier: MIT
// The harness sets up the four command parameter lists at D:0340.
segment p 0000
	mov 0x0400 sp
	mov 0x0340 r0
	call 0x00001fec always
	mov 0x0345 r0
	call 0x00001fec always
	mov 0x034a r0
	call 0x00001fec always
	mov 0x034f r0
	call 0x00001fec always
	mov 0x0001 a0l
	mov a0l [0x0354]
idle:
	brr {idle} always
