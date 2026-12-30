/* SPDX-License-Identifier: MIT */
/*
 * A library (sdk/guide.md): functions for other packages, which import them by name from
 * "textutil" (fw89pkg.py elf --lib textutil.so). Only what FW89_EXPORT names is visible.
 */
#include <ctype.h>
#include <string.h>

#include <fw89/package.h>

#include "textutil.h"

FW89_LIBRARY(FW89_APP_NAME, FW89_APP_VERSION);
FW89_EXPORT(textutil_reverse);
FW89_EXPORT(textutil_upper);

static void swap(char *a, char *b) {
	char t = *a;
	*a = *b;
	*b = t;
}

void textutil_reverse(char *s) {
	for (size_t i = 0, n = strlen(s); i < n / 2; i++)
		swap(&s[i], &s[n - 1 - i]);
}

void textutil_upper(char *s) {
	for (; *s; s++)
		*s = (char)toupper((unsigned char)*s);
}
