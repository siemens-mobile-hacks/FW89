// SPDX-License-Identifier: MIT
// MP3 synthesis window, command 55. The first parameter points to the DCT
// block, followed by 15 older blocks. Produce two successive 32-sample slots
// for this channel. DCT blocks are in reverse chronological order.
.equ CODE 1E21
.equ ROUTE_MP3 1FE8
.equ BLOCKS 0A00
.equ TAPS 1300
.equ OUT D380
.equ TOMCU DE10

segment p {CODE}
mp3_window:
	mov [r0] r5
	mov 0x{OUT} r3
	mov 0x0002 r2
block:
	mov 0x{TAPS} r4
// A Q30 coefficient and DCT value are both signed 32-bit. MAASU adds
// the upper half of low*low, then MACs add the two cross products.
// The final shift and high*high give the high 32 bits of their product.
phase:
	mov 0x0020 a1
	bkrep 0x000fu8 0x0000{tap_end}
	mov [r4++] a0
	and 0x03fe a0
	add r5 a0
	mov a0l r1
	mov [r4] y0
	clr a0 always
	mpyi y0 +0x0000
	macuu y0 [r1++] a0
	mov [r1--] y0
	maasu y0 [r4++] a0
	mov [r4++] y0
	macsu y0 [r1++] a0
	mac y0 [r1] a0
	shfi a0 a0 -0x0010
	add p* a0
tap_end:
	add a0 a1
	shfi a1 a0 -0x0006
	cmp 0x7fff a0
	brr {upper_ok} le
	mov 0x7fff a0
upper_ok:
	cmp 0x8000 a0
	brr {lower_ok} ge
	mov 0x8000 a0
lower_ok:
	mov a0l [r3++]
	mov r4 a0
	cmp 0x{TAPS+600} a0
	brr {phase} neq
	mov r5 a0
	sub 0x0040 a0
	mov a0l r5
	mov r2 a0
	sub 0x0001 a0
	mov a0l r2
	brr {block} neq
	mov 0x0004 a0l
	mov a0l [0x{TOMCU}]
	ret always
mp3_end:
segment p {ROUTE_MP3}
	br 0x0000${mp3_window} always
