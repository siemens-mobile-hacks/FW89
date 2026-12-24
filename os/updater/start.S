/* SPDX-License-Identifier: MIT */
/*
 * The updater's entry: called by platform/power/update.c in FW89's address map with interrupts
 * masked, at the address of its copy in SDRAM. r0: the request, r1: its size. Position
 * independent up to the jump into SRAM.
 */
	.syntax	unified
	.arm

	.equ	SCTLR_M, 1 << 0
	.equ	SCTLR_C, 1 << 2
	.equ	SCTLR_I, 1 << 12
	.equ	PSR_SVC_MASKED, 0xD3

	.section .head, "ax"
	.global	__start
__start:
	msr	cpsr_c, #PSR_SVC_MASKED
	mov	r4, r0
	mov	r5, r1
	adr	r6, __start
1:	mrc	p15, 0, APSR_nzcv, c7, c14, 3
	bne	1b
	mov	r0, #0
	mcr	p15, 0, r0, c7, c10, 4
	mrc	p15, 0, r0, c1, c0, 0
	bic	r0, r0, #(SCTLR_M | SCTLR_C)
	bic	r0, r0, #SCTLR_I
	mcr	p15, 0, r0, c1, c0, 0
	mov	r0, #0
	mcr	p15, 0, r0, c7, c7, 0
	mcr	p15, 0, r0, c8, c7, 0
	nop
	nop

	ldr	r1, =__start
	ldr	r2, =_image_end
2:	ldr	r3, [r6], #4
	str	r3, [r1], #4
	cmp	r1, r2
	blo	2b
	mcr	p15, 0, r0, c7, c10, 4
	ldr	sp, =_stack_top
	mov	r0, r4
	mov	r1, r5
	ldr	pc, =updater_main
	.ltorg
