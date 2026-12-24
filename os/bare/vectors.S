/* SPDX-License-Identifier: MIT */
/*
 * Exception vectors of the bare-metal programs. The MMU stays off, so there is no high-vector
 * page: bare_vectors_install() moves ITCM from 0x01000000 to address 0, as the stock firmware
 * does (doc/hw/interrupts.md fact 5), and copies the table there. IRQs go to
 * bare_irq_dispatch(); every other exception to bare_exception(), which panics. The updater
 * (FW89_UPDATER) runs with the MMU on and takes them at 0xFFFF0000.
 */
	.syntax	unified
	.arm

	.equ	PSR_MODE_FIQ, 0x11
	.equ	PSR_MODE_IRQ, 0x12
	.equ	PSR_MODE_ABT, 0x17
	.equ	PSR_MODE_UND, 0x1B
	.equ	PSR_I, 0x80
	.equ	PSR_F, 0x40

	@ ITCM region register: base 0, 8 KiB, enabled (the stock's value, interrupts.md fact 5)
	.equ	ITCM_AT_0, 0x00000011

	.equ	IRQ_STACK_SIZE, 2048
	.equ	EXC_STACK_SIZE, 1024

	@ bare_exception()'s kinds, in os.c's order
	.equ	EXC_RESET, 0
	.equ	EXC_UNDEF, 1
	.equ	EXC_SWI, 2
	.equ	EXC_PABT, 3
	.equ	EXC_DABT, 4
	.equ	EXC_RESERVED, 5
	.equ	EXC_FIQ, 6

	.section .rodata.bare_vectors, "a"
	.balign	4
vector_table:
	.rept	8
	ldr	pc, [pc, #24]
	.endr
	.word	reset_entry, undef_entry, swi_entry, pabt_entry
	.word	dabt_entry, reserved_entry, irq_entry, fiq_entry
	.equ	VECTOR_WORDS, (. - vector_table) / 4

	.section .bss.bare_stacks, "aw", %nobits
	.balign	8
	.space	IRQ_STACK_SIZE
irq_stack_top:
	.space	EXC_STACK_SIZE
exc_stack_top:

	.text
	.global	bare_vectors_install
	.type	bare_vectors_install, %function
bare_vectors_install:
	mrs	r0, cpsr
	msr	cpsr_c, #(PSR_MODE_IRQ | PSR_I | PSR_F)
	ldr	sp, =irq_stack_top
	msr	cpsr_c, #(PSR_MODE_FIQ | PSR_I | PSR_F)
	ldr	sp, =exc_stack_top
	msr	cpsr_c, #(PSR_MODE_ABT | PSR_I | PSR_F)
	ldr	sp, =exc_stack_top
	msr	cpsr_c, #(PSR_MODE_UND | PSR_I | PSR_F)
	ldr	sp, =exc_stack_top
	msr	cpsr_c, r0

#ifdef FW89_UPDATER
	ldr	r2, =0xFFFF0000		@ os/updater/mem.c maps a page there, uncached
#else
	ldr	r1, =ITCM_AT_0
	mcr	p15, 0, r1, c9, c1, 1
	mov	r2, #0
#endif
	ldr	r1, =vector_table
	mov	r3, #VECTOR_WORDS
1:	ldr	ip, [r1], #4
	str	ip, [r2], #4
	subs	r3, r3, #1
	bne	1b
	mov	r1, #0
	mcr	p15, 0, r1, c7, c10, 4
	mcr	p15, 0, r1, c7, c5, 0
	bx	lr
	.size	bare_vectors_install, . - bare_vectors_install

	@ No nesting: IRQ stays masked while bare_irq_dispatch() runs.
	.type	irq_entry, %function
irq_entry:
	sub	lr, lr, #4
	push	{r0-r3, ip, lr}
	bl	bare_irq_dispatch
	ldm	sp!, {r0-r3, ip, pc}^
	.size	irq_entry, . - irq_entry

reset_entry:
	mov	r0, #EXC_RESET
	mov	r1, lr
	b	exception
undef_entry:
	mov	r0, #EXC_UNDEF
	sub	r1, lr, #4
	b	exception
swi_entry:
	mov	r0, #EXC_SWI
	sub	r1, lr, #4
	b	exception
pabt_entry:
	mov	r0, #EXC_PABT
	sub	r1, lr, #4
	b	exception
dabt_entry:
	mov	r0, #EXC_DABT
	sub	r1, lr, #8
	b	exception
reserved_entry:
	mov	r0, #EXC_RESERVED
	mov	r1, lr
	b	exception
fiq_entry:
	mov	r0, #EXC_FIQ
	sub	r1, lr, #4
exception:
	mrs	r2, spsr
	bl	bare_exception
2:	b	2b
	.ltorg
