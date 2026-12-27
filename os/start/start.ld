/* SPDX-License-Identifier: MIT */
/* The SGOLD phones' Start piece (start.S), linked where it runs. */
ENTRY(start_piece)
SECTIONS
{
	.text 0xA0080000 : { *(.text) }
	/DISCARD/ : { *(.ARM.attributes) *(.data) *(.bss) }
}
