/* SPDX-License-Identifier: MIT */
/*
 * memset for the ARM926, eight words a store as pmb887x_memcpy.S. It runs from flash: the boot
 * code clears memory before .sdram_text is there.
 *
 * void *memset(void *dst, int c, size_t n);
 */
	.syntax unified
	.arm
	.text
	.align	5
	.global	memset
	.type	memset, %function
memset:
	mov	r12, r0
	and	r1, r1, #255
	cmp	r2, #16
	blo	2f
	orr	r1, r1, r1, lsl #8
	orr	r1, r1, r1, lsl #16
1:
	tst	r12, #3
	subne	r2, r2, #1
	strbne	r1, [r12], #1
	bne	1b
	cmp	r2, #64
	blo	3f
	push	{r4-r9}
1:
	tst	r12, #28
	subne	r2, r2, #4
	strne	r1, [r12], #4
	bne	1b
	mov	r3, r1
	mov	r4, r1
	mov	r5, r1
	mov	r6, r1
	mov	r7, r1
	mov	r8, r1
	mov	r9, r1
	subs	r2, r2, #32
1:
	stmiahs	r12!, {r1, r3-r9}
	subshs	r2, r2, #32
	bhs	1b
	add	r2, r2, #32
	pop	{r4-r9}
3:
	subs	r2, r2, #4
	strhs	r1, [r12], #4
	bhs	3b
	add	r2, r2, #4
2:
	subs	r2, r2, #1
	strbhs	r1, [r12], #1
	bhs	2b
	bx	lr
	.size	memset, . - memset
	.section .note.GNU-stack, "", %progbits
