/* SPDX-License-Identifier: MIT */
/*
 * Data and prefetch aborts of a RAM-boot image (D89, pmb887x_paging.c). An abort at an address
 * outside the paged section goes on to NuttX's handlers (arm_vectors.S) with every register as
 * it came. One inside it saves the interrupted context on the interrupted SYS-mode stack, in
 * NuttX's register frame, and pmb887x_pgabort() decides with IRQs masked: retry at once (the
 * page was mapped), or wait for the page in thread context. Other faults go on to
 * pmb887x_progfault.S. Waiting runs pmb887x_pgwait() on the
 * same stack below the frame, with the thread's interrupt state, and then restores the frame
 * exactly: every register, the CPSR (ARM or Thumb, the mode) and the PC of the faulting
 * instruction, which runs again.
 */
#include <nuttx/config.h>

#include <arch/irq.h>

#include "arm.h"
#include "chip.h"

	.syntax	unified
	.arm
	.text

#ifdef CONFIG_FW89_RAMBOOT

/* ABT mode, lr = the faulting instruction: the NuttX frame on the SYS stack; r0 = the frame. */
	.macro	pg_save
	msr	cpsr_c, #(PSR_MODE_SYS | PSR_I_BIT | PSR_F_BIT)
	sub	sp, sp, #XCPTCONTEXT_SIZE
	stmia	sp, {r0-r12}
	mov	r0, sp
	add	r1, sp, #XCPTCONTEXT_SIZE
	str	r1, [r0, #(4 * REG_SP)]
	str	lr, [r0, #(4 * REG_LR)]
	msr	cpsr_c, #(PSR_MODE_ABT | PSR_I_BIT | PSR_F_BIT)
	mrs	r2, spsr
	str	lr, [r0, #(4 * REG_PC)]
	str	r2, [r0, #(4 * REG_CPSR)]
	msr	cpsr_c, #(PSR_MODE_SYS | PSR_I_BIT | PSR_F_BIT)
	.endm

	.global	pmb887x_vectordata
	.type	pmb887x_vectordata, %function
pmb887x_vectordata:
	mrc	p15, 0, r13, c6, c0, 0		/* FAR; r13_abt is free (arm_vectors.S) */
	sub	r13, r13, #PMB887X_PAGED_VBASE
	cmp	r13, #PMB887X_PAGED_VSIZE
	bhs	pmb887x_progdata
	sub	lr, lr, #8
	pg_save
	mrc	p15, 0, r1, c6, c0, 0		/* the address */
	mrc	p15, 0, r2, c5, c0, 0		/* FSR */
	b	pg_common
	.size	pmb887x_vectordata, . - pmb887x_vectordata

	.global	pmb887x_vectorprefetch
	.type	pmb887x_vectorprefetch, %function
pmb887x_vectorprefetch:
	sub	r13, lr, #4
	sub	r13, r13, #PMB887X_PAGED_VBASE
	cmp	r13, #PMB887X_PAGED_VSIZE
	bhs	pmb887x_progprefetch
	sub	lr, lr, #4
	pg_save
	ldr	r1, [r0, #(4 * REG_PC)]
	mvn	r2, #0				/* no FSR: a prefetch abort */
	b	pg_common
	.size	pmb887x_vectorprefetch, . - pmb887x_vectorprefetch

/* SYS mode, IRQ masked; r0 = frame, r1 = address, r2 = FSR or ~0. */
pg_common:
	mov	r4, r0
	bic	sp, sp, #7
	bl	pmb887x_pgabort			/* 0: mapped; n: wait for page n - 1 */
	cmp	r0, #0
	beq	pg_restore
	sub	r0, r0, #1
	ldr	r1, [r4, #(4 * REG_CPSR)]
	and	r1, r1, #PSR_F_BIT
	orr	r1, r1, #PSR_MODE_SYS
	msr	cpsr_c, r1			/* IRQ on: pmb887x_pgabort checked that the thread had it */
	bl	pmb887x_pgwait
	msr	cpsr_c, #(PSR_MODE_SYS | PSR_I_BIT | PSR_F_BIT)

/* r4 = frame: back to the faulting instruction with the frame's registers and CPSR. */
pg_restore:
	ldr	sp, [r4, #(4 * REG_SP)]
	ldr	lr, [r4, #(4 * REG_LR)]
	msr	cpsr_c, #(PSR_MODE_ABT | PSR_I_BIT | PSR_F_BIT)
	mov	lr, r4
	ldr	r0, [lr, #(4 * REG_CPSR)]
	msr	spsr_cxsf, r0
	ldmia	lr, {r0-r12}
	ldr	lr, [lr, #(4 * REG_PC)]
	movs	pc, lr

#endif
