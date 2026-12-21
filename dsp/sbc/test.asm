// SPDX-License-Identifier: MIT
// Stand in for two consecutive DSP_CMD_FIR invocations.
segment p 0000
	mov 0x0400 sp
	mov 0xd380 a0l
	mov a0l [0xd520]
	mov 0xd520 r0
	call 0x00001fec always
	mov 0xd3c0 a0l
	mov a0l [0xd520]
	mov 0xd520 r0
	call 0x00001fec always
	mov 0x0001 a0l
	mov a0l [0xd521]
idle:
	brr {idle} always
