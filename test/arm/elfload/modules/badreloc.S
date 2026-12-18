/* SPDX-License-Identifier: MIT */
/* A relocation the phone's linker doesn't apply (MOVW, which the ARM926 lacks anyway). */
	.syntax unified
	.arm
	.section .text.main, "ax"
	.global main
	.type main, %function
main:
	.reloc ., R_ARM_MOVW_ABS_NC, core_value
	.word 0
	bx lr

	.section .fw89.manifest, "a"
	.asciz "name=badreloc"
	.asciz "version=1.0"
	.asciz "kind=console"
	.asciz "entry=main"
	.asciz "sdk=0.44"
