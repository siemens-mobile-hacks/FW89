/* SPDX-License-Identifier: MIT */
/* "leak N": allocates N blocks of 64 KiB and never frees them; the runner frees them at exit. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("leak", "1.0");

int main(int argc, char **argv) {
	int n = argc > 1 ? atoi(argv[1]) : 4, got = 0;
	for (int i = 0; i < n; i++) {
		char *p = malloc(64 * 1024);
		if (!p)
			break;
		memset(p, i, 64 * 1024);
		got++;
	}
	printf("leak: %d blocks\n", got);
	return 0;
}
