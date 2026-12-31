/* SPDX-License-Identifier: MIT */
/* Initialised data that doesn't end on a word. */
#include <stdio.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("tail", "1.0");

static volatile unsigned char tail[7] = {1, 2, 3, 4, 5, 6, 7};

int main(void) {
	printf("tail %d %d %d %d %d %d %d\n", tail[0], tail[1], tail[2], tail[3], tail[4], tail[5],
	        tail[6]);
	return 0;
}
