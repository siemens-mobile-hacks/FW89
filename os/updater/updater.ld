/* SPDX-License-Identifier: MIT */
/*
 * The updater runs from SRAM, so that all of SDRAM can hold the update: the page table, the
 * program and its stack in SRAM; .bss, with the large buffers, in SDRAM's last MiB with the
 * vectors' page in its last 64 KiB (mapped at 0xFFFF0000). mem.h has SDRAM's other parts; build.sh
 * gives SDRAM_END and TABLE. The SGOLD's drivers are larger: there the table is beside the vectors'
 * page, and the stack has its place.
 */
ENTRY(__start)

MEMORY {
	table (rw) : ORIGIN = TABLE, LENGTH = 16K
	sram (rwx) : ORIGIN = 0x00084000, LENGTH = 80K
	work (rw) : ORIGIN = SDRAM_END - 1M, LENGTH = 960K
}

STACK_SIZE = 8K;
SRAM_START = 0x00080000;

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

	_stack_top = TABLE == SRAM_START ? ORIGIN(sram) + LENGTH(sram) : ORIGIN(sram);
	_stack_low = TABLE == SRAM_START ? ADDR(.sram_noinit) + SIZEOF(.sram_noinit) : SRAM_START;
	ASSERT(_stack_low <= _stack_top - STACK_SIZE, "SRAM: no room for the stack")

	.bss (NOLOAD) : ALIGN(32) {
		_sbss = .;
		*(.bss .bss.* COMMON)
		. = ALIGN(4);
		_ebss = .;
	} >work

	/DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) }
}
