// SPDX-License-Identifier: MIT
// AAC IMDCT: 64 complex points, radix-4 decimation in frequency.
// Each component is a signed 32-bit word stored low half first. The
// packed twiddles follow the samples, sine low and cosine high.
// r0 points to the PacketVideo short exponent (2..8), or zero
// for a long FFT. The next word selects the operation:
//   0: all three stages, including the 64-point tail of a long FFT
//   1: first 16 butterflies of a long FFT, 45 packed twiddles
//   2: another 16 butterflies of a long FFT, 48 packed twiddles
//   3: weighted radix-2 butterflies in split.asm
//   4, 5, 6: run just stage 1, 2 or 3 of operation 0
// For selectors 1 and 2 each leg holds 16 consecutive complex
// samples, with the four legs packed back to back. The ARM computes
// the peak on readback. Keep the dispatcher's b1 intact.
.equ CODE 1A5E
.equ SPLIT_CODE 1D20
.equ ROUTE_FFT 1FEE
.equ SHARED D380
.equ TWIDDLE D480
.equ SCRATCH D4EC
// D4 page offsets. Intermediate differences each occupy two words.
.equ AR EC
.equ BR EE
.equ BI F0
.equ AI F2
.equ PRE F4
.equ POST F5
.equ WEIGHT F6
.equ PRODUCT F7
.equ MODE F8
.equ TOMCU DE10

segment p {CODE}
fft:
	modr [r0++]
	mov [r0--] a0
	cmp 0x0003 a0
	br 0x0000${SPLIT_CODE} eq
	push st1
	load 0x00d4u8 page
	push cfgi
	mov 0x0002 cfgi
	mov [r0++] a0
	mov [r0] a1
	mov a1l [page:0x{MODE}u8]
	cmp 0x0000 a0
	brr {long_tail} eq

	// Short FFT: shift inputs by two, outputs by exponent minus
	// two, then double after the individually truncated products.
	neg a0 always
	add 0x0002 a0
	mov a0l [page:0x{POST}u8]
	mov a0l [page:0x{WEIGHT}u8]
	mov 0xfffe a0l
	mov a0l [page:0x{PRE}u8]
	mov 0x0001 a0l
	mov a0l [page:0x{PRODUCT}u8]
	brr {first} always

long_tail:
	// Long FFT: double only the twiddled legs, before multiplying.
	// Writing the legs back before the multiply wraps them to 32 bits.
	mov a0l [page:0x{PRE}u8]
	mov a0l [page:0x{POST}u8]
	mov a0l [page:0x{PRODUCT}u8]
	mov 0x0001 a0l
	mov a0l [page:0x{WEIGHT}u8]

first:
	// A stage at a time uses the same sample and twiddle layout.
	// Reinitialize every shift on each command, including stage 3.
	mov [page:0x{MODE}u8] a0
	cmp 0x0005 a0
	br 0x0000${later} ge
	// Only the group containing index zero starts with a unit butterfly.
	mov 0x{SHARED} r0
	mov 0x{SHARED+40} r1
	mov 0x{SHARED+80} r2
	mov 0x{SHARED+C0} r3
	mov 0x{TWIDDLE} r4
	mov [page:0x{MODE}u8] a0
	cmp 0x0002 a0
	brr {all_weighted} eq
	call 0x0000${unit} always
	brr {remaining} always
all_weighted:
	call 0x0000${weighted} always
remaining:
	bkrep 0x000eu8 0x0000{first_end}
	call 0x0000${weighted} always
first_end:
	nop
	mov [page:0x{MODE}u8] a0
	cmp 0x0000 a0
	br 0x0000${finish} neq

later:
	// Neither of the remaining stages pre-shifts the inputs.
	clr a0 always
	mov a0l [page:0x{PRE}u8]
	mov a0l [page:0x{POST}u8]
	mov [page:0x{MODE}u8] a0
	cmp 0x0006 a0
	brr {third} eq

	// Four groups of sixteen, sharing the last nine twiddles.
	mov 0x0001 a0
	sub [page:0x{PRODUCT}u8] a0
	mov a0l [page:0x{WEIGHT}u8]
	mov 0x{SHARED} r0
	bkrep 0x0003u8 0x0000{second_end}
	mov 0x{TWIDDLE+5A} r4
	mov r0 a0
	add 0x0010 a0
	mov a0l r1
	add 0x0010 a0
	mov a0l r2
	add 0x0010 a0
	mov a0l r3
	call 0x0000${unit} always
	bkrep 0x0002u8 0x0000{second_inner}
	call 0x0000${weighted} always
second_inner:
	nop
second_end:
	mov r3 r0
	mov [page:0x{MODE}u8] a0
	cmp 0x0000 a0
	brr {finish} neq

third:
	// Sixteen groups of four. All twiddles are unity.
	mov 0x0000 r7
	mov 0x{SHARED} r0
	bkrep 0x000fu8 0x0000{third_end}
	mov r0 a0
	add 0x0004 a0
	mov a0l r1
	add 0x0004 a0
	mov a0l r2
	add 0x0004 a0
	mov a0l r3
	call 0x0000${butterfly} always
	mov r3 r0
	modr [r0++s]
third_end:
	modr [r0++s]
finish:
	pop cfgi
	pop st1
	mov 0x0004 a0l
	mov a0l [0x{TOMCU}]
fft_return:
	ret always

unit:
	mov [page:0x{POST}u8] r7
	call 0x0000${butterfly} always
	modr [r1++s]
	modr [r1++s]
	modr [r2++s]
	modr [r2++s]
	modr [r3++s]
	modr [r3++s]
	ret always

weighted:
	mov [page:0x{WEIGHT}u8] r7
	call 0x0000${butterfly} always
	mov [page:0x{PRODUCT}u8] sv
	mov r0 r5
	mov r1 r0
	call 0x0000${twist} always
	mov r0 r1
	mov r2 r0
	call 0x0000${twist} always
	mov r0 r2
	mov r3 r0
	call 0x0000${twist} always
	mov r0 r3
	mov r5 r0
	ret always

// One butterfly: r0..r3 address A, B, C, D in input order.
// On return r0 has advanced one complex sample and r1..r3
// still point to B, C, D for the twiddle products. r4 is preserved.
// r7 holds the signed output shift for legs B, C and D.
// ADDH sign-extends the high half. A four-term sum is bounded
// by 2^33, or 2^34 after doubling, inside the 36-bit accumulator.
butterfly:
	mov [page:0x{PRE}u8] sv
	mov [r0++] a0l
	addh [r0] a0
	shfc a0 a0 always
	mov [r2++] a1l
	addh [r2] a1
	shfc a1 a1 always
	sub a1 a0
	shfi a1 a1 +0x0001
	add a0 a1
	mov a1 b0
	mov a0l [page:0x{AR}u8]
	mov a0h [page:0x{AR+1}u8]

	// b0 = Ar+Cr. Save Br-Dr next to Ar-Cr.
	mov [r1++] a0l
	addh [r1++] a0
	shfc a0 a0 always
	mov [r3++] a1l
	addh [r3++] a1
	shfc a1 a1 always
	sub a1 a0
	shfi a1 a1 +0x0001
	add a0 a1
	mov a0l [page:0x{BR}u8]
	mov a0h [page:0x{BR+1}u8]
	mov b0 a0
	sub a1 a0
	shfi a1 a1 +0x0001
	add a0 a1
	mov [page:0x{POST}u8] sv
	shfc a1 a1 always
	mov r7 sv
	shfc a0 a0 always
	mov a1h [r0--]
	mov a1l [r0++s]
	mov a0h [r2--]
	mov a0l [r2++s]

	// Repeat for the imaginary components. Save Ai-Ci.
	mov [page:0x{PRE}u8] sv
	mov [r0++] a0l
	addh [r0] a0
	shfc a0 a0 always
	mov [r2++] a1l
	addh [r2] a1
	shfc a1 a1 always
	sub a1 a0
	shfi a1 a1 +0x0001
	add a0 a1
	mov a1 b0
	mov a0l [page:0x{AI}u8]
	mov a0h [page:0x{AI+1}u8]
	mov [r1++] a0l
	addh [r1] a0
	shfc a0 a0 always
	mov [r3++] a1l
	addh [r3] a1
	shfc a1 a1 always
	sub a1 a0
	shfi a1 a1 +0x0001
	add a0 a1
	mov a0l [page:0x{BI}u8]
	mov a0h [page:0x{BI+1}u8]
	mov b0 a0
	sub a1 a0
	shfi a1 a1 +0x0001
	add a0 a1
	mov [page:0x{POST}u8] sv
	shfc a1 a1 always
	mov r7 sv
	shfc a0 a0 always
	mov a1h [r0--]
	mov a1l [r0++s]
	mov a0h [r2--]
	mov a0l [r2--]
	modr [r2--]

	// Bi = Ai-Ci-(Br-Dr), Di = Ai-Ci+(Br-Dr).
	mov [page:0x{BR+1}u8] a0h
	or [page:0x{BR}u8] a0
	mov [page:0x{AI+1}u8] a1h
	or [page:0x{AI}u8] a1
	sub a0 a1
	shfi a0 a0 +0x0001
	add a1 a0
	shfc a0 a0 always
	shfc a1 a1 always
	mov a1h [r1--]
	mov a1l [r1--]
	mov a0h [r3--]
	mov a0l [r3--]

	// Br = Ar-Cr+(Bi-Di), Dr = Ar-Cr-(Bi-Di).
	mov [page:0x{AR+1}u8] a0h
	or [page:0x{AR}u8] a0
	mov [page:0x{BI+1}u8] a1h
	or [page:0x{BI}u8] a1
	sub a1 a0
	shfi a1 a1 +0x0001
	add a0 a1
	shfc a0 a0 always
	shfc a1 a1 always
	mov a1h [r1--]
	mov a1l [r1]
	mov a0h [r3--]
	mov a0l [r3]
	ret always

// (x + iy) * (c - is). Truncate each 32-by-16 product before
// adding and applying the short transform's final doubling.
// r0 and r4 advance by a sample and a twiddle. Load coefficients
// through y0 because shared D480 is outside the dual-read YRAM port.
twist:
	// Negation wraps in 32 bits for INT_MIN. Only that input
	// extends beyond 32 bits on negation in the 36-bit accumulator.
	mov [r0++] a0l
	addh [r0--] a0
	neg a0 always
	brr {minimum} e
	mov [r4++] y0
	mpysu y0 [r0++] a0
	clr a0 always
	mac y0 [r0++] a0
	neg a0 always
	shfi a0 a0 -0x0010
	sub p* a0
product_y:
	// MAA adds the signed upper half of the low product while
	// starting the high product. The negated term above must shift later.
	mov [r4--] y0
	mpysu y0 [r0++] a1
	clr a1 always
	maa y0 [r0--] a1
	add p* a1
	add a1 a0
	shfc a0 b0 always

	mov [r4++] y0
	mpysu y0 [r0++] a0
	clr a0 always
	maa y0 [r0--] a0
	add p* a0
	modr [r0--]
	modr [r0--]
	mov [r4++] y0
	mpysu y0 [r0++] a1
	clr a1 always
	maa y0 [r0--] a1
	add p* a1
	add a1 a0
	shfc a0 a0 always
	mov b0 a1
	mov a0l [r0++]
	mov a0h [r0++]
	mov a1l [r0++]
	mov a1h [r0++]
	ret always
minimum:
	mov [r4++] a0
	shfi a0 a0 +0x000f
	neg a0 always
	modr [r0++s]
	brr {product_y} always
fft_end:
segment p {ROUTE_FFT}
	br 0x0000${fft} always
