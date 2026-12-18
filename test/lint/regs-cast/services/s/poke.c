// SPDX-License-Identifier: MIT
#include <stdint.h>

void poke(void) {
	*(volatile uint32_t *)0xF4C00018u = 1;
}
