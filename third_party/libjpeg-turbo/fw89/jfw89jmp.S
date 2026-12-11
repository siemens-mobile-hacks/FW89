/* SPDX-License-Identifier: MIT */
/*
 * setjmp and longjmp for the decode's error path on the phone (fw89_jpeg.h): FW89's NuttX has no
 * setjmp.h, and GCC's __builtin_longjmp does not interwork (libjpeg is ARM code, its callers
 * Thumb). ARM code for the ARMv5TE: the callee-saved registers, sp and lr; bx returns into either
 * instruction set. Soft float, so no FP registers.
 */
	.syntax	unified
	.arm
	.text

	.global	fw89_jpeg_setjmp_
	.type	fw89_jpeg_setjmp_, %function
fw89_jpeg_setjmp_:
	mov	ip, sp
	stmia	r0, {r4-r11, ip, lr}
	mov	r0, #0
	bx	lr
	.size	fw89_jpeg_setjmp_, . - fw89_jpeg_setjmp_

	.global	fw89_jpeg_longjmp_
	.type	fw89_jpeg_longjmp_, %function
fw89_jpeg_longjmp_:
	ldmia	r0, {r4-r11, ip, lr}
	mov	sp, ip
	movs	r0, r1
	moveq	r0, #1
	bx	lr
	.size	fw89_jpeg_longjmp_, . - fw89_jpeg_longjmp_

	.section .note.GNU-stack, "", %progbits
