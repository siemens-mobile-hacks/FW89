/* SPDX-License-Identifier: MIT */
/*
 * The Jazelle probe's way in and its ways out (hal/include/hal/jazelle.h). The handlers keep
 * their context in jz_ctx: in Jazelle state every register but sp may be the hardware's.
 */
	.syntax unified
	.arm
	.text

	.equ CTX_TABLE, 0
	.equ CTX_STACK, 4
	.equ CTX_LOCALS, 8
	.equ CTX_CPOOL, 12
	.equ CTX_CODE, 16
	.equ CTX_SP, 20
	.equ CTX_EXIT, 24
	.equ CTX_REGS, 28
	.equ CTX_LR, 64
	.equ CTX_CPSR, 68
	.equ CTX_CONFIG, 72
	.equ CTX_JMCR, 76
	.equ CTX_R4, 80

	.equ EXIT_FALLBACK, 0
	.equ EXIT_HANDLER, 1
	.equ EXIT_SPECIAL, 2
	.equ EXIT_CONFIG_FALLBACK, 10
	.equ CONFIG_MAX, 3

/* void hal_jazelle_enter(struct jz_ctx *ctx): returns through jz_exit with ctx filled in. */
	.global hal_jazelle_enter
	.type hal_jazelle_enter, %function
hal_jazelle_enter:
	push	{r4-r11, lr}
	ldr	r1, =jz_ctx
	str	r0, [r1]
	str	sp, [r0, #CTX_SP]
	ldr	r5, [r0, #CTX_TABLE]
	ldr	r6, [r0, #CTX_STACK]
	ldr	r7, [r0, #CTX_LOCALS]
	ldr	r8, [r0, #CTX_CPOOL]
	ldr	lr, [r0, #CTX_CODE]
	ldr	r4, [r0, #CTX_R4]	/* local 0's copy, or what the run asks for */
	mov	r0, #0			/* the stack cache: empty (r5's low bits are 0) */
	mov	r1, #0
	mov	r2, #0
	mov	r3, #0
	adr	r12, jz_fallback
	bxj	r12
jz_fallback:
	mov	r12, #EXIT_FALLBACK
	b	jz_exit
	.size hal_jazelle_enter, . - hal_jazelle_enter

/* Entries 0-255 of the table: the software handler of the bytecode at lr. */
	.global hal_jazelle_handler
	.type hal_jazelle_handler, %function
hal_jazelle_handler:
	mov	r12, #EXIT_HANDLER
	b	jz_exit
	.size hal_jazelle_handler, . - hal_jazelle_handler

/* Table + 0x400 + 4n. Entry 4 is the configuration-invalid call. */
	.global hal_jazelle_special
	.type hal_jazelle_special, %function
hal_jazelle_special:
	mov	r12, #EXIT_SPECIAL + 0
	b	jz_exit
	mov	r12, #EXIT_SPECIAL + 1
	b	jz_exit
	mov	r12, #EXIT_SPECIAL + 2
	b	jz_exit
	mov	r12, #EXIT_SPECIAL + 3
	b	jz_exit
	b	jz_config
	b	jz_config
	mov	r12, #EXIT_SPECIAL + 5
	b	jz_exit
	mov	r12, #EXIT_SPECIAL + 6
	b	jz_exit
	mov	r12, #EXIT_SPECIAL + 7
	b	jz_exit
	.size hal_jazelle_special, . - hal_jazelle_special

/* The stock's answer (doc/hw/stock-java.md fact 5): JMCR, c3 = 0x1200 (phoneME's array layout:
   the length at byte 4, the first element at byte 8), c0 = 0, then BXJ again. Its c4 words
   are left out: the stock writes them only when a flag of its own is set. */
jz_config:
	push	{r9, r10}
	ldr	r10, =jz_ctx
	ldr	r10, [r10]
	ldr	r9, [r10, #CTX_CONFIG]
	add	r9, r9, #1
	str	r9, [r10, #CTX_CONFIG]
	cmp	r9, #CONFIG_MAX
	bhi	1f
	ldr	r9, [r10, #CTX_JMCR]
	mcr	p14, 7, r9, c2, c0, 0
	ldr	r9, =0x00001200
	mcr	p14, 7, r9, c3, c0, 0
	mov	r9, #0
	mcr	p14, 7, r9, c0, c0, 0
	pop	{r9, r10}
	adr	r12, jz_config_fallback
	bxj	r12
jz_config_fallback:
	mov	r12, #EXIT_CONFIG_FALLBACK
	b	jz_exit
1:	pop	{r9, r10}
	mov	r12, #EXIT_SPECIAL + 4
	b	jz_exit

/* r12: the exit. Records r0-r8, lr and the CPSR as found, then returns from hal_jazelle_enter. */
jz_exit:
	push	{r12}
	ldr	r12, =jz_ctx
	ldr	r12, [r12]
	add	r12, r12, #CTX_REGS
	stmia	r12, {r0-r8}
	sub	r12, r12, #CTX_REGS
	str	lr, [r12, #CTX_LR]
	mrs	r0, cpsr
	str	r0, [r12, #CTX_CPSR]
	pop	{r0}
	str	r0, [r12, #CTX_EXIT]
	ldr	sp, [r12, #CTX_SP]
	pop	{r4-r11, lr}
	bx	lr

	.ltorg

	.bss
	.align 2
jz_ctx:
	.word 0
