/* SPDX-License-Identifier: MIT */
/*
 * The line an uncaught exception prints (vm.c's report()): "Uncaught exception: CLASS: MESSAGE",
 * cut to fit line, whatever the class name's length.
 */
#pragma once

#include <stdio.h>

static inline void vm_report_line(char *line, size_t size, const char *class_name, int class_len,
        const char *message) {
	int n = snprintf(line, size, "Uncaught exception: %.*s", class_len, class_name);
	if (n < 0)
		n = 0;
	if ((size_t)n >= size)
		n = (int)size - 1;
	if (message && *message)
		snprintf(line + n, size - (size_t)n, ": %s", message);
}
