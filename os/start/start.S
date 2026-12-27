/* SPDX-License-Identifier: MIT */
/*
 * The Start piece of the SGOLD phones: the sector at 0xA0080000, written once per phone and the
 * same in every build of FW89 (doc/sgold-start.md). It holds what the bootcore looks for there, the
 * cable's service hook, and the jump into the firmware's body at 0xA0840000, whose header says
 * where that starts. tools/sgold/contract.py has the hash of these bytes: whoever changes one makes
 * a new Start, which every phone has to get once.
 *
 * Only assembly, so that no compiler version changes it. It runs in the flash with the bootcore's
 * clocks (26 MHz), without RAM or, but for the hook, a stack.
 */
	.syntax	unified
	.arch	armv5te
	.arm

	.equ	NUMBER, 1
	.equ	BODY_FORMAT, 1

	.equ	BODY, 0xA0840000
	/* Up to layout A's EELITE. The image's own limit is lower (tools/sgold/layout_plan.py): should it
	 * ever rise, no phone needs a new Start for it. */
	.equ	BODY_MAX, 0x7A0000
	.equ	SECTOR, 0x20000
	/* The body's header (tools/fw89img/README.md; from CONTRACT on tools/sgold/contract.py) */
	.equ	ENTRY, 0x04
	.equ	MAGIC, 0x40
	.equ	SIZE, 0x5C
	.equ	CONTRACT, 0xE0
	.equ	FORMAT, 0xE4
	.equ	CHECK, 0xFC
	.equ	HEADER_BYTES, 0x100

	.equ	USART0, 0xF1000000
	.equ	STM, 0xF4B00000
	.equ	STM_US, 0x001A1A14		@ as the stock: 26 MHz / 26
	.equ	TIM0, 0x10
	.equ	EDGE_US, 112500
	.equ	GPIO, 0xF4300000
	.equ	PIN_RX, 0x4C
	.equ	PIN_TX, 0x50
	.equ	PIN_WADOG, 0x118

	.text
	.global	start_piece
start_piece:
	/* For the bootcore: its jump, and the word it checks (doc/hw/flash-and-boot.md). */
	ldr	pc, [pc, #-4]
	.word	entry
	.org	start_piece + 0x38, 0xFF
	.word	start_piece
	.ascii	"CJKT"
	/* A header as FW89's images had it here, which the updaters of older installs ask for; its
	 * size only has to reach past the gap before the body and not past the end of any body. */
	.ascii	"FW89"
	.byte	2, 0
	.hword	1
	.word	0, 0
	.hword	0, 333
	.asciz	"s66full"
	.word	BODY - 0xA0080000 + HEADER_BYTES
	.org	start_piece + CONTRACT, 0xFF
	.ascii	"STRT"
	.hword	NUMBER, BODY_FORMAT
	.word	BODY
	/* The service hook's header (doc/hw/uart-boot.md facts 29-31). */
	.org	start_piece + 0x100, 0xFF
	.word	0x534C0200, boot_key, 0xFFFFFFFF
	.org	start_piece + 0x110, 0xFF

entry:
	ldr	r4, =BODY
	ldr	r8, =no_firmware
	ldr	r0, [r4, #MAGIC]
	ldr	r1, =0x39385746		@ "FW89"
	cmp	r0, r1
	ldreq	r0, [r4, #CONTRACT]
	ldreq	r1, =0x59444F42		@ "BODY"
	cmpeq	r0, r1
	bne	refuse
	ldr	r8, =new_format
	ldrh	r0, [r4, #FORMAT]
	cmp	r0, #BODY_FORMAT
	bne	refuse

	ldr	r8, =incomplete
	ldr	r5, [r4, #SIZE]
	ldr	r1, =BODY_MAX
	tst	r5, #3
	bne	refuse
	cmp	r5, #0x1000
	blo	refuse
	cmp	r5, r1
	bhi	refuse
	ldr	r6, [r4, #ENTRY]
	sub	r0, r6, r4
	tst	r0, #3
	bne	refuse
	cmp	r0, #HEADER_BYTES
	blo	refuse
	cmp	r0, r5
	bhs	refuse

	/* The sum over the header and the last 32 bytes of every sector and of the body: a write that
	 * was cut leaves one of them old or erased, and reading them takes about a millisecond. */
	mov	r0, #0
	mov	r1, r4
	add	r2, r4, #CHECK
1:	ldr	r3, [r1], #4
	add	r0, r3, r0, ror #31
	cmp	r1, r2
	blo	1b
	add	r5, r4, r5
	mov	r7, r4
2:	add	r7, r7, #SECTOR
	cmp	r7, r5
	movhi	r7, r5
	sub	r1, r7, #32
3:	ldr	r3, [r1], #4
	add	r0, r3, r0, ror #31
	cmp	r1, r7
	blo	3b
	cmp	r7, r5
	blo	2b
	ldr	r3, [r4, #CHECK]
	cmp	r0, r3
	bne	refuse
	bx	r6

/*
 * R8: why there is nothing to jump to. Says it on the serial line at 115200 and has the PMIC switch
 * the phone off, by moving its watchdog's pin too soon (doc/hw/watchdog.md). The CPU's own watchdog
 * stays as the boot ROM armed it: should the phone still be on after 3 s, it starts over.
 */
refuse:
	ldr	r5, =GPIO
	ldr	r0, =0x108
	str	r0, [r5]
	ldr	r4, =USART0
	mov	r0, #0x100
	str	r0, [r4]
	mov	r0, #1
	str	r0, [r4, #0x54]		@ autobaud detection off
	mov	r0, #0
	str	r0, [r4, #0x30]
	mov	r0, #0x1F
	str	r0, [r4, #0x58]
	mov	r0, #13			@ 26 MHz / 16 / 14 x 508 / 512
	str	r0, [r4, #0x14]
	mov	r0, #508
	str	r0, [r4, #0x18]
	ldr	r0, =0x8811
	str	r0, [r4, #0x10]
	mov	r0, #0x20
	str	r0, [r4, #0x50]
	mov	r0, #3
	str	r0, [r4, #0x40]
	str	r0, [r4, #0x44]
	mov	r0, #0x01
	str	r0, [r5, #PIN_RX]
	mov	r0, #0x10
	str	r0, [r5, #PIN_TX]

	ldr	r9, =prefix
	bl	puts
	mov	r9, r8
	bl	puts
	ldr	r9, =suffix
	bl	puts

	/* An edge every 112.5 ms, as the stock makes them to be switched off: the PMIC wants 0.45 s
	 * between two. The first wait lets the last characters out. */
	ldr	r4, =STM
	ldr	r0, =STM_US
	str	r0, [r4]
	ldr	r7, =EDGE_US
	ldr	r1, [r4, #TIM0]
	mov	r6, #0xD00
1:	str	r6, [r5, #PIN_WADOG]
2:	ldr	r0, [r4, #TIM0]
	sub	r0, r0, r1
	cmp	r0, r7
	blo	2b
	add	r1, r1, r7
	eor	r6, r6, #0x200
	b	1b

puts:
	ldrb	r0, [r9], #1
	cmp	r0, #0
	bxeq	lr
	mov	r2, #0x10000		@ then without it: a dead USART must not keep the phone on
1:	ldr	r1, [r4, #0x48]
	and	r1, r1, #0xF00
	cmp	r1, #0x800
	blo	2f
	subs	r2, r2, #1
	bne	1b
2:	str	r0, [r4, #0x20]
	b	puts

prefix:
	.asciz	"\r\nFW89 Start 1: "
suffix:
	.asciz	", switching off\r\n"
no_firmware:
	.asciz	"no firmware at A0840000"
new_format:
	.asciz	"this firmware needs a newer Start"
incomplete:
	.asciz	"the firmware is incomplete"
	.balign	4

/*
 * const uint8_t *boot_key(void), called by the bootcore: where the phone's boot key lies in EELITE,
 * block 52 or else 320, or NULL. EELITE is at FE0000 on layout A and at 20000 on layouts B
 * (doc/hw/sgold-flash.md). The bootcore checks the key itself. The format and what counts as damage
 * are those of third_party/sieeeprom (doc/format.md, SG layout).
 */
boot_key:
	push	{r4-r9, lr}
	mov	r9, #0
1:	tst	r9, #2
	ldreq	r4, =0xA0FE0000
	ldrne	r4, =0xA0020000
	tst	r9, #1
	moveq	r5, #52
	movne	r5, #320
	bl	find_key
	cmp	r0, #0
	popne	{r4-r9, pc}
	add	r9, r9, #1
	cmp	r9, #4
	blo	1b
	pop	{r4-r9, pc}

/* Block R5 of the EELITE at R4, if it holds 16 bytes that aren't all erased: R0, or 0. */
find_key:
	ldmia	r4, {r0-r3}
	ldr	r6, =0x494C4545		@ "EELI"
	cmp	r0, r6
	ldreq	r6, =0x00004554		@ "TE"
	cmpeq	r1, r6
	bne	5f
	movs	r6, r2, lsr #16
	bne	5f
	mvn	r6, r3			@ formatted or being reclaimed
	cmp	r6, #0x04
	blo	5f
	cmp	r6, #0x40
	bhs	5f

	/* The index: 16 bytes for each record, from the end down: state, id, size, offset. The state
	 * inverted: 0 free, from 1 allocated, 4 being written, 10 valid, 40 obsolete. */
	add	r8, r4, #SECTOR
	mov	r12, #0
1:	sub	r8, r8, #16
	add	r0, r4, #16
	cmp	r8, r0
	blo	5f
	ldmia	r8, {r0-r3}
	mvns	r6, r0
	beq	5f
	cmp	r6, #0x100
	bhs	5f
	cmp	r12, #0			@ nothing follows an unfinished record
	bne	5f
	cmp	r6, #0x10
	movlo	r12, #1
	cmp	r6, #0x04
	movlo	r2, #0
	cmp	r2, #SECTOR
	bhi	5f
	add	r7, r2, #3
	bics	r7, r7, #3
	beq	2f
	sub	r0, r8, r4
	cmp	r3, #16
	blo	5f
	cmp	r3, r0
	bhi	5f
	sub	r0, r0, r3
	cmp	r7, r0
	bhi	5f
2:	cmp	r6, #0x10
	blo	1b
	cmp	r6, #0x40
	bhs	1b
	bic	r1, r1, #0xFF000000
	cmp	r1, r5
	bne	1b

	cmp	r2, #0
	beq	5f
	add	r0, r4, r3
	add	r1, r0, r2
	ldrb	r1, [r1, #-1]		@ the version; from 80 on five more bytes stand before it
	tst	r1, #0x80
	subeq	r2, r2, #1
	subne	r2, r2, #6
	cmp	r2, #16
	blt	5f
	mov	r1, #16
3:	subs	r1, r1, #1
	bmi	5f
	ldrb	r3, [r0, r1]
	cmp	r3, #0xFF
	beq	3b
	bx	lr
5:	mov	r0, #0
	bx	lr
	.ltorg

	.org	start_piece + SECTOR, 0xFF
