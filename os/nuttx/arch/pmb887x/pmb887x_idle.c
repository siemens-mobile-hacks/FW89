/* SPDX-License-Identifier: MIT */
/* The idle thread's body: wait for interrupt (ARM926EJ-S CP15 c7, c0, 4). */
#include <nuttx/config.h>

#include <nuttx/arch.h>

void up_idle(void) {
	__asm__ volatile("mcr p15, 0, %0, c7, c0, 4" : : "r"(0) : "memory");
}
