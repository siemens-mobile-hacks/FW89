/* SPDX-License-Identifier: MIT */
/*
 * vscale_run_vuy's 4:3 reduction of a 4:2:0 or 4:2:2 row (scale.c): from eight luma and four
 * chroma samples, the words 0x00YYUUVV of luma 0, 2, 3, 4, 6, 7 with chroma 0, 1, 1, 2, 3, 3.
 * Word loads where the compiler makes one byte load per sample (two interlock cycles each on
 * the ARM926).
 *
 * void vscale_vuy_43_armv5te(uint32_t *o, const uint8_t *py, const uint8_t *pu,
 *                            const uint8_t *pv, int groups);
 * Six words per group; py, pu and pv 4-aligned.
 */
	.syntax unified
	.arm
	.text
	.align	2
	.global	vscale_vuy_43_armv5te
	.type	vscale_vuy_43_armv5te, %function
vscale_vuy_43_armv5te:
	ldr	ip, [sp]
	push	{r4-r11, lr}
	movs	r4, ip
	ble	2f
	mov	r5, #0xff
	orr	r5, r5, #0xff0000		@ 0x00ff00ff
	mov	r6, #0xff00
	orr	r6, r6, #0xff			@ 0x0000ffff
1:
	ldr	r9, [r2], #4			@ u3 u2 u1 u0
	ldr	r10, [r3], #4			@ v3 v2 v1 v0
	ldmia	r1!, {r7, r8}			@ y3..y0, y7..y4
	and	r11, r9, r5
	and	lr, r10, r5
	bic	r9, r9, r5
	and	r10, r5, r10, lsr #8
	orr	r10, r9, r10			@ uv3 << 16 | uv1
	orr	r9, lr, r11, lsl #8		@ uv2 << 16 | uv0

	and	r11, r10, r6
	and	r12, r7, #0xff0000
	orr	r12, r12, r11			@ y2 uv1
	mov	lr, r7, lsr #24
	orr	lr, r11, lr, lsl #16		@ y3 uv1
	and	r11, r9, r6
	and	r7, r7, #0xff
	orr	r7, r11, r7, lsl #16		@ y0 uv0
	stmia	r0!, {r7, r12, lr}

	mov	r11, r10, lsr #16
	and	r12, r8, #0xff0000
	orr	r12, r12, r11			@ y6 uv3
	mov	lr, r8, lsr #24
	orr	lr, r11, lr, lsl #16		@ y7 uv3
	mov	r11, r9, lsr #16
	and	r8, r8, #0xff
	orr	r8, r11, r8, lsl #16		@ y4 uv2
	stmia	r0!, {r8, r12, lr}
	subs	r4, r4, #1
	bne	1b
2:
	pop	{r4-r11, pc}
	.size	vscale_vuy_43_armv5te, . - vscale_vuy_43_armv5te

/* One output row at native width of a 4:2:0 or 4:2:2 picture: a cache line of words, eight
 * pixels, a store. The destination isn't in the cache, so every store is a transfer on the
 * SDRAM, and a line costs hardly more than a word. Byte loads work with cropped planes and
 * avoid reading past the row.
 * r0 = dst, r1/r2/r3 = Y/U/V, stack: pixels, even. */
	.macro	vuy_pair a b
	ldrb	\b, [r3], #1
	ldrb	\a, [r2], #1
	ldrb	r12, [r1], #2
	orr	\b, \b, \a, lsl #8
	ldrb	lr, [r1, #-1]
	orr	\a, \b, r12, lsl #16
	orr	\b, \b, lr, lsl #16
	.endm

	.align	5
	.global	vscale_vuy_row_armv5te
	.type	vscale_vuy_row_armv5te, %function
vscale_vuy_row_armv5te:
	push	{r4-r11, lr}
	ldr	r4, [sp, #36]
	subs	r4, r4, #8
	push	{r4}
	blo	2f
1:
	vuy_pair r4, r5
	vuy_pair r6, r7
	vuy_pair r8, r9
	ldrb	r11, [r3], #1
	ldrb	r10, [r2], #1
	ldrb	r12, [r1], #2
	orr	r11, r11, r10, lsl #8
	ldrb	lr, [r1, #-1]
	orr	r10, r11, r12, lsl #16
	ldr	r12, [sp]
	orr	r11, r11, lr, lsl #16
	subs	r12, r12, #8
	str	r12, [sp]
	stmia	r0!, {r4-r11}
	bhs	1b
2:
	pop	{r4}
	adds	r4, r4, #8
	popeq	{r4-r11, pc}
3:
	vuy_pair r6, r7
	subs	r4, r4, #2
	stmia	r0!, {r6-r7}
	bhi	3b
	pop	{r4-r11, pc}
	.size	vscale_vuy_row_armv5te, . - vscale_vuy_row_armv5te

/* Eight pixels by their table: the word of each from its luma and chroma offsets, two words a
 * pixel, and as in the row above a cache line a store. The first four wait on the stack.
 * r0 = dst, r1 = the row that repeats it or 0, r2 = table, r3 = Y.
 * Stack arguments are U, V and the number of eight pixels. */
	.macro	vuy_mapped
	ldmia	r2!, {r7-r10}
	ldrb	r11, [r4, r8]
	ldrb	r7, [r3, r7]
	ldrb	r8, [r5, r8]
	ldrb	r12, [r4, r10]
	ldrb	r9, [r3, r9]
	ldrb	lr, [r5, r10]
	orr	r7, r8, r7, lsl #16
	orr	r7, r7, r11, lsl #8
	orr	r8, lr, r9, lsl #16
	orr	r8, r8, r12, lsl #8
	ldmia	r2!, {r9-r12}
	ldrb	lr, [r4, r10]
	ldrb	r9, [r3, r9]
	ldrb	r10, [r5, r10]
	ldrb	r11, [r3, r11]
	orr	r9, lr, r9, lsl #8		@ y2 u2
	ldrb	lr, [r4, r12]
	ldrb	r12, [r5, r12]
	orr	r9, r10, r9, lsl #8
	orr	r11, lr, r11, lsl #8		@ y3 u3
	orr	r10, r12, r11, lsl #8
	.endm

	.align	5
	.global	vscale_vuy_map_armv5te
	.type	vscale_vuy_map_armv5te, %function
vscale_vuy_map_armv5te:
	push	{r4-r11, lr}
	add	ip, sp, #36
	ldmia	ip, {r4-r6}
	sub	sp, sp, #32
	add	ip, sp, #16
	stmia	ip, {r3-r6}
1:
	vuy_mapped
	stmia	sp, {r7-r10}
	vuy_mapped
	ldmia	sp, {r3-r6}
	cmp	r1, #0
	add	ip, sp, #16
	stmia	r0!, {r3-r10}
	stmiane	r1!, {r3-r10}
	ldmia	ip, {r3-r6}
	subs	r6, r6, #1
	str	r6, [sp, #28]
	bne	1b
	add	sp, sp, #32
	pop	{r4-r11, pc}
	.size	vscale_vuy_map_armv5te, . - vscale_vuy_map_armv5te

	@ One native RGB555 row, width a positive multiple of 24 pixels.
	@ Two pixels per register. Discard both flag bits and duplicate
	@ each high green bit into the extra green bit in RGB565.
	.align	5
	.global	vscale_rgb555_armv5te
	.type	vscale_rgb555_armv5te, %function
vscale_rgb555_armv5te:
	push	{r4-r11, lr}
	ldr	r9, =0x7fe07fe0
	ldr	r10, =0x001f001f
	ldr	r11, =0x00200020
1:
	.rept	2
	ldmia	r1!, {r3-r8}
	.irp	reg, r3, r4, r5, r6, r7, r8
	and	ip, \reg, r9
	and	lr, \reg, r10
	and	\reg, r11, \reg, lsr #4
	orr	\reg, \reg, ip, lsl #1
	orr	\reg, \reg, lr
	.endr
	stmia	r0!, {r3-r8}
	.endr
	subs	r2, r2, #24
	bne	1b
	pop	{r4-r11, pc}
	.size	vscale_rgb555_armv5te, . - vscale_rgb555_armv5te
	.ltorg
	.section .note.GNU-stack, "", %progbits
