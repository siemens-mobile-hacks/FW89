/* SPDX-License-Identifier: MIT */
/* A program importing a name the core doesn't export. */
#include <fw89/package.h>

FW89_CONSOLE("missing", "1.0");

extern int core_missing(void);

int main(void) {
	return core_missing();
}
