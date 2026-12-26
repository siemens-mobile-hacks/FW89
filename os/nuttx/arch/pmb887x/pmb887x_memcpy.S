/* SPDX-License-Identifier: MIT */
/*
 * memcpy for the ARM926 with its write-back cache that allocates no line for a write: each store
 * to memory that isn't cached is a transfer of its own on the 16-bit SDRAM, a byte as dear as
 * eight words (doc/hardware-profiling.md). So it stores eight words at a time, onto 32-byte lines, also
 * where the source is not aligned as the destination is.
 *
 * It copies upwards and never writes ahead of what it has read: memmove() calls it for a
 * destination below its source.
 *
 * void *memcpy(void *dst, const void *src, size_t n);
 */
	.syntax unified
	.arm
	.text

/* The bytes at a word boundary less than the source: eight words out of nine, the first one's
 * last bytes in r3 (shifted down) from the round before. */
	.macro	shifted down
2:
	ldmia	r1!, {r4-r11}
	orr	r3, r3, r4, lsl #(32 - \down)
	mov	r4, r4, lsr #\down
	orr	r4, r4, r5, lsl #(32 - \down)
	mov	r5, r5, lsr #\down
	orr	r5, r5, r6, lsl #(32 - \down)
	mov	r6, r6, lsr #\down
	orr	r6, r6, r7, lsl #(32 - \down)
	mov	r7, r7, lsr #\down
	orr	r7, r7, r8, lsl #(32 - \down)
	mov	r8, r8, lsr #\down
	orr	r8, r8, r9, lsl #(32 - \down)
	mov	r9, r9, lsr #\down
	orr	r9, r9, r10, lsl #(32 - \down)
	mov	r10, r10, lsr #\down
	orr	r10, r10, r11, lsl #(32 - \down)
	subs	r2, r2, #32
	stmia	r12!, {r3-r10}
	mov	r3, r11, lsr #\down
	bhs	2b
	@ r1 is a word past the one r3 comes from.
	sub	r1, r1, #((32 - \down) / 8)
	b	.Ltail
	.endm

	.align	5
	.global	memcpy
	.type	memcpy, %function
memcpy:
	mov	r12, r0
	cmp	r2, #48
	blo	.Lshort
	push	{r4-r11}
	@ The destination up to a line, bytes then words.
1:
	tst	r12, #3
	ldrbne	r3, [r1], #1
	subne	r2, r2, #1
	strbne	r3, [r12], #1
	bne	1b
	ands	r3, r1, #3
	bne	.Lunaligned
1:
	tst	r12, #28
	ldrne	r3, [r1], #4
	subne	r2, r2, #4
	strne	r3, [r12], #4
	bne	1b
	subs	r2, r2, #32
	blo	.Ltail
1:
	ldmia	r1!, {r4-r11}
	subs	r2, r2, #32
	stmia	r12!, {r4-r11}
	bhs	1b
.Ltail:
	@ Less than 32 bytes left, r2 + 32 of them.
	pop	{r4-r11}
	adds	r2, r2, #32
	bxeq	lr
.Lshort:
	orr	r3, r1, r12
	tst	r3, #3
	bne	2f
1:
	subs	r2, r2, #4
	ldrhs	r3, [r1], #4
	strhs	r3, [r12], #4
	bhs	1b
	add	r2, r2, #4
2:
	subs	r2, r2, #1
	ldrbhs	r3, [r1], #1
	strbhs	r3, [r12], #1
	bhs	2b
	bx	lr

.Lunaligned:
	subs	r2, r2, #32
	blo	.Ltail
	bic	r1, r1, #3
	cmp	r3, #2
	ldr	r3, [r1], #4
	beq	.Lby2
	bhi	.Lby3
	mov	r3, r3, lsr #8
	shifted	8
.Lby2:
	mov	r3, r3, lsr #16
	shifted	16
.Lby3:
	mov	r3, r3, lsr #24
	shifted	24
	.size	memcpy, . - memcpy
	.section .note.GNU-stack, "", %progbits
