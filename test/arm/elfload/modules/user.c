/* SPDX-License-Identifier: MIT */
/* A program using the library of lib.c, at least the version it names (USER_NEEDS). */
#include <stdio.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("user", "1.0");
FW89_REQUIRES("mylib", USER_NEEDS);

extern int mylib_twice(int x);
extern int mylib_counter;

#ifdef PAD
static const char pad[PAD] = {1};
static volatile unsigned index_in_pad;
#endif

int main(void) {
#ifdef PAD
	if (!pad[index_in_pad])
		return 1;
#endif
	int a = mylib_twice(21);
	printf("lib %d %d\n", a, mylib_counter);
	return 0;
}
