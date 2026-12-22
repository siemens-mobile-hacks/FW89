/* SPDX-License-Identifier: MIT */
/* A library: a function and a variable for other modules, a local function that stays hidden. */
#include <fw89/package.h>

FW89_LIBRARY("mylib", "1.5");
FW89_EXPORT(mylib_twice);
FW89_EXPORT(mylib_counter);

extern int core_mul(int a, int b);

int mylib_counter;

#ifdef PAD
static const char pad[PAD] = {1};
static volatile unsigned index_in_pad = 1;
#endif

__attribute__((noinline)) int mylib_hidden(int x) {
#ifdef PAD
	x += pad[index_in_pad];
#endif
	return x;
}

int mylib_twice(int x) {
	mylib_counter++;
	return core_mul(mylib_hidden(x), 2);
}
