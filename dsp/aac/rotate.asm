// SPDX-License-Identifier: MIT
// AAC IMDCT pre-rotation. Shared input is count pairs of 32-bit x, y,
// followed by count packed Q15 twiddles (sine low, cosine high).
// Overwrite a pair only after both products that read it are complete.
.equ CODE 1E50
.equ ROUTE_AAC 1FEA
.equ SHARED D380
.equ TOMCU DE10

segment p {CODE}
aac_rotate:
	mov [r0++] r5
	mov [r0] r4
	mov 0x{SHARED} r1
	mov r1 r2
	mov r1 r3
rotate:
	// floor((-x * s) / 65536). Negate before shifting to keep
	// the same low-half truncation as PacketVideo's SMULW.
	mov [r4++] y0
	clr a0 always
	mpyi y0 +0x0000
	macsu y0 [r1++] a0
	mac y0 [r1++] a0
	neg a0 always
	shfi a0 a0 -0x0010
	sub p* a0

	// Add floor(y * c / 65536).
	mov [r4--] y0
	clr a1 always
	mpyi y0 +0x0000
	macsu y0 [r1++] a1
	mac y0 [r1++] a1
	shfi a1 a1 -0x0010
	add p* a1
	add a1 a0
	mov a0 b0

	// Second component: -(floor(x * c / 65536) + floor(y * s / 65536)).
	clr a0 always
	mpyi y0 +0x0000
	macsu y0 [r2++] a0
	mac y0 [r2++] a0
	shfi a0 a0 -0x0010
	add p* a0
	mov [r4++] y0
	modr [r4++]
	clr a1 always
	mpyi y0 +0x0000
	macsu y0 [r2++] a1
	mac y0 [r2++] a1
	shfi a1 a1 -0x0010
	add p* a1
	add a1 a0
	neg a0 always
	mov b0 a1
	mov a1l [r3++]
	mov a1h [r3++]
	mov a0l [r3++]
	mov a0h [r3++]
	mov r5 a0
	sub 0x0001 a0
	mov a0l r5
	brr {rotate} neq
	mov 0x0004 a0l
	mov a0l [0x{TOMCU}]
	ret always
aac_end:
segment p {ROUTE_AAC}
	br 0x0000${aac_rotate} always
