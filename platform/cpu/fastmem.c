/* SPDX-License-Identifier: MIT */
#include <hal/os.h>
#include <hal/tcm.h>
#include <platform/fastmem.h>
#include <stdbool.h>

static volatile bool taken;

void *fastmem_claim(size_t *size) {
	hal_irqstate_t state = hal_irq_save();
	bool busy = taken;
	taken = true;
	hal_irq_restore(state);
	if (busy)
		return NULL;
	void *mem = hal_dtcm_on();
	if (!mem)
		taken = false;
	*size = HAL_DTCM_SIZE;
	return mem;
}

void fastmem_release(void *mem) {
	if (mem)
		taken = false;
}
