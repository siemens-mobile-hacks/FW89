/* SPDX-License-Identifier: MIT */
/*
 * The updater runs from SRAM, so that all of SDRAM can hold the update: the page table, the
 * program and its stack in SRAM; .bss, with the large buffers, in SDRAM's last MiB with the
 * vectors' page in its last 64 KiB (mapped at 0xFFFF0000). mem.h has SDRAM's other parts; build.sh
 * gives SDRAM_END.
 */
ENTRY(__start)

MEMORY {
	table (rw) : ORIGIN = 0x00080000, LENGTH = 16K
	sram (rwx) : ORIGIN = 0x00084000, LENGTH = 80K
	work (rw) : ORIGIN = SDRAM_END - 1M, LENGTH = 960K
}

STACK_SIZE = 8K;

SECTIONS {
	.table (NOLOAD) : { *(.table) } >table

	.text : {
		KEEP(*(.head))
		*(.text .text.*)
		*(.ramfunc .ramfunc.*)
		*(.rodata .rodata.*)
		. = ALIGN(4);
		*(.data .data.*)
		. = ALIGN(4);
		_image_end = .;
	} >sram

	.sram_noinit (NOLOAD) : ALIGN(4) { *(.sram_noinit .sram_noinit.*) } >sram

	_stack_top = ORIGIN(sram) + LENGTH(sram);
	ASSERT(ADDR(.sram_noinit) + SIZEOF(.sram_noinit) <= _stack_top - STACK_SIZE,
		"SRAM: no room for the stack")

	.bss (NOLOAD) : ALIGN(32) {
		_sbss = .;
		*(.bss .bss.* COMMON)
		. = ALIGN(4);
		_ebss = .;
	} >work

	/DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) }
}
