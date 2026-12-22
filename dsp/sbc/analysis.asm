// SPDX-License-Identifier: MIT
// TeakLite SBC, eight subbands, 16 blocks per channel.
// 72 history words followed by 128 new samples, oldest first.
// The host test supplies tap offsets, 16 sets of five taps and the cosine matrix.
.equ CODE 1E64
.equ ROUTE_FIR 1FEC
.equ SHARED D380
.equ OFFSET F400
.equ WINDOW F410
.equ MATRIX F460
.equ HISTORY F4A0
.equ INPUT D458
.equ Y D558
.equ TOMCU DE10
segment p {CODE}
analysis:
	// Pick one channel directly from 64 interleaved stereo sample pairs.
	mov [r0++] r1
	mov [r0++] r4
	bkrep 0x003fu8 0x0000${split_end}
	mov [r1++] a0l
	modr [r1++]
split_end:
	mov a0l [r4++]
	// First half restores the preceding tail. Second half saves the
	// new tail before the in-place transform reaches its last block.
	mov [r0++] r1
	mov [r0++] r4
	bkrep 0x0047u8 0x0000${copy_end}
	mov [r1++] a0l
copy_end:
	mov a0l [r4++]
	push cfgi
	mov [r0] r0
	mov r0 r3
	mov 0x0070 cfgi
	bkrep 0x0007u8 0x0000${block_end}
	mov 0x{OFFSET} r5
	mov 0x{WINDOW} r4
	mov 0x{Y} r2
	bkrep 0x0007u8 0x0000${window_end}
	mov 0x4000 a0
	mpyi y0 +0x0000
	mov r0 a1
	add [r5++] a1
	mov a1l r1
	rep 0x0004u8
	mac [r4++] [r1++s] a0
	mov r0 a1
	add [r5++] a1
	mov a1l r1
	rep 0x0004u8
	mac [r4++] [r1++s] a0
	add p* a0
	shfi a0 a0 -0x000f
window_end:
	mov a0l [r2++]
	// r4 now points at the 8x8 Q13 matrix.
	bkrep 0x0007u8 0x0000${band_end}
	mov 0x{Y} r1
	mov 0x1000 a0
	mpyi y0 +0x0000
	rep 0x0007u8
	mac [r4++] [r1++] a0
	add p* a0
	shfi a0 a0 -0x000d
	cmp 0x7fff a0
	brr {not_high} le
	mov 0x7fff a0
not_high:
	cmp 0x8000 a0
	brr {not_low} ge
	mov 0x8000 a0
not_low:
band_end:
	mov a0l [r3++]
	mov r0 a0
	add 0x0008 a0
block_end:
	mov a0l r0
	pop cfgi
	mov 0x0004 a0l
	mov a0l [0x{TOMCU}]
	ret always
analysis_end:
segment p {ROUTE_FIR}
	br 0x0000${analysis} always
