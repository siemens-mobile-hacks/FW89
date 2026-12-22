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

/* Two 4:2:0 input rows at native size or 3:2 enlargement. The latter
 * repeats the second column and second row. Byte loads work with cropped
 * planes and avoid reading past either row. The destination is word aligned.
 * r0 = dst, r1 = stride in words, r2/r3 = first/second luma row.
 * Stack arguments are U, V, number of chroma samples, output step (2 or 3).
 */
/* Two chroma pairs, four pixels at a time on each output row. */
	.macro	vuy_group
	ldrb	r7, [r4], #2
	ldrb	r8, [r5], #2
	ldrb	r9, [r4, #-1]
	ldrb	r10, [r5, #-1]
	orr	r7, r8, r7, lsl #8
	ldrb	r11, [r2, #2]
	orr	r8, r10, r9, lsl #8
	ldrb	r9, [r2], #4
	ldrb	r10, [r2, #-3]
	ldrb	ip, [r2, #-1]
	orr	r9, r7, r9, lsl #16
	orr	r10, r7, r10, lsl #16
	orr	r11, r8, r11, lsl #16
	orr	ip, r8, ip, lsl #16
	stmia	r0!, {r9-ip}
	ldrb	r9, [r3], #4
	ldrb	r10, [r3, #-3]
	ldrb	r11, [r3, #-2]
	ldrb	ip, [r3, #-1]
	orr	r9, r7, r9, lsl #16
	orr	r10, r7, r10, lsl #16
	orr	r11, r8, r11, lsl #16
	orr	ip, r8, ip, lsl #16
	stmia	r1!, {r9-ip}
	.endm

	.macro	vuy_rows step
1:
	ldrb	r8, [r4], #1
	ldrb	r11, [r5], #1
	ldrb	r9, [r2], #2
	ldrb	r10, [r2, #-1]
	orr	r8, r11, r8, lsl #8
	ldrb	ip, [r3], #2
	ldrb	lr, [r3, #-1]
	orr	r9, r8, r9, lsl #16
	orr	r10, r8, r10, lsl #16
	.if	\step == 3
	mov	r11, r10
	stmia	r0!, {r9-r11}
	.else
	stmia	r0!, {r9-r10}
	.endif
	orr	r9, r8, ip, lsl #16
	orr	r10, r8, lr, lsl #16
	.if	\step == 3
	mov	r11, r10
	stmia	r1!, {r9-r11}
	stmia	r7!, {r9-r11}
	.else
	stmia	r1!, {r9-r10}
	.endif
	subs	r6, r6, #1
	bne	1b
	pop	{r4-r11, pc}
	.endm

	.align	2
	.global	vscale_vuy_420_armv5te
	.type	vscale_vuy_420_armv5te, %function
vscale_vuy_420_armv5te:
	push	{r4-r11, lr}
	add	ip, sp, #36
	ldmia	ip, {r4-r7}
	cmp	r7, #3
	add	r7, r0, r1, lsl #3
	add	r1, r0, r1, lsl #2
	beq	2f
	@ Enter the unrolled loop at the first full four-pixel group.
	@ A 180-pixel row uses eleven full iterations and one more group.
	@ Only a final two pixels need the scalar loop.
	and	lr, r6, #1
	bics	r6, r6, #1
	beq	6f
	ands	r7, r6, #7
	beq	4f
	rsb	r8, r7, #8
	add	r6, r6, r8
	cmp	r7, #4
	blo	7f
	beq	5f
	b	8f
4:
	vuy_group
8:
	vuy_group
5:
	vuy_group
7:
	vuy_group
	subs	r6, r6, #8
	bne	4b
6:
	movs	r6, lr
	popeq	{r4-r11, pc}
	vuy_rows 2
2:
	vuy_rows 3
	.size	vscale_vuy_420_armv5te, . - vscale_vuy_420_armv5te

/* Native quarter-turn of 16 source rows. Each column pair of the source becomes two
 * consecutive output rows. Read a strip from right to left, using byte
 * loads for cropped planes and for either sign of the input strides.
 * r0 = dst, r1 = output stride in words, r2/r3 = Y/U at the rightmost pair.
 * Stack arguments are V, luma and chroma strides, number of column pairs. */
	.align	2
	.global	vscale_turn_420_armv5te
	.type	vscale_turn_420_armv5te, %function
vscale_turn_420_armv5te:
	push	{r4-r11, lr}
	add	ip, sp, #36
	ldmia	ip, {r4-r7}
	add	ip, r0, r1, lsl #2
	lsl	r1, r1, #3
	sub	r1, r1, #64
	push	{r1}
	mov	r1, ip
1:
	.rept	8
	ldrb	r8, [r3], r6
	ldrb	r9, [r4], r6
	ldrb	r10, [r2, #1]
	ldrb	r11, [r2], r5
	orr	r8, r9, r8, lsl #8
	ldrb	ip, [r2, #1]
	ldrb	lr, [r2], r5
	orr	r9, r8, r10, lsl #16
	orr	r11, r8, r11, lsl #16
	orr	r10, r8, ip, lsl #16
	orr	ip, r8, lr, lsl #16
	stmia	r0!, {r9-r10}
	stmia	r1!, {r11-ip}
	.endr
	ldr	ip, [sp]
	sub	r2, r2, r5, lsl #4
	sub	r3, r3, r6, lsl #3
	sub	r4, r4, r6, lsl #3
	sub	r2, r2, #2
	sub	r3, r3, #1
	sub	r4, r4, #1
	add	r0, r0, ip
	add	r1, r1, ip
	subs	r7, r7, #1
	bne	1b
	add	sp, sp, #4
	pop	{r4-r11, pc}
	.size	vscale_turn_420_armv5te, . - vscale_turn_420_armv5te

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
