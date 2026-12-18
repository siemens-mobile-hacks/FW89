/* SPDX-License-Identifier: MIT */
/* The relocations only assembly makes: R_ARM_REL32 (to an import and to local data), R_ARM_PC24,
 * R_ARM_V4BX and R_ARM_JUMP24 to an import (a tail call to Thumb code, through the veneer). */
	.syntax unified
	.arm

	.section .data.asm_local, "aw"
	.align 2
asm_local:
	.word 1000

	.section .text.asm_rel32, "ax"
	.align 2
	.global asm_rel32
	.type asm_rel32, %function
asm_rel32:
	adr r1, 1f
	ldr r0, [r1]
	add r0, r0, r1          @ &core_value
	ldr r0, [r0]
	adr r3, 2f
	ldr r2, [r3]
	add r2, r2, r3          @ &asm_local
	ldr r2, [r2]
	add r0, r0, r2
	.reloc ., R_ARM_V4BX, asm_rel32
	bx lr
1:	.word core_value - 1b
2:	.word asm_local - 2b

	.section .text.asm_pc24, "ax"
	.align 2
	.global asm_pc24
	.type asm_pc24, %function
asm_pc24:
	push {r4, lr}
	mov r1, #6
	.reloc ., R_ARM_PC24, core_mul
	.word 0xebfffffe        @ bl core_mul, the old relocation
	pop {r4, pc}

	.section .text.asm_tail, "ax"
	.align 2
	.global asm_tail
	.type asm_tail, %function
asm_tail:
	mov r1, #50
	b core_add
