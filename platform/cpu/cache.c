/* SPDX-License-Identifier: MIT */
#include <hal/os.h>
#include <platform/cache.h>

void cache_code_sync(const void *addr, size_t len) {
	hal_code_sync(addr, len);
}
