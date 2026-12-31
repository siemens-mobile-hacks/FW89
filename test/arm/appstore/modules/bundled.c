/* SPDX-License-Identifier: MIT */
/* An app's program in a bundle with its own library (textlib) and files. */
#include <stdio.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM(NAME, "1.0");
FW89_REQUIRES("textlib", "1.0");

extern int textlib_fn(int x);

int main(void) {
	printf("%s %d\n", NAME, textlib_fn(1));
	return 0;
}
