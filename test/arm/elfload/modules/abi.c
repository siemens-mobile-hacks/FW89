/* SPDX-License-Identifier: MIT */
/* A program passing a versioned SDK structure (struct fw89_app_definition) to the core. */
#include <stdio.h>

#include <fw89/app.h>
#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("abi", "1.0");
FW89_REQUIRES("core", "0.44");

extern int core_take_app(const struct fw89_app_definition *app);

static const struct fw89_app_definition app = {.id = "abi", .name = "ABI"};

int main(void) {
	printf("took %d\n", core_take_app(&app));
	return 0;
}
