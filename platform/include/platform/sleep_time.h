/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

static inline bool sleep_ref_due(uint64_t elapsed_us, int delta_dk) {
	return elapsed_us >= 900000000ull || delta_dk > 50 || delta_dk < -50;
}

/* clocks.md facts 41, 46. REFOUT is the remainder of 960000 clocks after
 * 16 * 151 crystal periods. At 32768 Hz the remainder rounds to 1504.
 * A larger remainder means a faster RTC, so subtract the excess. */
static inline int64_t sleep_rtc_adjust(int64_t elapsed_us, uint32_t refout) {
	return elapsed_us * (1504 - (int32_t)refout) / (960000 - 1504);
}
