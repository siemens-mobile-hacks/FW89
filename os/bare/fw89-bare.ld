/* SPDX-License-Identifier: MIT */
/*
 * Linker script of the bare-metal image (task T1.3; doc/architecture.md section 4, "Image layout"
 * and "Memory map at run time").
 *
 * - .text runs in place from the fw region at 0xA0080000. Its first 0x100 bytes are only
 *   reserved: fw89img mkimage writes the trampoline, the 0x38 pointer, "CJKT" and the FW89
 *   header there. The bootcore's service header follows at 0x100, and again at 0xFE00 for the
 *   bootcores that read it there (platform/power/bootsvc.c, doc/hw/uart-boot.md facts 29-31);
 *   head.S's entry, __start, is at 0xA0080110, with the hook's code after it in the first erase
 *   block, as in the NuttX image's link script.
 * - .ramfunc is stored in flash and runs from SRAM; hal_boot_early() copies it.
 * - .data and .bss live in SDRAM; the bare program initialises them (bare_init_ram()). The
 *   exception stacks are in .bss.
 * - The early stack is at the top of SRAM; it stays the program's stack.
 */
ENTRY(__start)

MEMORY {
	flash (rx) : ORIGIN = 0xA0080000, LENGTH = 0xF00000
	sram (rwx) : ORIGIN = 0x00080000, LENGTH = 96K
	sdram (rw) : ORIGIN = 0xA8000000, LENGTH = DEFINED(_small_sdram) ? 8M : 16M
}

BOOT_STACK_SIZE = 8K;

SECTIONS {
	.text : {
		_fw89_header = .;
		. = 0x100;
		KEEP(*(.fw89.bootsvc))
		. = 0x110;
		KEEP(*(.head))
		*platform_power_bootsvc.c.o(.text .text.* .rodata .rodata.*)
		*platform_power_eelite.c.o(.text .text.* .rodata .rodata.*)
		*third_party_sieeeprom_src_sieeeprom.c.o(.text .text.* .rodata .rodata.*)
		. = 0xFE00;
		KEEP(*(.fw89.bootsvc_fe00))
		*(.text .text.*)
		*(.rodata .rodata.*)
		. = ALIGN(4);
		/* HAL test suites (test/hal/haltest.h), in link order. */
		_shaltest_suites = .;
		KEEP(*(.haltest_suites))
		_ehaltest_suites = .;
	} >flash

	.ARM.exidx : {
		*(.ARM.exidx .ARM.exidx.*)
	} >flash

	.ramfunc : ALIGN(4) {
		_sramfunc = .;
		*(.ramfunc .ramfunc.*)
		. = ALIGN(4);
		_eramfunc = .;
	} >sram AT>flash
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
	} >sdram AT>flash
	_eronly = LOADADDR(.data);

	.bss (NOLOAD) : ALIGN(4) {
		_sbss = .;
		*(.bss .bss.* COMMON)
		. = ALIGN(4);
		_ebss = .;
	} >sdram
}
