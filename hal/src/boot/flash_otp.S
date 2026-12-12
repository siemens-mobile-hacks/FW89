/* SPDX-License-Identifier: MIT */
/*
 * The boot's read of the IMEI from the OTP of CS0's flash die (doc/hw/imei.md facts 7, 8 and 13;
 * D38 amended 2026-12-11, the IMEI). Every image runs it once, from hal_boot_ebu() or
 * hal_boot_ebu_ram(), right after hal_boot_flash_id() on the same die. Read-only: in a RAM-boot
 * image tools/ramboot/check_flash_writes.py disassembles it and refuses the image if it stores
 * anything but CFI Query and Read Array, or AMD's unlock cycles leading to the Secured Silicon
 * entry (0x88) or to its exit (0x90, then 0x00): every store a strh directly after the mov of its
 * command.
 */
	.syntax unified
	.arm
	.section .ramfunc, "ax", %progbits
/*
 * The IMEI's 8 bytes from the OTP of the die at base (doc/hw/imei.md facts 7, 8 and 13; D38
 * amended 2026-12-11, the IMEI), with the same caller's conditions as hal_boot_flash_id.
 *
 * uint64_t hal_boot_flash_otp(uint32_t base, uint32_t amd)
 *   amd 0, an Intel/ST die: CFI Query, PR1's words 0x8A-0x8D, Read Array.
 *   amd 1, an AMD die: Secured Silicon entry (unlock, 0x88), the customer part's words
 *   0x80-0x83, exit (unlock, 0x90, 0x00). Nothing else.
 *   r0: bytes 0-3, r1: bytes 4-7, little-endian, as the die's words hold them.
 */
	.global hal_boot_flash_otp
	.type hal_boot_flash_otp, %function
	.balign 4
hal_boot_flash_otp:
	mov	r2, r0
	cmp	r1, #0
	bne	1f
	add	r12, r2, #0xA00
	mov	r3, #0x98
	strh	r3, [r12, #0xAA]	@ CFI Query at word 0x555
	add	r12, r2, #0x100
	ldrh	r0, [r12, #0x14]	@ word 0x8A
	ldrh	r3, [r12, #0x16]
	orr	r0, r0, r3, lsl #16
	ldrh	r1, [r12, #0x18]
	ldrh	r3, [r12, #0x1A]
	orr	r1, r1, r3, lsl #16
	mov	r3, #0xFF
	strh	r3, [r2]		@ Read Array
	bx	lr
1:
	add	r12, r2, #0xA00
	mov	r3, #0xAA
	strh	r3, [r12, #0xAA]	@ unlock at word 0x555
	add	r12, r2, #0x500
	mov	r3, #0x55
	strh	r3, [r12, #0x54]	@ unlock at word 0x2AA
	add	r12, r2, #0xA00
	mov	r3, #0x88
	strh	r3, [r12, #0xAA]	@ Secured Silicon entry at word 0x555
	add	r12, r2, #0x100
	ldrh	r0, [r12]		@ word 0x80
	ldrh	r3, [r12, #2]
	orr	r0, r0, r3, lsl #16
	ldrh	r1, [r12, #4]
	ldrh	r3, [r12, #6]
	orr	r1, r1, r3, lsl #16
	add	r12, r2, #0xA00
	mov	r3, #0xAA
	strh	r3, [r12, #0xAA]
	add	r12, r2, #0x500
	mov	r3, #0x55
	strh	r3, [r12, #0x54]
	add	r12, r2, #0xA00
	mov	r3, #0x90
	strh	r3, [r12, #0xAA]
	mov	r3, #0
	strh	r3, [r2]		@ Secured Silicon exit
	bx	lr
	.size hal_boot_flash_otp, . - hal_boot_flash_otp
