/* SPDX-License-Identifier: MIT */
/* The library of bundled.c's bundle. */
#include <fw89/package.h>

FW89_LIBRARY("textlib", "1.0");
FW89_EXPORT(textlib_fn);

int textlib_fn(int x) {
	return x + 41;
}
