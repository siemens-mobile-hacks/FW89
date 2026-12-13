/* SPDX-License-Identifier: MIT */
/*
 * Linker script of the RAM-boot bare-metal image (os/bare/build.sh --ram; doc/ramboot.md): as
 * fw89-bare.ld, but everything is in SDRAM from 0xA8000000. boot.sh loads the image at 0xB0000000,
 * where the bsp's preloader maps SDRAM, and head.S moves the window to 0xA8000000 first thing.
 * tools/ramboot/mkram.py fills in the first 0x100 bytes. .data is used in place.
 */
ENTRY(__start)

MEMORY {
	sram (rwx) : ORIGIN = 0x00080000, LENGTH = 96K
	sdram (rwx) : ORIGIN = 0xA8000000, LENGTH = DEFINED(_small_sdram) ? 8M : 16M
}

BOOT_STACK_SIZE = 8K;

SECTIONS {
	.text : {
		_fw89_header = .;
		. = 0x100;
		KEEP(*(.head))
		*(.text .text.*)
		*(.rodata .rodata.*)
		. = ALIGN(4);
		_shaltest_suites = .;
		KEEP(*(.haltest_suites))
		_ehaltest_suites = .;
	} >sdram

	.ARM.exidx : {
		*(.ARM.exidx .ARM.exidx.*)
	} >sdram

	.ramfunc : ALIGN(4) {
		_sramfunc = .;
		*(.ramfunc .ramfunc.*)
		. = ALIGN(4);
		_eramfunc = .;
	} >sram AT>sdram
	_framfunc = LOADADDR(.ramfunc);

	.sram_noinit (NOLOAD) : ALIGN(4) {
		*(.sram_noinit .sram_noinit.*)
	} >sram

	_boot_stack_top = ORIGIN(sram) + LENGTH(sram);
	ASSERT(ADDR(.sram_noinit) + SIZEOF(.sram_noinit) <= _boot_stack_top - BOOT_STACK_SIZE,
		"SRAM: no room for the boot stack")

	.data : ALIGN(4) {
		_sdata = .;
		*(.data .data.*)
		. = ALIGN(4);
		_edata = .;
	} >sdram
	_eronly = LOADADDR(.data);

	.bss (NOLOAD) : ALIGN(4) {
		_sbss = .;
		*(.bss .bss.* COMMON)
		. = ALIGN(4);
		_ebss = .;
	} >sdram
}
