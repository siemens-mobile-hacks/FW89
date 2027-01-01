/* SPDX-License-Identifier: MIT */
/* The speed and the time left of a transfer (sdk/src/rate.c). */
#undef NDEBUG
#include <assert.h>
#include <fw89/system/app.h>
#include <fw89/system/rate.h>
#include <stdio.h>
#include <string.h>

void fw89_format_size(char *buf, size_t len, uint64_t bytes) {
	snprintf(buf, len, "%u", (unsigned)bytes);
}
const char *fw89_tr(const char *key) {
	return strcmp(key, "market.per_second") ? key : "/s";
}

static void expect(const struct fw89_rate *r, uint32_t left, const char *want) {
	char text[64];
	fw89_rate_text(r, left, text, sizeof(text));
	if (strcmp(text, want))
		printf("\"%s\", not \"%s\"\n", text, want);
	assert(!strcmp(text, want));
}

int main(void) {
	struct fw89_rate r = {0};
	uint32_t now = UINT32_MAX - 3500, bytes = 0; /* the clock wraps on the way */
	expect(&r, 1000, "");
	for (int i = 0; i < 20; i++, now += 100, bytes += 100) {
		fw89_rate_add(&r, now, bytes);
		expect(&r, 1000, "");
	}
	for (int i = 0; i < 200; i++, now += 100, bytes += 100) {
		fw89_rate_add(&r, now, bytes);
		expect(&r, 1000, "1000/s, ~0:05");
	}
	expect(&r, 54000, "1000/s, ~0:55");
	expect(&r, 55000, "1000/s, ~1:00");
	expect(&r, 245000, "1000/s, ~4:10");
	expect(&r, 3661000, "1000/s, ~1:01:05");
	expect(&r, 0, "1000/s");
	/* Nothing more arrives: slower each second, then no speed. */
	for (int i = 0; i < 9; i++, now += 1000)
		fw89_rate_add(&r, now, bytes);
	expect(&r, 1000, "");
	char small[8];
	fw89_rate_add(&r, now, bytes + 80000);
	fw89_rate_text(&r, 1000, small, sizeof(small));
	assert(!strcmp(small, "10000/s"));
	puts("PASS rate");
	return 0;
}
