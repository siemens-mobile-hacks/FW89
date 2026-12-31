/* SPDX-License-Identifier: MIT */
/* "huge": 24 MiB of data, more than any phone has: loading it fails with a message. */
#include <stdio.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("huge", "1.0");

static char big[24 << 20];

int main(void) {
	big[0] = 1;
	printf("huge: loaded\n");
	return big[0];
}
