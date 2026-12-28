/* SPDX-License-Identifier: MIT */
/* The ssh package is installed, for the Bluetooth screen's SSH pages. */
#include <stdbool.h>
#include <string.h>

bool __real_fw89_store_has(const char *name);
bool __wrap_fw89_store_has(const char *name);
bool __wrap_fw89_store_has(const char *name) {
	return !strcmp(name, "ssh") || __real_fw89_store_has(name);
}
