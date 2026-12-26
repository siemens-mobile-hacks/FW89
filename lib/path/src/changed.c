/* SPDX-License-Identifier: MIT */
#include <stdatomic.h>
#include <stddef.h>

#include "path/changed.h"

static void (*_Atomic listener)(const char *path);

void path_changed(const char *path) {
	void (*fn)(const char *path) = atomic_load(&listener);
	if (fn)
		fn(path);
}

void path_on_changed(void (*fn)(const char *path)) {
	atomic_store(&listener, fn);
}
