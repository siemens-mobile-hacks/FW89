// SPDX-License-Identifier: MIT
// Command 59, MP3 synthesis and DCT32.
// Parameters: source, output and history addresses for each row. A zero source ends the list.
.equ DCT 1A5E
.equ ROUTE_DCT 1FF0
.equ WORK 1240
.equ MERGE 1280
.equ INPUT 12C0
.equ SCALE F580
.equ TOMCU DE10

segment p {DCT}
dct:
	push st1
	load 0x0012u8 page
	mov r0 r7
next_row:
	mov r7 r0
	mov [r0++] r2
	mov r2 a0
	cmp 0x0000u8 a0
	brr {present} neq
	br 0x0000${finish} always
present:
	mov [r0++] r1
	mov [r0++] r3
	mov r0 r7
	push r1
	// Preserve a previous slot before replacing it with the new row.
	mov r3 a0
	cmp 0x0000u8 a0
	brr {fresh} eq
	bkrep 0x003fu8 0x0000{save_end}
	mov [r1++] a0l
save_end:
	mov a0l [r3++]
fresh:
	call 0x0000${split} always
	mov 0x{INPUT} r2
	mov 0x{MERGE} r3
	mov 0x0001 r5
	call 0x0000${half} always
	mov 0x0000 r5
	call 0x0000${half} always
	pop r2

	// Interleave the even terms with successive sums of the odd terms.
	mov 0x{MERGE} r0
	mov 0x{MERGE+20} r1
	mov [r1++] a0h
	or [r1++] a0
	bkrep 0x000eu8 0x0000{sum_end}
	mov [r0++] a1h
	or [r0++] a1
	mov a1l [r2++]
	mov a1h [r2++]
	mov a0 a1
	mov [r1++] a0h
	or [r1++] a0
	add a0 a1
	mov a1l [r2++]
sum_end:
	mov a1h [r2++]
	mov [r0++] a1h
	or [r0] a1
	mov a1l [r2++]
	mov a1h [r2++]
	mov a0l [r2++]
	mov a0h [r2++]
	br 0x0000${next_row} always
finish:
	pop st1
	mov 0x0004 a0l
	mov a0l [0x{TOMCU}]
	ret always
dct_stop:

// r2 advances through input, r3 through output. Scratch and MERGE are
// high-word first so an accumulator can read all 32 bits in two instructions.
half:
	mov 0x{WORK} r0
	mov 0x{SCALE} r4
	bkrep 0x000fu8 0x0000{copy_end}
	mov [r2++] a0l
	mov [r2++] a1l
	mov a0l [r0++]
copy_end:
	mov a1l [r0++]

	// 16 to 8.
	mov 0x{WORK+00} r0
	mov 0x{WORK+1E} r1
	mov 0x0000 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+02} r0
	mov 0x{WORK+1C} r1
	mov 0x0000 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+04} r0
	mov 0x{WORK+1A} r1
	mov 0x0000 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+06} r0
	mov 0x{WORK+18} r1
	mov 0x0000 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+08} r0
	mov 0x{WORK+16} r1
	mov 0x0000 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+0A} r0
	mov 0x{WORK+14} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+0C} r0
	mov 0x{WORK+12} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+0E} r0
	mov 0x{WORK+10} r1
	mov 0x0003 sv
	call 0x0000${butterfly} always

	// 8 to 4, with one more input bit on the odd branch.
	mov 0x{WORK+00} r0
	mov 0x{WORK+0E} r1
	mov 0x0000 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+02} r0
	mov 0x{WORK+0C} r1
	mov 0x0000 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+04} r0
	mov 0x{WORK+0A} r1
	mov 0x0000 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+06} r0
	mov 0x{WORK+08} r1
	mov 0x0002 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+1E} r0
	mov 0x{WORK+10} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+1C} r0
	mov 0x{WORK+12} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+1A} r0
	mov 0x{WORK+14} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+18} r0
	mov 0x{WORK+16} r1
	mov 0x0003 sv
	call 0x0000${butterfly} always

	// Negate the odd branch for the second half only.
	mov r5 a0
	cmp 0x0000u8 a0
	brr {stage3} neq
	mov 0x{WORK+10} r0
	bkrep 0x0007u8 0x0000{neg_end}
	mov [r0++] a0h
	or [r0--] a0
	neg a0 always
	mov a0h [r0++]
neg_end:
	mov a0l [r0++]
stage3:
	mov 0x{WORK+00} r0
	mov 0x{WORK+06} r1
	mov 0x0000 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+02} r0
	mov 0x{WORK+04} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+0E} r0
	mov 0x{WORK+08} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+0C} r0
	mov 0x{WORK+0A} r1
	mov 0x0002 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+10} r0
	mov 0x{WORK+16} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+1E} r0
	mov 0x{WORK+18} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+1C} r0
	mov 0x{WORK+1A} r1
	mov 0x0002 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+12} r0
	mov 0x{WORK+14} r1
	mov 0x0002 sv
	call 0x0000${butterfly} always

	// 2 to 1.
	mov 0x{WORK+00} r0
	mov 0x{WORK+02} r1
	mov 0x0000 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+06} r0
	mov 0x{WORK+04} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+0E} r0
	mov 0x{WORK+0C} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+08} r0
	mov 0x{WORK+0A} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+18} r0
	mov 0x{WORK+1A} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+1E} r0
	mov 0x{WORK+1C} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+10} r0
	mov 0x{WORK+12} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always
	mov 0x{WORK+16} r0
	mov 0x{WORK+14} r1
	mov 0x0001 sv
	call 0x0000${butterfly} always

	// Undo the butterfly ordering and accumulate the odd terms.
	mov [page:0x0040u8] a0h
	or [page:0x0041u8] a0
	shfi a0 a0 -0x0001
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x005eu8] a0h
	or [page:0x005fu8] a0
	mov [page:0x0050u8] a1h
	or [page:0x0051u8] a1
	add a1 a0
	mov [page:0x0056u8] a1h
	or [page:0x0057u8] a1
	add a1 a0
	mov [page:0x0054u8] a1h
	or [page:0x0055u8] a1
	add a1 a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0048u8] a0h
	or [page:0x0049u8] a0
	mov [page:0x004au8] a1h
	or [page:0x004bu8] a1
	add a1 a0
	mov [page:0x004eu8] a1h
	or [page:0x004fu8] a1
	add a1 a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0050u8] a0h
	or [page:0x0051u8] a0
	mov [page:0x0056u8] a1h
	or [page:0x0057u8] a1
	add a1 a0
	mov [page:0x0054u8] a1h
	or [page:0x0055u8] a1
	add a1 a0
	mov [page:0x0058u8] a1h
	or [page:0x0059u8] a1
	add a1 a0
	mov [page:0x005au8] a1h
	or [page:0x005bu8] a1
	add a1 a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0046u8] a0h
	or [page:0x0047u8] a0
	mov [page:0x0044u8] a1h
	or [page:0x0045u8] a1
	add a1 a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0056u8] a0h
	or [page:0x0057u8] a0
	mov [page:0x0054u8] a1h
	or [page:0x0055u8] a1
	add a1 a0
	mov [page:0x0052u8] a1h
	or [page:0x0053u8] a1
	add a1 a0
	mov [page:0x0058u8] a1h
	or [page:0x0059u8] a1
	add a1 a0
	mov [page:0x005au8] a1h
	or [page:0x005bu8] a1
	add a1 a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0048u8] a0h
	or [page:0x0049u8] a0
	mov [page:0x004au8] a1h
	or [page:0x004bu8] a1
	add a1 a0
	mov [page:0x004cu8] a1h
	or [page:0x004du8] a1
	add a1 a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0056u8] a0h
	or [page:0x0057u8] a0
	mov [page:0x0054u8] a1h
	or [page:0x0055u8] a1
	add a1 a0
	mov [page:0x0052u8] a1h
	or [page:0x0053u8] a1
	add a1 a0
	mov [page:0x005cu8] a1h
	or [page:0x005du8] a1
	add a1 a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0042u8] a0h
	or [page:0x0043u8] a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0052u8] a0h
	or [page:0x0053u8] a0
	mov [page:0x0054u8] a1h
	or [page:0x0055u8] a1
	add a1 a0
	mov [page:0x005cu8] a1h
	or [page:0x005du8] a1
	add a1 a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x004au8] a0h
	or [page:0x004bu8] a0
	mov [page:0x004cu8] a1h
	or [page:0x004du8] a1
	add a1 a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0052u8] a0h
	or [page:0x0053u8] a0
	mov [page:0x0054u8] a1h
	or [page:0x0055u8] a1
	add a1 a0
	mov [page:0x005au8] a1h
	or [page:0x005bu8] a1
	add a1 a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0044u8] a0h
	or [page:0x0045u8] a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0054u8] a0h
	or [page:0x0055u8] a0
	mov [page:0x005au8] a1h
	or [page:0x005bu8] a1
	add a1 a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x004au8] a0h
	or [page:0x004bu8] a0
	mov a0h [r3++]
	mov a0l [r3++]
	mov [page:0x0054u8] a0h
	or [page:0x0055u8] a0
	mov a0h [r3++]
	mov a0l [r3++]
	ret always

// Replace x,y by x+y and high32(((x-y)<<sv)*scale). The low half
// of each scale is signed with its carry added into the high half.
// x,y reload as signed 32-bit. sv <= 3, so even (2^32-1)*8 fits the
// 36-bit accumulator before the low 32 bits are stored for multiplication.
butterfly:
	mov [r0++] a0h
	or [r0--] a0
	mov [r1++] a1h
	or [r1--] a1
	sub a1 a0
	add a1 a1
	add a0 a1
	mov a1h [r0++]
	mov a1l [r0]
	shfc a0 a0 always
	mov a0h [r1++]
	mov a0l [r1]
	mpysu [r4] [r1--] a0
	clr a0 always
	maa [r4++] [r1++] a0
	macsu [r4] [r1--] a0
	mac [r4++] [r1] a0
	shfi a0 a0 -0x0010
	add p* a0
	mov a0h [r1++]
	mov a0l [r1]
	ret always

// Read the 32 subband samples from shared RAM into a high-word-first row.
// The outer ten pairs double the difference before a high-half multiply.
// The six inner pairs keep five extra product bits instead.
split:
	mov 0x{INPUT} r0
	// Rows run newest first, starting with time slot 17. Bit 6 of
	// the shared address is clear on odd time slots. Negate every
	// odd subband then, folding frequency inversion into the copy.
	mov r2 a0
	and 0x0040 a0
	brr {plain} neq
	bkrep 0x000fu8 0x0000{invert_end}
	mov [r2++] a0l
	mov [r2++] a1l
	mov a1l [r0++]
	mov a0l [r0++]
	mov [r2++] a0l
	mov [r2++] a1h
	or a0 a1
	neg a1 always
	mov a1h [r0++]
invert_end:
	mov a1l [r0++]
	brr {scale32} always
plain:
	bkrep 0x001fu8 0x0000{in_end}
	mov [r2++] a0l
	mov [r2++] a1l
	mov a1l [r0++]
in_end:
	mov a0l [r0++]
scale32:
	mov 0x{SCALE+40} r4
	mov 0x0001 sv
	mov 0x{INPUT+00} r0
	mov 0x{INPUT+3E} r1
	call 0x0000${butterfly} always
	mov 0x{INPUT+02} r0
	mov 0x{INPUT+3C} r1
	call 0x0000${butterfly} always
	mov 0x{INPUT+04} r0
	mov 0x{INPUT+3A} r1
	call 0x0000${butterfly} always
	mov 0x{INPUT+06} r0
	mov 0x{INPUT+38} r1
	call 0x0000${butterfly} always
	mov 0x{INPUT+08} r0
	mov 0x{INPUT+36} r1
	call 0x0000${butterfly} always
	mov 0x{INPUT+0A} r0
	mov 0x{INPUT+34} r1
	call 0x0000${butterfly} always
	mov 0x{INPUT+0C} r0
	mov 0x{INPUT+32} r1
	call 0x0000${butterfly} always
	mov 0x{INPUT+0E} r0
	mov 0x{INPUT+30} r1
	call 0x0000${butterfly} always
	mov 0x{INPUT+10} r0
	mov 0x{INPUT+2E} r1
	call 0x0000${butterfly} always
	mov 0x{INPUT+12} r0
	mov 0x{INPUT+2C} r1
	call 0x0000${butterfly} always
	mov 0x{INPUT+14} r0
	mov 0x{INPUT+2A} r1
	call 0x0000${butterfly27} always
	mov 0x{INPUT+16} r0
	mov 0x{INPUT+28} r1
	call 0x0000${butterfly27} always
	mov 0x{INPUT+18} r0
	mov 0x{INPUT+26} r1
	call 0x0000${butterfly27} always
	mov 0x{INPUT+1A} r0
	mov 0x{INPUT+24} r1
	call 0x0000${butterfly27} always
	mov 0x{INPUT+1C} r0
	mov 0x{INPUT+22} r1
	call 0x0000${butterfly27} always
	mov 0x{INPUT+1E} r0
	mov 0x{INPUT+20} r1
	call 0x0000${butterfly27} always
	ret always

// For Q27 the high half of the coefficient is at most 0x5186.
// 0x5186 * 32768 * 32 plus the shifted cross terms fits in 36 bits.
butterfly27:
	mov [r0++] a0h
	or [r0--] a0
	mov [r1++] a1h
	or [r1--] a1
	sub a1 a0
	add a1 a1
	add a0 a1
	mov a1h [r0++]
	mov a1l [r0]
	mov a0h [r1++]
	mov a0l [r1]
	mpysu [r4] [r1--] a0
	clr a0 always
	maa [r4++] [r1++] a0
	macsu [r4] [r1--] a0
	mac [r4++] [r1] a0
	shfi a0 a0 -0x000b
	clr a1 always
	add p* a1
	shfi a1 a1 +0x0005
	add a1 a0
	mov a0h [r1++]
	mov a0l [r1]
	ret always
dct_end:
segment p {ROUTE_DCT}
	br 0x0000${dct} always
