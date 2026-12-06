/* SPDX-License-Identifier: MIT */
/*
 * The chip's exception vector table. pmb887x_mmu.c copies it, with its literal pool, to the page
 * mapped at 0xFFFF0000 (high vectors; doc/architecture.md section 5, step 6). Every entry except
 * FIQ is NuttX's own code in arch/arm/src/arm/arm_vectors.S, including the SVC handler (D17).
 */
#include <nuttx/config.h>

	.syntax	unified
	.arm
	.text

	.global	pmb887x_vector_start
	.global	pmb887x_vector_end
pmb887x_vector_start:
	ldr	pc, .Lreset
	ldr	pc, .Lundef
	ldr	pc, .Lsvc
	ldr	pc, .Lpabort
	ldr	pc, .Ldabort
	ldr	pc, .Lreserved
	ldr	pc, .Lirq
	ldr	pc, .Lfiq
.Lreset:	.word	__start
.Lundef:	.word	arm_vectorundefinsn
.Lsvc:		.word	arm_vectorsvc
.Lpabort:	.word	arm_vectorprefetch
.Ldabort:	.word	arm_vectordata
.Lreserved:	.word	arm_vectoraddrexcptn
.Lirq:		.word	arm_vectorirq
.Lfiq:		.word	pmb887x_vectorfiq
pmb887x_vector_end:

/*
 * FIQ is reserved for a future GSM layer 1. Until then pmb887x_fiq_handler() masks the source at
 * the VIC and counts it; the timer tick logs it. FIQ mode has its own stack (pmb887x_fiq_init).
 */
	.global	pmb887x_vectorfiq
	.type	pmb887x_vectorfiq, %function
pmb887x_vectorfiq:
	sub	lr, lr, #4
	stmfd	sp!, {r0-r3, r12, lr}
	bl	pmb887x_fiq_handler
	ldmfd	sp!, {r0-r3, r12, pc}^
	.size	pmb887x_vectorfiq, . - pmb887x_vectorfiq
