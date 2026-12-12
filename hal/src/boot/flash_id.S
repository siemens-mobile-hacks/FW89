/* SPDX-License-Identifier: MIT */
/*
 * The boot's read-only flash ID probe (doc/ramboot.md, D38 amended 2026-12-10; flash images run
 * it too, before the IMEI's OTP read in flash_otp.S): the stock firmware's CFI Query and its ID
 * read for one die (doc/hw/nor-flash.md facts 22-26): Read Identifier then Read Array on an
 * Intel/ST die, AMD's autoselect (two unlock cycles and 0x90) then Reset on an AMD one. These and
 * flash_otp.S's are the only flash commands outside the NOR driver in a RAM-boot image;
 * tools/ramboot/check_flash_writes.py disassembles this routine and refuses the
 * image if it stores anything else, so every store is a strh directly after the mov of its
 * command, and the unlock cycles only ever lead to 0x90.
 *
 * uint64_t hal_boot_flash_id(uint32_t base)
 *   base: a window on the die, mapped writable by the caller, from SRAM with IRQ and FIQ masked.
 *   r0: bit 31 the die answered "QRY", bits 16-23 the CFI device size (log2 bytes), bits 0-15
 *       the CFI primary command set; 0 without an answer. AMD's command set 0x0002: bit 30 set
 *       and bits 0-15 the third device word (autoselect word 0x0E) instead.
 *   r1: manufacturer << 16 | device, read for the Intel/ST command sets 0x0001, 0x0003 and 0x0200
 *       and AMD's 0x0002 (as the stock); else 0.
 */
	.syntax unified
	.arm
	.section .ramfunc, "ax", %progbits
	.global hal_boot_flash_id
	.type hal_boot_flash_id, %function
	.balign 4
hal_boot_flash_id:
	mov	r2, r0
	add	r1, r2, #0xA00
	mov	r0, #0
	mov	r3, #0x98
	strh	r3, [r1, #0xAA]		@ CFI Query at word 0x555
	ldrh	r3, [r2, #0x20]
	cmp	r3, #0x51		@ 'Q'
	ldrheq	r3, [r2, #0x22]
	cmpeq	r3, #0x52		@ 'R'
	ldrheq	r3, [r2, #0x24]
	cmpeq	r3, #0x59		@ 'Y'
	bne	1f
	ldrh	r0, [r2, #0x26]
	and	r0, r0, #0xFF
	ldrh	r3, [r2, #0x28]
	and	r3, r3, #0xFF
	orr	r0, r0, r3, lsl #8
	ldrh	r3, [r2, #0x4E]		@ device size, log2 bytes
	and	r3, r3, #0xFF
	orr	r0, r0, r3, lsl #16
	orr	r0, r0, #0x80000000
1:
	mov	r3, #0xFF
	strh	r3, [r2]		@ Read Array
	mov	r1, #0
	tst	r0, #0x80000000
	bxeq	lr
	lsl	r3, r0, #16
	cmp	r3, #0x20000
	beq	2f
	cmp	r3, #0x10000
	cmpne	r3, #0x30000
	cmpne	r3, #0x2000000
	bxne	lr
	mov	r3, #0x90
	strh	r3, [r2]		@ Read Identifier
	ldrh	r1, [r2]
	ldrh	r3, [r2, #2]
	orr	r1, r3, r1, lsl #16
	mov	r3, #0xFF
	strh	r3, [r2]		@ Read Array
	bx	lr
2:
	add	r1, r2, #0xA00
	mov	r3, #0xAA
	strh	r3, [r1, #0xAA]		@ unlock at word 0x555
	add	r1, r2, #0x500
	mov	r3, #0x55
	strh	r3, [r1, #0x54]		@ unlock at word 0x2AA
	add	r1, r2, #0xA00
	mov	r3, #0x90
	strh	r3, [r1, #0xAA]		@ Autoselect at word 0x555
	ldrh	r1, [r2]
	ldrh	r3, [r2, #2]
	orr	r1, r3, r1, lsl #16
	ldrh	r3, [r2, #0x1C]		@ device word 0x0E
	lsr	r0, r0, #16
	orr	r3, r3, r0, lsl #16
	orr	r0, r3, #0x40000000
	mov	r3, #0xF0
	strh	r3, [r2]		@ Reset
	bx	lr
	.size hal_boot_flash_id, . - hal_boot_flash_id

