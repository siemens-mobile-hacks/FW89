/* SPDX-License-Identifier: MIT */
/* A library LIB (version VER) that may use another one (NEEDS, its function NEEDS_FN). */
#include <fw89/package.h>

FW89_LIBRARY(LIB, VER);
/* Expands FN before FW89_EXPORT stringizes it. */
#define EXPORT(symbol) FW89_EXPORT(symbol)
EXPORT(FN);
#ifdef NEEDS
FW89_REQUIRES(NEEDS, "1.0");
extern int NEEDS_FN(int x);
#endif

int FN(int x) {
#ifdef NEEDS
	return NEEDS_FN(x) + 1;
#else
	return x + 1;
#endif
}
