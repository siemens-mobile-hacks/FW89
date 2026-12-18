/* SPDX-License-Identifier: MIT */
/*
 * The chip's exception vector table. pmb887x_mmu.c copies it, with its literal pool, to the page
 * mapped at 0xFFFF0000 (high vectors; doc/architecture.md section 5, step 6). Every entry except
 * FIQ is NuttX's own code in arch/arm/src/arm/arm_vectors.S, including the SVC handler (D17);
 * RAM-boot images look at the two aborts first (pmb887x_pgfault.S), and every image hands
 * aborts and undefined instructions to pmb887x_progfault.S before NuttX (programs, D111).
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
.Lundef:	.word	pmb887x_progundef
.Lsvc:		.word	arm_vectorsvc
#if defined(CONFIG_FW89_RAMBOOT) && !defined(CONFIG_PMB887X_SGOLD_DIAG)
/* Faults on paged memory first (pmb887x_pgfault.S, D89); the rest go on to NuttX's. */
.Lpabort:	.word	pmb887x_vectorprefetch
.Ldabort:	.word	pmb887x_vectordata
#else
.Lpabort:	.word	pmb887x_progprefetch
.Ldabort:	.word	pmb887x_progdata
#endif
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
