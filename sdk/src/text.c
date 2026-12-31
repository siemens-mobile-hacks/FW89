/* SPDX-License-Identifier: MIT */
/* Names in the library's order (fw89/app.h), on lib/text. */
#include <stdbool.h>

#include <text/text.h>

#include <fw89/app.h>

int fw89_name_compare(const char *a, const char *b) {
	return tx_collate(a, b);
}

bool fw89_name_equals(const char *a, const char *b) {
	while (*a && *b)
		if (tx_fold(tx_utf8_next(&a)) != tx_fold(tx_utf8_next(&b)))
			return false;
	return !*a && !*b;
}
