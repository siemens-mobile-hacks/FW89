/* SPDX-License-Identifier: MIT */
/* A program that is mostly pointers, one relocation each. */
#include <stdio.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("table", "1.0");

static const char word[] = "table";
#define P4   word, word + 1, word + 2, word + 3
#define P16  P4, P4, P4, P4
#define P64  P16, P16, P16, P16
#define P256 P64, P64, P64, P64
const char *const table[] = {P256, P256, P256, P256};

int main(int argc, char **argv) {
	(void)argv;
	printf("%s %u\n", table[argc * 4], (unsigned)(sizeof(table) / sizeof(table[0])));
	return 0;
}
