/* SPDX-License-Identifier: MIT */
#include <hal/tcm.h>
#include <platform/fastmem.h>
#include <stdatomic.h>

static atomic_flag taken = ATOMIC_FLAG_INIT;

void *fastmem_claim(size_t *size) {
	if (atomic_flag_test_and_set(&taken))
		return NULL;
	void *mem = hal_dtcm_on();
	if (!mem)
		atomic_flag_clear(&taken);
	*size = HAL_DTCM_SIZE;
	return mem;
}

void fastmem_release(void *mem) {
	if (mem)
		atomic_flag_clear(&taken);
}
