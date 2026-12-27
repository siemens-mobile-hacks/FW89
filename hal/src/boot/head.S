/* SPDX-License-Identifier: MIT */
/*
 * FW89's first instructions, at 0xA0080110 in flash images, after the bootcore's service header,
 * and at 0xA0080100 in RAM-boot ones (doc/architecture.md section 4). The bootcore enters
 * through the trampoline fw89img writes at 0xA0080000 (on SGOLD phones the Start piece jumps to
 * 0xA0840100, doc/sgold-start.md), in SVC mode with IRQ and FIQ masked, the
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
 *
 * RAM-boot images (FW89_RAMBOOT, doc/ramboot.md) are linked at 0xA8000000 but entered at
 * 0xB0000100: the bsp's preloader maps SDRAM at 0xB0000000 (CS1) and boot.sh loads the image
 * there. Up to the window move everything here is position-independent; the move itself runs from
 * SRAM, since the code it is fetched from changes address. The SDRAM contents are kept.
 */
	.syntax	unified
	.arm

	.equ	PSR_MODE_SVC, 0x13
	.equ	PSR_I, 0x80
	.equ	PSR_F, 0x40

	.equ	SCTLR_M, 1 << 0
	.equ	SCTLR_A, 1 << 1
	.equ	SCTLR_C, 1 << 2
	.equ	SCTLR_I, 1 << 12
	.equ	SCTLR_V, 1 << 13

	@ ITCM region register: base 0x01000000, 8 KiB, enabled (doc/architecture.md section 4)
	.equ	ITCM_REGION, 0x01000011

	@ EBU_ADDRSEL1 and FW89's SDRAM window: 0xA8000000, 16 MiB, enabled (ebu-sdram.md fact 1)
	.equ	EBU_ADDRSEL1, 0xF0000088
#ifdef FW89_S66_RAM
	.equ	SDRAM_WINDOW, 0xA8000041
#else
	.equ	SDRAM_WINDOW, 0xA8000031
#endif
	@ Where the window move runs: the start of internal SRAM, unused until the MMU tables
	.equ	MOVE_STUB, 0x00080000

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

	@ MMU, D-cache and I-cache off, low vectors; no alignment faults (a stock that hands over
	@ leaves them on, doc/hw/boot-handover.md fact 32).
	mrc	p15, 0, r0, c1, c0, 0
	bic	r0, r0, #(SCTLR_M | SCTLR_A | SCTLR_C)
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

#ifdef FW89_RAMBOOT
	adr	r0, window_move
	adr	r1, window_move_end
	ldr	r2, =MOVE_STUB
	mov	r3, r2
3:	ldr	r12, [r0], #4
	str	r12, [r3], #4
	cmp	r0, r1
	blo	3b
	mov	r0, #0
	mcr	p15, 0, r0, c7, c10, 4
	mcr	p15, 0, r0, c7, c5, 0
	ldr	r0, =EBU_ADDRSEL1
	ldr	r1, =SDRAM_WINDOW
	ldr	r3, =4f
	bx	r2
4:
#endif
	bl	hal_boot_early
	bl	fw89_os_start
2:	b	2b
#ifdef FW89_RAMBOOT
	@ Copied to MOVE_STUB: r0 = EBU_ADDRSEL1, r1 = the new window, r3 = where to go on (linked
	@ address). The read-back makes sure the write is done before the jump.
window_move:
	str	r1, [r0]
	ldr	r1, [r0]
	bx	r3
window_move_end:
#endif
	.size	__start, . - __start
	.ltorg
