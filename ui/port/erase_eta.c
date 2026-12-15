/* SPDX-License-Identifier: MIT */
#include "erase_eta.h"

int32_t erase_eta_left_s(struct erase_eta *e, unsigned done, unsigned total, uint32_t now_ms) {
	if (!e->started || done < e->first) {
		e->started = true;
		e->first = done;
		e->since_ms = now_ms;
		return -1;
	}
	unsigned timed = done - e->first;
	if (timed < ERASE_ETA_MIN_BLOCKS || done > total)
		return -1;
	uint64_t left_ms = (uint64_t)(uint32_t)(now_ms - e->since_ms) * (total - done) / timed;
	uint64_t s = (left_ms + 999) / 1000;
	return s > INT32_MAX ? INT32_MAX : (int32_t)s;
}
