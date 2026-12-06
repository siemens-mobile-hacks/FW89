/* SPDX-License-Identifier: MIT */
/*
 * FW89's first instructions, at 0xA0080100 (doc/architecture.md section 4). The bootcore enters
 * through the trampoline fw89img writes at 0xA0080000, in SVC mode with IRQ and FIQ masked, the
 * MMU and D-cache off and the I-cache on (doc/hw/boot-handover.md facts 4-6).
 *
 * head.S does architecture section 5 step 1, calls hal_boot_early() (steps 2 and 3), then the OS
 * layer's fw89_os_start(boot_flags). It is shared by os/bare and the NuttX chip; neither has
 * .data or .bss yet when it is called.
 *
 * The cache sequence follows the bsp's lib/init/start.S (MIT, pmb887x-dev, Copyright (c)
 * 2016-2026).
 *
 * Linker symbol: _boot_stack_top, the top of the early stack in SRAM (8-byte aligned).
 */
	.syntax	unified
	.arm

	.equ	PSR_MODE_SVC, 0x13
	.equ	PSR_I, 0x80
	.equ	PSR_F, 0x40

	.equ	SCTLR_M, 1 << 0
	.equ	SCTLR_C, 1 << 2
	.equ	SCTLR_I, 1 << 12
	.equ	SCTLR_V, 1 << 13

	@ ITCM region register: base 0x01000000, 8 KiB, enabled (doc/architecture.md section 4)
	.equ	ITCM_REGION, 0x01000011

	.section .head, "ax"
	.global	__start
	.type	__start, %function
__start:
	msr	cpsr_c, #(PSR_MODE_SVC | PSR_I | PSR_F)
	ldr	sp, =_boot_stack_top

	@ Clean the D-cache and drain the write buffer, in case anything left it on.
1:	mrc	p15, 0, r15, c7, c10, 3
	bne	1b
	mov	r0, #0
	mcr	p15, 0, r0, c7, c10, 4

	@ MMU, D-cache and I-cache off, low vectors.
	mrc	p15, 0, r0, c1, c0, 0
	bic	r0, r0, #(SCTLR_M | SCTLR_C)
	bic	r0, r0, #(SCTLR_I | SCTLR_V)
	mcr	p15, 0, r0, c1, c0, 0
	nop
	nop
	nop

	@ Invalidate both caches and the TLBs, then turn the I-cache back on.
	mov	r0, #0
	mcr	p15, 0, r0, c7, c7, 0
	mcr	p15, 0, r0, c8, c7, 0
	mrc	p15, 0, r0, c1, c0, 0
	orr	r0, r0, #SCTLR_I
	mcr	p15, 0, r0, c1, c0, 0

	ldr	r0, =ITCM_REGION
	mcr	p15, 0, r0, c9, c1, 1

	bl	hal_boot_early
	bl	fw89_os_start
2:	b	2b
	.size	__start, . - __start
	.ltorg
