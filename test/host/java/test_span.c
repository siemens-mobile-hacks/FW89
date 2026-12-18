/* SPDX-License-Identifier: MIT */
/* The natives' bounds checks (span.h) and the uncaught-exception line (vm_report.h) with the
   values a MIDlet can pass: sums that wrap an int, and a class name longer than the line. */
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "span.h"
#include "vm_report.h"

static int failed;

#define CHECK(c)                                                    \
	do {                                                            \
		if (!(c)) {                                                 \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			failed++;                                               \
		}                                                           \
	} while (0)

int main(void) {
	/* Native.read/write (J5): off + len wrapped past INT_MAX passed before. */
	CHECK(java_span_ok(0, 16, 16));
	CHECK(java_span_ok(16, 0, 16));
	CHECK(!java_span_ok(1, 16, 16));
	CHECK(!java_span_ok(0x7FFFFFF7, 0x7FFFFFF7, 16));
	CHECK(!java_span_ok(INT_MAX, 1, INT_MAX));
	CHECK(!java_span_ok(-1, 1, 16));
	CHECK(!java_span_ok(0, -1, 16));

	/* Native.flush (J4): (h - 1) * scan wrapped. */
	CHECK(java_rows_ok(0, 2, 4, 4, 8));
	CHECK(!java_rows_ok(0, 2, 4, 4, 7));
	CHECK(!java_rows_ok(0, 257, 0x800000, 1, 1));
	CHECK(!java_rows_ok(0, INT_MAX, INT_MAX, 1, INT_MAX));
	CHECK(!java_rows_ok(0, 1, 1, 2, 16));
	CHECK(!java_rows_ok(0, 0, 4, 4, 16));

	/* report() (J3): a class name longer than the line. */
	char guard_before[16], line[160], guard_after[16];
	memset(guard_before, 0x5a, sizeof(guard_before));
	memset(guard_after, 0x5a, sizeof(guard_after));
	char name[201];
	memset(name, 'a', 200);
	name[200] = 0;
	vm_report_line(line, sizeof(line), name, 200, "boom");
	CHECK(strlen(line) == sizeof(line) - 1);
	CHECK(strncmp(line, "Uncaught exception: aaa", 23) == 0);
	for (size_t i = 0; i < sizeof(guard_after); i++)
		CHECK(guard_before[i] == 0x5a && guard_after[i] == 0x5a);
	vm_report_line(line, sizeof(line), "java.lang.Error", 15, "boom");
	CHECK(strcmp(line, "Uncaught exception: java.lang.Error: boom") == 0);

	if (failed)
		return 1;
	printf("test_span: ok\n");
	return 0;
}
