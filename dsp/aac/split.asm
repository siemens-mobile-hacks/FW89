// SPDX-License-Identifier: MIT
// Long AAC IMDCT radix-2 split. r0 points to [exp, 3, branch, count].
// Shared memory holds up to 40 pairs (Ar, Ai, Br, Bi), low half first.
// The caller supplies one packed W_512 per pair and handles unity on ARM.
.equ CODE 1D20
.equ SHARED D380
.equ TWIDDLE D4C0
.equ TOMCU DE10

segment p {CODE}
split:
	// Disable saturation when reading the low 32 bits of a sum.
	push st0
	set 0x0001 st0
	mov [r0++] a0
	neg a0 always
	add 0x0004 a0
	mov a0l sv
	modr [r0++]
	mov [r0++] r7
	mov [r0] a0
	sub 0x0001 a0
	// From the final Bi high word, step to the next Br low word.
	push cfgi
	mov 0x0005 cfgi
	mov 0x{SHARED} r0
	mov r0 r2
	mov 0x{TWIDDLE} r4
	mov 0x{SHARED+4} r3
	bkrep a0l 0x0000${pair_end}
pair:
	mov r3 r1

	// Write (A+B)>>exp to A and (A-B)>>(exp-4) to B.
	// Rebuild 32-bit results before shifting to discard extension bits.
	mov [r0++] y0
	mov [r0++] a0h
	or y0 a0
	mov [r1++] y0
	mov [r1++] a1h
	or y0 a1
	sub a1 a0
	shfi a1 a1 +0x0001
	add a0 a1
	mov a0l y0
	mov a0h a0h
	or y0 a0
	shfc a0 a0 always
	mov a1l y0
	mov a1h a1h
	or y0 a1
	shfc a1 a1 always
	shfi a1 a1 -0x0004
	mov a1l [r2++]
	mov a1h [r2++]
	mov a0l [r3++]
	mov a0h [r3++]
	neg a0 always
	mov a0 b0
	mov [r0++] y0
	mov [r0++] a0h
	or y0 a0
	mov [r1++] y0
	mov [r1++] a1h
	or y0 a1
	sub a1 a0
	shfi a1 a1 +0x0001
	add a0 a1
	mov a0l y0
	mov a0h a0h
	or y0 a0
	shfc a0 a0 always
	mov a1l y0
	mov a1h a1h
	or y0 a1
	shfc a1 a1 always
	shfi a1 a1 -0x0004
	mov a1l [r2++]
	mov a1h [r2++]
	mov a0l [r3++]
	mov a0h [r3++s]

	// R = Dr*cos + Di*sin. Truncate each product before addition.
	// Both tables are in shared RAM. Load coefficients through y0.
	modr [r4++]
	mov [r4--] y0
	clr a0 always
	mpyi y0 +0x0000
	macsu y0 [r0++] a0
	mac y0 [r0++] a0
	shfi a0 a0 -0x0010
	add p* a0
	mov [r4] y0
	clr a1 always
	mpyi y0 +0x0000
	macsu y0 [r0++] a1
	mac y0 [r0++] a1
	shfi a1 a1 -0x0010
	add p* a1
	add a1 a0

	// I = (-Dr)*sin + Di*cos. Wrap -Dr to 32 bits before storing.
	mov b0 a1
	mov a0 b0
	mov r2 r1
	mov a1l [r1++]
	mov a1h [r1++]
	mov r2 r1
	mov [r4++] y0
	clr a0 always
	mpyi y0 +0x0000
	macsu y0 [r1++] a0
	mac y0 [r1++] a0
	shfi a0 a0 -0x0010
	add p* a0
	mov [r4++] y0
	clr a1 always
	mpyi y0 +0x0000
	macsu y0 [r1++] a1
	mac y0 [r1++] a1
	shfi a1 a1 -0x0010
	add p* a1
	add a1 a0

	// j=1..127 uses (R,I). j=129..255 uses (I,-R).
	mov r7 a1
	cmp 0x0000 a1
	brr {straight} eq
	mov b0 a1
	neg a1 always
	brr {store} always
straight:
	mov a0 a1
	mov b0 a0
store:
	mov a0l y0
	mov a0h a0h
	or y0 a0
	shfi a0 a0 -0x0003
	mov a1l y0
	mov a1h a1h
	or y0 a1
	shfi a1 a1 -0x0003
	mov a0l [r2++]
	mov a0h [r2++]
	mov a1l [r2++]
pair_end:
	mov a1h [r2++]
	pop cfgi
	pop st0
	mov 0x0004 a0l
	mov a0l [0x{TOMCU}]
split_return:
	ret always
split_end:
