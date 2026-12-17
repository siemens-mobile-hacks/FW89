/* SPDX-License-Identifier: MIT */
/* Timing hooks shared by the command manager and codec staging code. */
#pragma once

#include "dsp_internal.h"
#include <hal/stm.h>

#ifdef CONFIG_DEBUG_FEATURES
/* Odd while recording. Match again at completion so a command crossing a
 * stop/start boundary cannot leak into the next measurement. */
extern volatile unsigned dsp_profile_epoch;

struct dsp_probe {
	unsigned epoch;
	uint32_t begin, locked, claimed, submitted, awake, ack;
	uint32_t retries, loops;
	bool sem_timeout;
	/* Set from IRQ2 until the command is unpublished with IRQs masked. */
	volatile uint32_t last_irq, irqs, chain, miss;
};

void dsp_profile_command(uint16_t id, const struct dsp_probe *p, bool semaphore, int result);
void dsp_profile_copy(unsigned epoch, uint16_t id, bool read, uint32_t us);

#define DSP_TRANSFER(id, read, call)                                           \
	do {                                                                       \
		unsigned copy_epoch = dsp_profile_epoch;                               \
		uint32_t copy_start = (copy_epoch & 1) ? hal_stm_us() : 0;             \
		call;                                                                  \
		if (copy_epoch & 1)                                                    \
			dsp_profile_copy(copy_epoch, id, read, hal_stm_us() - copy_start); \
	} while (0)
#else
#define DSP_TRANSFER(id, read, call) call
#endif
