/* SPDX-License-Identifier: MIT */
/*
 * Data aborts, prefetch aborts and undefined instructions go through here before NuttX's
 * handlers (pmb887x_vectors.S; a RAM boot's paging faults are taken first, pmb887x_pgfault.S).
 * pmb887x_program_fault() (pmb887x_program.c) decides on g_program_fault_stack, not on the
 * faulting thread's stack, which may be the one that overflowed into its guard page. A fault it
 * claims resumes the task in SYS mode at g_program_resume (pc, sp, cpsr, r0): the program's exit
 * path. Any other fault reaches NuttX with every register as it came, but for a stack pointer NuttX
 * could not push to: it would fault for ever, so pmb887x_fault_stack() gives it another.
 */
#include <nuttx/config.h>

#include <arch/irq.h>

#include "arm.h"

	.syntax	unified
	.arm
	.text

/* In MODE with r13 and lr banked and free (arm_vectors.S); ADJ: lr minus the faulting pc. */
	.macro	prog_fault why, adj, mode, fallback
	ldr	r13, =g_program_fault_stack + 512
	stmfd	r13!, {r0-r3, r12, lr}
	mrs	r0, spsr
	sub	r1, lr, #\adj
	mov	r2, #\why
	bl	pmb887x_program_fault
	cmp	r0, #0
	bne	1f
	mrs	r0, spsr
	and	r0, r0, #PSR_MODE_MASK
	cmp	r0, #PSR_MODE_SYS
	bne	2f
	stmdb	r13, {r13}^
	nop
	ldr	r0, [r13, #-4]
	sub	r13, r13, #8
	bl	pmb887x_fault_stack
	str	r0, [r13]
	ldmia	r13, {r13}^
	nop
	add	r13, r13, #8
2:
	ldmfd	r13!, {r0-r3, r12, lr}
	b	\fallback
1:
	ldmfd	r13!, {r0-r3, r12, lr}
	ldr	r12, =g_program_resume
	ldmia	r12, {r0-r3}
	msr	spsr_cxsf, r2
	mov	lr, r0
	msr	cpsr_c, #(PSR_MODE_SYS | PSR_I_BIT | PSR_F_BIT)
	mov	sp, r1
	mov	r0, r3
	msr	cpsr_c, #(\mode | PSR_I_BIT | PSR_F_BIT)
	movs	pc, lr
	.endm

	.global	pmb887x_progdata
	.type	pmb887x_progdata, %function
pmb887x_progdata:
	prog_fault 1, 8, PSR_MODE_ABT, arm_vectordata
	.size	pmb887x_progdata, . - pmb887x_progdata

	.global	pmb887x_progprefetch
	.type	pmb887x_progprefetch, %function
pmb887x_progprefetch:
	prog_fault 2, 4, PSR_MODE_ABT, arm_vectorprefetch
	.size	pmb887x_progprefetch, . - pmb887x_progprefetch

	.global	pmb887x_progundef
	.type	pmb887x_progundef, %function
pmb887x_progundef:
	prog_fault 3, 4, PSR_MODE_UND, arm_vectorundefinsn
	.size	pmb887x_progundef, . - pmb887x_progundef

	.ltorg
