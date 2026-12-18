/* SPDX-License-Identifier: MIT */
/*
 * The relocatable link of a module (ld -r, tools/sdk/fw89pkg.py, D111): one output section of
 * each kind, which the phone's linker (lib/elfload) places, and the module's records. Exception
 * tables are dropped: modules are built without unwind tables (fw89pkg.py flags).
 */
SECTIONS
{
	.text : { *(.text .text.* .glue_7 .glue_7t .vfp11_veneer .v4_bx) }
	.fw89.hot : { *(.fw89.hot .fw89.hot.*) }
	.rodata : { *(.rodata .rodata.*) }
	.data : { *(.data .data.*) }
	.bss : { *(.bss .bss.* COMMON) }
	.fw89.manifest : { KEEP(*(.fw89.manifest)) }
	.fw89.exports : { KEEP(*(.fw89.exports)) }
	/DISCARD/ : { *(.ARM.exidx* .ARM.extab* .comment .note.* .gnu.attributes) }
}
