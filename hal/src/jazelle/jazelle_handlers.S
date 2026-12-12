/* SPDX-License-Identifier: MIT */
/*
 * Jazelle DBX for the Java VM (hal/include/hal/jazelle_vm.h, doc/java.md "Jazelle"): the
 * entries 0xFE and 0xFF and the special handlers of the VM's dispatch table (table + 0x400),
 * which phoneME's patch 0014 names.
 *
 * At a bytecode boundary the interpreter keeps r5 (the table), r6 (the Java stack, upward,
 * pointing at the next free word), r7 (the locals), r8, r11, sp and lr (the bytecode); r9,
 * r10 and r12 are free, and the hardware does not use r9-r11. In Jazelle state r0-r3 may hold
 * the top of the stack and r5's low bits say how much (doc/hw/stock-java.md fact 2).
 */
	.syntax unified
	.arm
	.text

	.equ ST_JMCR_ON, 0
	.equ ST_JMCR_NOW, 4
	.equ ST_ARRAY, 8
	.equ ST_NULL, 12
	.equ ST_BOUNDS, 16
	.equ ST_FATAL, 20
	.equ ST_CONFIG_CALLS, 24
	.equ ST_DISABLED, 28
	.equ ST_SPILLS, 32
	.equ ST_NULLS, 36
	.equ ST_BOUNDS_COUNT, 40

	.equ CACHE_COUNT, 0x1c		/* r5 bits 2-4: stack words held in r0-r3 */
	.equ PSR_I, 0x80

	/* enum hal_jazelle_vm_fatal */
	.equ FATAL_IMPDEP1, 1
	.equ FATAL_IMPDEP2, 2
	.equ FATAL_UNUSED, 3
	.equ FATAL_PREFETCH, 4
	.equ FATAL_SPILL, 5

	.macro count field
	ldr	r12, =hal_jazelle_vm_state
	ldr	r9, [r12, #\field]
	add	r9, r9, #1
	str	r9, [r12, #\field]
	.endm

/* Entry 0xFE: the spill below hands back here; phoneME has no such bytecode otherwise. */
	.global hal_jazelle_vm_impdep1
	.type hal_jazelle_vm_impdep1, %function
hal_jazelle_vm_impdep1:
	adr	r12, jz_spill_byte
	cmp	lr, r12
	beq	jz_spill_done
	mov	r0, #FATAL_IMPDEP1
	b	jz_fatal
	.size hal_jazelle_vm_impdep1, . - hal_jazelle_vm_impdep1

	.global hal_jazelle_vm_impdep2
	.type hal_jazelle_vm_impdep2, %function
hal_jazelle_vm_impdep2:
	mov	r0, #FATAL_IMPDEP2
	b	jz_fatal
	.size hal_jazelle_vm_impdep2, . - hal_jazelle_vm_impdep2

/* + 0x400: a null array reference. The VM throws NullPointerException at lr. */
	.global hal_jazelle_vm_null
	.type hal_jazelle_vm_null, %function
hal_jazelle_vm_null:
	count	ST_NULLS
	adr	r10, 1f
	b	jz_spill
1:	ldr	r12, =hal_jazelle_vm_state
	ldr	pc, [r12, #ST_NULL]
	.size hal_jazelle_vm_null, . - hal_jazelle_vm_null

/* + 0x404: an index out of the array's bounds: ArrayIndexOutOfBoundsException at lr. */
	.global hal_jazelle_vm_bounds
	.type hal_jazelle_vm_bounds, %function
hal_jazelle_vm_bounds:
	count	ST_BOUNDS_COUNT
	adr	r10, 1f
	b	jz_spill
1:	ldr	r12, =hal_jazelle_vm_state
	ldr	pc, [r12, #ST_BOUNDS]
	.size hal_jazelle_vm_bounds, . - hal_jazelle_vm_bounds

	.global hal_jazelle_vm_unused
	.type hal_jazelle_vm_unused, %function
hal_jazelle_vm_unused:
	mov	r0, #FATAL_UNUSED
	b	jz_fatal
	.size hal_jazelle_vm_unused, . - hal_jazelle_vm_unused

/* + 0x40C: Jazelle state resumed with JE clear, which hal_jazelle_vm_preempt() does from the
   VM's tick. The bytecode at lr and everything after it run in software until the next
   hal_jazelle_vm_resume(), so the interpreter sees the tick at its next branch. */
	.global hal_jazelle_vm_disabled
	.type hal_jazelle_vm_disabled, %function
hal_jazelle_vm_disabled:
	count	ST_DISABLED
	adr	r10, jz_software
	b	jz_spill
	.size hal_jazelle_vm_disabled, . - hal_jazelle_vm_disabled

/* + 0x410: BXJ with the configuration invalid (JOSCR.CV clear; the hardware sets it on the
   way in). The stock's answer (doc/hw/stock-java.md fact 5): JMCR, the array layout in c3,
   c0 = 0; then BXJ again to the same bytecode, its software handler as the fallback. JE is
   set even after a preempt (the spill needs it); the next tick clears it again. */
	.global hal_jazelle_vm_config
	.type hal_jazelle_vm_config, %function
hal_jazelle_vm_config:
	count	ST_CONFIG_CALLS
	ldr	r9, [r12, #ST_JMCR_ON]
	mcr	p14, 7, r9, c2, c0, 0
	ldr	r9, [r12, #ST_ARRAY]
	mcr	p14, 7, r9, c3, c0, 0
	mov	r9, #0
	mcr	p14, 7, r9, c0, c0, 0
	ldrb	r12, [lr]
	mov	r9, r5, lsr #10
	mov	r9, r9, lsl #10
	ldr	r12, [r9, r12, lsl #2]
	bxj	r12
	.size hal_jazelle_vm_config, . - hal_jazelle_vm_config

	.global hal_jazelle_vm_prefetch
	.type hal_jazelle_vm_prefetch, %function
hal_jazelle_vm_prefetch:
	mov	r0, #FATAL_PREFETCH
	b	jz_fatal
	.size hal_jazelle_vm_prefetch, . - hal_jazelle_vm_prefetch

/* The bytecode at lr in its software handler: Jazelle handed it back. */
jz_software:
	ldrb	r12, [lr]
	ldr	pc, [r5, r12, lsl #2]

/* Puts the stack the hardware holds in r0-r3 into memory, then goes to r10 with r5 the
   table's address and r6 past the stack's top; lr is kept. The way is the stock's (fact 6):
   with JE set, BXJ to a single impdep1, which the hardware hands to entry 0xFE after the
   spill. Interrupts stay off for those few instructions, so the tick cannot clear JE between
   setting it and the BXJ. JMCR is then what the VM last asked for (jmcr_now). */
jz_spill:
	tst	r5, #CACHE_COUNT
	beq	jz_spilled
	count	ST_SPILLS
	mrs	r12, cpsr
	push	{r12}
	orr	r12, r12, #PSR_I
	msr	cpsr_c, r12
	mov	r9, lr
	ldr	r12, =hal_jazelle_vm_state
	ldr	r12, [r12, #ST_JMCR_ON]
	mcr	p14, 7, r12, c2, c0, 0
	adr	lr, jz_spill_byte
	adr	r12, jz_spill_failed
	bxj	r12
jz_spill_done:
	ldr	r12, =hal_jazelle_vm_state
	ldr	r12, [r12, #ST_JMCR_NOW]
	mcr	p14, 7, r12, c2, c0, 0
	mov	lr, r9
	pop	{r12}
	msr	cpsr_c, r12
jz_spilled:
	mov	r5, r5, lsr #10
	mov	r5, r5, lsl #10
	mov	pc, r10
jz_spill_failed:
	pop	{r12}
	msr	cpsr_c, r12
	mov	lr, r9
	mov	r0, #FATAL_SPILL
	/* fall through */

/* r0: enum hal_jazelle_vm_fatal. The VM's fatal error with the bytecode's address; no return. */
jz_fatal:
	mov	r1, lr
	ldr	r12, =hal_jazelle_vm_state
	ldr	pc, [r12, #ST_FATAL]

	.ltorg

/* What the spill runs in Jazelle state: impdep1, read through the instruction side. */
	.align 2
jz_spill_byte:
	.byte 0xfe, 0xfe, 0xfe, 0xfe
