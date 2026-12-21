// SPDX-License-Identifier: MIT
// Stand in for two consecutive DSP_CMD_FIR invocations.
segment p 0000
	mov 0x0400 sp
	// Use the saved tail at F4A0. Source samples start at D3C8.
	mov 0xf4a0 a0l
	mov a0l [0xd51c]
	mov 0xd380 a0l
	mov a0l [0xd51d]
	mov a0l [0xd51e]
	mov 0xd51c r0
	call 0x00001fec always
	mov 0xd400 a0l
	mov a0l [0xd51c]
	mov 0xf4a0 a0l
	mov a0l [0xd51d]
	mov 0xd3c0 a0l
	mov a0l [0xd51e]
	mov 0xd51c r0
	call 0x00001fec always
	mov 0x0001 a0l
	mov a0l [0xd521]
idle:
	brr {idle} always
