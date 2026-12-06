/* SPDX-License-Identifier: MIT */
/* Minimal checks for the lib/ host tests: count failures, keep going, exit non-zero at the end. */
#ifndef FW89_TEST_LIB_CHECK_H
#define FW89_TEST_LIB_CHECK_H

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

#define CHECK_INT(a, b)                                                                         \
	do {                                                                                        \
		long long a_ = (long long)(a), b_ = (long long)(b);                                     \
		if (a_ != b_) {                                                                         \
			fprintf(stderr, "%s:%d: %s == %lld, expected %s == %lld\n", __FILE__, __LINE__, #a, \
			        a_, #b, b_);                                                                \
			failures++;                                                                         \
		}                                                                                       \
	} while (0)

#define CHECK_STR(a, b)                                                                           \
	do {                                                                                          \
		const char *a_ = (a), *b_ = (b);                                                          \
		if (strcmp(a_, b_) != 0) {                                                                \
			fprintf(stderr, "%s:%d: %s is \"%s\", expected \"%s\"\n", __FILE__, __LINE__, #a, a_, \
			        b_);                                                                          \
			failures++;                                                                           \
		}                                                                                         \
	} while (0)

static inline int check_result(const char *name) {
	if (failures)
		fprintf(stderr, "%s: %d check(s) failed\n", name, failures);
	else
		printf("%s: all checks passed\n", name);
	return failures ? 1 : 0;
}

#endif
