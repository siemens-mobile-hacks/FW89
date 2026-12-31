/* SPDX-License-Identifier: MIT */
/* A program that passes a versioned structure to the core. */
#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("takes", "1.0");

int core_take_app(const void *app);

int main(void) {
	core_take_app("");
	return 7;
}
