/* SPDX-License-Identifier: MIT */
#pragma once

#include <hal/tpu.h>

/* The TPU retains the two event lists until hal_tpu_init clears RAM. A channel
 * usually reuses every event, even when the carrier telegrams change. */
struct tpu_bank {
	unsigned int count;
	struct hal_tpu_event events[HAL_TPU_MAX_EVENTS];
};

static inline bool tpu_event_changed(struct tpu_bank *bank, unsigned int i,
        const struct hal_tpu_event *event) {
	struct hal_tpu_event *old = &bank->events[i];

	if (i < bank->count && old->tick == event->tick && old->op == event->op &&
	        old->group == event->group && old->triggers == event->triggers)
		return false;
	*old = *event;
	return true;
}
