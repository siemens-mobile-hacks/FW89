/* SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <string.h>

#include <platform/rtc.h>

#include "alarm_time.h"
#include "file_zone.h"
#include "zone.h"

static volatile uint32_t word; /* a struct ui_zone: read and written in one piece */
_Static_assert(sizeof(struct ui_zone) == sizeof(word), "a struct ui_zone in a word");

static int offset(int64_t utc) {
	uint32_t w = word;
	struct ui_zone z;

	memcpy(&z, &w, sizeof(z));
	return zone_offset(&z, utc);
}

static int64_t to_local(int64_t utc) {
	return utc + offset(utc);
}

static int64_t to_utc(int64_t local) {
	return alarm_utc(local, offset);
}

void file_zone_set(const struct ui_zone *z) {
	static const struct rtc_zone zone = {.local = to_local, .utc = to_utc};
	uint32_t w;

	memcpy(&w, z, sizeof(w));
	word = w;
	rtc_set_zone(&zone);
}
