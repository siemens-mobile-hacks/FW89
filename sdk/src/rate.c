/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/rate.h>
#include <stdio.h>

void fw89_rate_add(struct fw89_rate *r, uint32_t now, uint32_t bytes) {
	if (r->count && now - r->at[r->last] < 1000)
		return;
	r->last = r->count ? (uint8_t)((r->last + 1) % FW89_RATE_SAMPLES) : 0;
	r->at[r->last] = now;
	r->bytes[r->last] = bytes;
	if (r->count < FW89_RATE_SAMPLES)
		r->count++;
}

void fw89_rate_text(const struct fw89_rate *r, uint32_t left, char *buf, size_t len) {
	buf[0] = 0;
	if (r->count < 3)
		return;
	unsigned first = (r->last + FW89_RATE_SAMPLES + 1u - r->count) % FW89_RATE_SAMPLES;
	uint32_t ms = r->at[r->last] - r->at[first], got = r->bytes[r->last] - r->bytes[first];
	uint32_t speed = (uint32_t)((uint64_t)got * 1000 / ms);
	if (!speed)
		return;
	char size[24];
	fw89_format_size(size, sizeof(size), speed);
	int n = snprintf(buf, len, "%s%s", size, fw89_tr("market.per_second"));
	if (!left || n < 0 || (size_t)n >= len)
		return;
	unsigned time = (left / speed + 5) / 5 * 5; /* in steps, as it is only an estimate */
	if (time < 3600)
		snprintf(buf + n, len - (size_t)n, ", ~%u:%02u", time / 60, time % 60);
	else
		snprintf(buf + n, len - (size_t)n, ", ~%u:%02u:%02u", time / 3600, time / 60 % 60, time % 60);
}
