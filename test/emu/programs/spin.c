/* SPDX-License-Identifier: MIT */
/* "spin": prints once, then loops without calling anything: Ctrl-C has to force it out. */
#include <stdio.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("spin", "1.0");

int main(void) {
	printf("spin: spinning\n");
	fflush(stdout);
	for (volatile unsigned i = 0;; i++)
		;
}
