/* SPDX-License-Identifier: MIT */
/*
 * Calls into the VM's Jazelle handlers for their self-test (jazelle_selftest.c): enters a
 * handler with the interpreter's registers as a struct jz_call gives them; the handler's way
 * out (a table entry, a thrower, the fatal hook) is one of the exits below, which record the
 * registers and return to the caller.
 */
	.syntax unified
	.arm
	.text

	.equ C_R0, 0
	.equ C_R1, 4
	.equ C_R5, 8
	.equ C_R6, 12
	.equ C_R7, 16
	.equ C_LR, 20
	.equ C_TARGET, 24
	.equ C_SP, 28
	.equ C_EXIT, 32
	.equ C_CPSR, 36
	.equ C_SP_OUT, 40
	.equ C_OUT, 44			/* r0-r12, lr at the exit */

	.global hal_jazelle_vm_call
	.type hal_jazelle_vm_call, %function
hal_jazelle_vm_call:
	push	{r4-r11, lr}
	ldr	r1, =jz_call_ctx
	str	r0, [r1]
	str	sp, [r0, #C_SP]
	ldr	r5, [r0, #C_R5]
	ldr	r6, [r0, #C_R6]
	ldr	r7, [r0, #C_R7]
	ldr	lr, [r0, #C_LR]
	ldr	r12, [r0, #C_TARGET]
	ldr	r1, [r0, #C_R1]
	ldr	r0, [r0, #C_R0]
	bx	r12
	.size hal_jazelle_vm_call, . - hal_jazelle_vm_call

	.macro exit name, n
	.global \name
	.type \name, %function
\name:
	stmfd	sp!, {r0-r12, lr}
	mov	r0, #\n
	b	jz_call_exit
	.size \name, . - \name
	.endm

	exit hal_jazelle_vm_call_table, 1
	exit hal_jazelle_vm_call_null, 2
	exit hal_jazelle_vm_call_bounds, 3
	exit hal_jazelle_vm_call_fatal, 4

jz_call_exit:
	ldr	r1, =jz_call_ctx
	ldr	r1, [r1]
	str	r0, [r1, #C_EXIT]
	mrs	r0, cpsr
	str	r0, [r1, #C_CPSR]
	add	r1, r1, #C_OUT
	mov	r2, #14
1:	ldr	r3, [sp], #4
	str	r3, [r1], #4
	subs	r2, r2, #1
	bne	1b
	ldr	r1, =jz_call_ctx
	ldr	r1, [r1]
	str	sp, [r1, #C_SP_OUT]
	ldr	sp, [r1, #C_SP]
	pop	{r4-r11, pc}

	.ltorg

	.bss
	.align 2
jz_call_ctx:
	.space 4
