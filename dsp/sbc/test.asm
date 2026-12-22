// SPDX-License-Identifier: MIT
// The harness sets up the four command parameter lists at D:0340.
segment p 0000
	mov 0x0001 st0
	mov 0x0400 sp
idle:
	mov [0x0354] a0
	cmp 0x0000 a0
	brr {idle} eq
	cmp 0x0002 a0
	brr {synthesize} eq
	cmp 0x0003 a0
	brr {save} eq
	mov 0x0340 r0
	call 0x00001fec always
	mov 0x0345 r0
	call 0x00001fec always
	mov 0x034a r0
	call 0x00001fec always
	mov 0x034f r0
	call 0x00001fec always
	br 0x0000${done} always
synthesize:
	call 0x00001eb1 always
	br 0x0000${done} always
save:
	// Last 64 stereo pairs of an MP3 job to the unused speaker FIFO.
	mov 0x6c20 r1
	mov 0x7140 r4
	bkrep 0x007fu8 0x0000${copied}
	mov [r1++] a0l
copied:
	mov a0l [r4++]
done:
	mov 0x0000 a0l
	mov a0l [0x0354]
	brr {idle} always
