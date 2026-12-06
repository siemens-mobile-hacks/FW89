/* SPDX-License-Identifier: MIT */
/*
 * Bare-metal test programs in FW89's firmware slot. Based on the bsp's lib/ld/flash.ld (MIT).
 * fw89img mkimage fills 0xA0080000-0xA00800FF (tools/fw89img/README.md), so the code starts at
 * 0xA0080100. SDRAM isn't set up at the handover (doc/hw/boot-handover.md), so all RAM is
 * internal SRAM. Linked with the bsp's BOOT_CUSTOM start code: .sram functions are copied
 * together with .data.
 */
ENTRY(start)

/* Explicit program headers keep the ELF headers out of the loaded segments. */
PHDRS {
	text PT_LOAD FLAGS(5);
	data PT_LOAD FLAGS(6);
	bss PT_LOAD FLAGS(6);
}

MEMORY {
	slot (rx) : ORIGIN = 0xA0080100, LENGTH = 1M - 0x100
	sram (rwx) : ORIGIN = 0x00080000, LENGTH = 96K
}

SECTIONS {
	.text : {
		KEEP(*(.boot.header))
		*(.startup)
		*(.text*)
		. = ALIGN(4);
		*(.rodata*)
		. = ALIGN(4);
	} >slot :text

	.preinit_array : {
		. = ALIGN(4);
		__preinit_array_start = .;
		KEEP(*(.preinit_array))
		__preinit_array_end = .;
	} >slot :text
	.init_array : {
		. = ALIGN(4);
		__init_array_start = .;
		KEEP(*(SORT(.init_array.*)))
		KEEP(*(.init_array))
		__init_array_end = .;
	} >slot :text
	.fini_array : {
		. = ALIGN(4);
		__fini_array_start = .;
		KEEP(*(.fini_array))
		KEEP(*(SORT(.fini_array.*)))
		__fini_array_end = .;
	} >slot :text
	.ARM.extab : {
		*(.ARM.extab*)
	} >slot :text
	.ARM.exidx : {
		__exidx_start = .;
		*(.ARM.exidx*)
		__exidx_end = .;
	} >slot :text

	.data ORIGIN(sram) + 0x4000 : {
		_data = .;
		*(.data*)
		*(.ramtext*)
		*(.sram)
		*(.sram.*)
		. = ALIGN(4);
		_edata = .;
	} >sram AT>slot :data
	_data_loadaddr = LOADADDR(.data);

	.signature : {
		KEEP(*(.signature))
	} >slot :text

	.bss (NOLOAD) : {
		*(.bss*)
		*(COMMON)
		. = ALIGN(4);
		_ebss = .;
	} >sram :bss

	.noinit (NOLOAD) : {
		*(.noinit*)
		*(.sram_noinit*)
	} >sram :bss

	/DISCARD/ : { *(.eh_frame) }

	. = ALIGN(4);
	end = .;
}

PROVIDE(_stack_irq = ORIGIN(sram) + 0x4000);
PROVIDE(_stack_fiq = _stack_irq - 0x1000);
PROVIDE(_stack_abt = _stack_fiq - 0x1000);
PROVIDE(_stack_und = _stack_abt - 0x400);
PROVIDE(_stack_svc = _stack_und - 0x400);
PROVIDE(_stack_sys = _stack_svc - 0x400);
PROVIDE(boot_entry = _start);
