// SPDX-License-Identifier: MIT
.equ CODE 1E86
.equ ROUTE_FIR 1FEC
.equ SHARED D380
.equ COEFF F400
.equ OUT D380
.equ TOMCU DE10
segment p {CODE}
fir:
	mov [r0++] r3
	mov [r0++] r5
	mov [r0++] r2
	mov [r0] r0
new_input:
	mov 0x{COEFF} r4
new_phase:
	mov r0 r1
	mpyi y0 +0x0000
	clr a0 always
	rep 0x003fu8
	mac [r4++] [r1++] a0
	add p* a0
	mov a0h a1h
	or a0l a1
	add 0x4000 a1
	shfi a1 a0 -0x000f
	cmp 0x7fff a0
	brr {upper_ok} le
	mov 0x7fff a0
upper_ok:
	cmp 0x8001 a0
	brr {lower_ok} ge
	mov 0x8001 a0
lower_ok:
	mov a0l [r2++]
	mov r4 a0
	cmp r3 a0
	brr {new_phase} neq
	modr [r0++]
	mov r2 a0
	cmp r5 a0
	brr {new_input} neq
	mov 0x0004 a0l
	mov a0l [0x{TOMCU}]
	ret always
fir_end:
segment p {ROUTE_FIR}
	br 0x0000${fir} always
