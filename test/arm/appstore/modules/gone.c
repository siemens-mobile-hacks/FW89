/* SPDX-License-Identifier: MIT */
/* Imports a core function the next core (storerun --core-id 2) no longer has. */
#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("gone", "1.0");

extern int gone_in_v2(void);

int main(void) {
	return gone_in_v2();
}
