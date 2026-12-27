/* SPDX-License-Identifier: MIT */
/* Board temperature from the ADC's two conversions (doc/hw/battery.md facts 28-35). Pure. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <platform/power.h>

#include "../dsp/sha256.h"
#include "adc_offset.h"

#define BLOCK_HEADER     0x1Cu
#define ENTRY_HEADER     4u
#define TYPE_TEMPERATURE 3u
#define NTC_COLDEST_DK   2430 /* -30.0 C, the table's first point */

/* The stock's table (fact 33), the same bytes in every firmware looked at. */
static const uint8_t ntc_sha256[SHA256_BYTES] = {0x35, 0xf5, 0xe6, 0x4a, 0x3c, 0x89, 0x52, 0xa8,
        0x82, 0x04, 0x0a, 0x7a, 0xbc, 0xa0, 0x8e, 0xdd, 0xd4, 0x71, 0x54, 0x61, 0xf8, 0x2b, 0xfa,
        0xe1, 0x7d, 0x07, 0xb7, 0x95, 0x4a, 0xaa, 0xa1, 0x54};

/* Every SGOLD stock's table (tools/re/stock_charging.py, tools/sgold/ntc.py). */
static const uint8_t ntc_sgold_sha256[SHA256_BYTES] = {0xd2, 0x53, 0xd6, 0xc8, 0xfb, 0xcf, 0x1d,
        0x52, 0x94, 0x20, 0x23, 0xda, 0x13, 0x8b, 0x32, 0x1e, 0xd5, 0x7b, 0xb0, 0xe3, 0xa1, 0xc6,
        0xf9, 0x0b, 0xd6, 0xbf, 0x4c, 0xd8, 0x4b, 0x57, 0x39, 0x39};

static uint16_t u16(const uint8_t *p) {
	return (uint16_t)(p[0] | (p[1] << 8));
}

static int s16(int32_t v) {
	return (int16_t)(uint16_t)v;
}

void power_temperature_cal_parse(
        const uint8_t *data, uint32_t size, uint8_t version, struct power_temperature_cal *cal) {
	*cal = (struct power_temperature_cal){0};
	if (version != 1 || size < BLOCK_HEADER)
		return;

	unsigned int count = data[6];
	uint32_t at = BLOCK_HEADER + data[9] * 4u;
	for (unsigned int i = 0; i < count; i++) {
		if (at + ENTRY_HEADER > size)
			return;
		uint16_t len = u16(data + at + 2);
		if (len > size - at - ENTRY_HEADER)
			return;
		/* The stock keeps the last entry of each type (fact 32). */
		if (data[at] == TYPE_TEMPERATURE && len >= 4) {
			cal->gain = u16(data + at + ENTRY_HEADER);
			cal->offset = u16(data + at + ENTRY_HEADER + 2);
			cal->found = cal->gain != 0 && cal->gain != 0xFFFF;
		}
		at += ENTRY_HEADER + len;
	}
}

int power_temperature_code(uint16_t normal, uint16_t inverted) {
	return s16((int32_t)normal - adc_offset_clamp(adc_offset(normal, inverted)));
}

bool power_ntc_shape(const uint8_t *p) {
	for (unsigned int i = 0; i + 1 < POWER_NTC_POINTS; i++)
		if ((int16_t)u16(p + 2 * i) <= (int16_t)u16(p + 2 * i + 2))
			return false;
	return (int16_t)u16(p + 2 * (POWER_NTC_POINTS - 1)) > 0;
}

void power_temperature_cal_parse_sgold(
        const uint8_t *data, uint32_t size, uint8_t version, struct power_temperature_cal *cal) {
	*cal = (struct power_temperature_cal){0};
	if (version != 0 || size != 20)
		return;
	cal->gain = u16(data + 12);
	cal->offset = u16(data + 14);
	cal->found = cal->gain != 0 && cal->gain != 0xFFFF;
	/* An older unit of the gain (doc/hw/sgold-s66-charging.md fact 21). */
	if (cal->found && s16(cal->gain) < 200)
		cal->gain = (uint16_t)(cal->gain * 10u);
}

bool power_ntc_accepted_sgold(const uint8_t *p) {
	uint8_t digest[SHA256_BYTES];

	for (unsigned int i = 0; i + 1 < POWER_NTC_POINTS; i++)
		if ((int16_t)u16(p + 2 * i) < (int16_t)u16(p + 2 * i + 2))
			return false;
	if ((int16_t)u16(p + 2 * (POWER_NTC_POINTS - 1)) <= 0 || u16(p) == u16(p + 2 * (POWER_NTC_POINTS - 1)))
		return false;
	fw89_sha256(p, POWER_NTC_BYTES, digest);
	return memcmp(digest, ntc_sgold_sha256, sizeof(digest)) == 0;
}

bool power_ntc_accepted(const uint8_t *p) {
	uint8_t digest[SHA256_BYTES];

	if (!power_ntc_shape(p))
		return false;
	fw89_sha256(p, POWER_NTC_BYTES, digest);
	return memcmp(digest, ntc_sha256, sizeof(digest)) == 0;
}

/* The stock's search (fact 33), including where it doesn't interpolate. */
static int ntc_lookup(const uint8_t *ntc, int x) {
	const unsigned int n = POWER_NTC_POINTS;
	unsigned int lo = 0, hi = n, mid = 0, at;
	int frac = 0;

#define T(i) ((int)(int16_t)u16(ntc + 2u * (i)))
	if (!(x < T(0) && T(n - 1) <= x))
		return NTC_COLDEST_DK + 10 * (x < T(n - 1) ? (int)n : 0);
	while (hi - lo > 1) {
		mid = (hi + lo) / 2;
		if (T(mid) < x)
			hi = mid;
		else
			lo = mid;
	}
	at = mid;
	if (mid != 0 && mid < n - 1) {
		if (T(lo) == x)
			at = lo;
		else if (T(hi) == x)
			at = hi;
		else {
			frac = ((T(lo) - x) * 10 / (T(lo) - T(hi))) & 0xFF;
			at = lo;
		}
	}
#undef T
	return NTC_COLDEST_DK + 10 * (int)at + frac;
}

int power_temperature_dk(int code, const struct power_temperature_cal *cal, const uint8_t *ntc) {
	int v = s16((int32_t)cal->gain * code / 1000 - cal->offset);

	return ntc_lookup(ntc, v);
}
