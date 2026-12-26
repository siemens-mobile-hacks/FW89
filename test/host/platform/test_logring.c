/* SPDX-License-Identifier: MIT */
/* platform/logs/logring.c: stamps, CR and control characters, wrap-around and loss, resync. */
#include <platform/logring.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(c)                                                    \
	do {                                                            \
		if (!(c)) {                                                 \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                             \
		}                                                           \
	} while (0)

/* Everything from *pos as text, in chunks of `chunk` bytes. */
static size_t drain(struct logring *r, uint32_t *pos, struct logfmt *f, char *out, size_t cap,
        size_t chunk, uint32_t *lost_total) {
	uint8_t raw[64];
	size_t o = 0;

	for (;;) {
		uint32_t lost;
		size_t n = logring_read(r, pos, raw, chunk < sizeof(raw) ? chunk : sizeof(raw), &lost);
		if (lost) {
			*lost_total += lost;
			logfmt_resync(f);
		}
		if (!n)
			break;
		for (size_t off = 0; off < n;) {
			size_t used;
			o += logfmt_run(f, raw + off, n - off, out + o, cap - o, &used);
			off += used;
		}
	}
	out[o] = '\0';
	return o;
}

static void test_stamp(void) {
	char s[LOGFMT_STAMP_MAX];
	size_t n = logfmt_stamp(12345, 1797336000u, s); /* 2026-12-15 12:00:00 UTC */
	s[n] = '\0';
	CHECK(!strcmp(s, "2026-12-15 12:00:00 up=12.345 "));
	n = logfmt_stamp(0xFFFFFFFFu, 0, s);
	s[n] = '\0';
	CHECK(!strcmp(s, "1970-01-01 00:00:00 up=4294967.295 "));
	CHECK(n < LOGFMT_STAMP_MAX);
	n = logfmt_stamp(0, 951782400u, s); /* 2000-02-29 */
	s[n] = '\0';
	CHECK(!strncmp(s, "2000-02-29 00:00:00", 19));
}

static void test_lines(void) {
	static uint8_t buf[256];
	struct logring r;
	struct logfmt f = {0};
	uint32_t pos = 0, lost = 0;
	char out[1024];

	logring_init(&r, buf, sizeof(buf));
	logring_put(&r, "one\r\ntw", 7, 1000, 0);
	logring_put(&r, "o\n", 2, 2000, 0); /* a line's stamp is its first byte's */
	logring_put(&r,
	        "a\x01\x1e\x7f"
	        "b\tc\n",
	        8, 0x1E1E1E1Eu, 0x1E1E1E1Eu);
	drain(&r, &pos, &f, out, sizeof(out), 5, &lost);
	CHECK(lost == 0);
	char s1[LOGFMT_STAMP_MAX + 1], s3[LOGFMT_STAMP_MAX + 1];
	s1[logfmt_stamp(1000, 0, s1)] = '\0';
	s3[logfmt_stamp(0x1E1E1E1Eu, 0x1E1E1E1Eu, s3)] = '\0';
	char want[512];
	snprintf(want, sizeof(want), "%sone\n%stwo\n%sa...b\tc\n", s1, s1, s3);
	CHECK(!strcmp(out, want));
}

static void test_loss(void) {
	static uint8_t buf[128];
	struct logring r;
	struct logfmt f = {0};
	uint32_t pos = 0, lost = 0;
	char out[4096], line[32];

	logring_init(&r, buf, sizeof(buf));
	CHECK(logring_tail(&r, 64) == 0);
	for (int i = 0; i < 40; i++) {
		int n = snprintf(line, sizeof(line), "line %02d\n", i);
		logring_put(&r, line, (size_t)n, (uint32_t)i, 0);
		if (!i)
			CHECK(logring_tail(&r, 64) == 0);
	}
	CHECK(r.head == 40u * (LOGRING_STAMP + 8u));
	drain(&r, &pos, &f, out, sizeof(out), 64, &lost);
	CHECK(lost == r.head - sizeof(buf));
	CHECK(strstr(out, "line 39\n") != NULL);
	CHECK(strstr(out, "line 30\n") == NULL);
	/* Only whole lines with their stamps after the resync. */
	for (char *p = out; *p; p = strchr(p, '\n') + 1)
		CHECK(!strncmp(p, "1970-01-01 00:00:00 up=0.0", 26));
	/* Nothing new: nothing read, no loss. */
	CHECK(drain(&r, &pos, &f, out, sizeof(out), 64, &lost) == 0);
	/* The head wraps through 2^32. */
	r.head = 0xFFFFFFFEu;
	pos = r.head;
	logring_put(&r, "wrap\n", 5, 7, 0);
	CHECK(logring_tail(&r, 64) == r.head - 64);
	lost = 0;
	drain(&r, &pos, &f, out, sizeof(out), 3, &lost);
	CHECK(lost == 0 && strstr(out, "up=0.007 wrap\n") != NULL);
}

static void test_out_space(void) {
	static uint8_t buf[1024];
	struct logring r;
	struct logfmt f = {0};
	uint8_t raw[1024];
	char out[LOGFMT_STAMP_MAX + 4];
	uint32_t pos = 0, lost;

	logring_init(&r, buf, sizeof(buf));
	for (int i = 0; i < 20; i++)
		logring_put(&r, "xy\n", 3, 1, 1);
	size_t n = logring_read(&r, &pos, raw, sizeof(raw), &lost);
	size_t off = 0, lines = 0;
	while (off < n) {
		size_t used;
		size_t t = logfmt_run(&f, raw + off, n - off, out, sizeof(out), &used);
		CHECK(t <= sizeof(out));
		CHECK(used || t);
		for (size_t k = 0; k < t; k++)
			lines += out[k] == '\n';
		off += used;
	}
	CHECK(lines == 20);
}

static void test_crc(void) {
	CHECK(logring_crc32(0, "123456789", 9) == 0xCBF43926u);
}

#define DAY "2026-12-15 12:00:00 "

static enum logtail tail(const char *s, uint32_t *up) {
	*up = 0;
	return logtail_read(s, strlen(s), up);
}

/* How the run before this one ended, from the end of its log. */
static void test_tail(void) {
	uint32_t up;

	CHECK(tail("", &up) == LOGTAIL_NONE);
	CHECK(tail("half a line\nand one without a stamp\n", &up) == LOGTAIL_NONE);
	CHECK(tail("up=1.0 x\n" DAY "up=1512.380 audiod: playing\n", &up) == LOGTAIL_CUT);
	CHECK(up == 1512380);
	CHECK(tail(DAY "up=9.000 powerd: sync\n" DAY "up=9.120 powerd: stack 7000 of 16384\n", &up) ==
	        LOGTAIL_OFF);
	/* The next run, cut within its first lines: at the uptime 0 and later. */
	CHECK(tail(DAY "up=9.000 powerd: sync\n" DAY "up=0.000 FW89 1\n" DAY "up=20.500 x\n", &up) ==
	        LOGTAIL_CUT);
	CHECK(up == 20500);
	/* Another program's line that only holds the words, and a stamp or a line cut short. */
	CHECK(tail(DAY "up=9.000 x powerd: sync\n", &up) == LOGTAIL_CUT);
	CHECK(tail(DAY "up=9.0", &up) == LOGTAIL_NONE);
	CHECK(tail(DAY "up=9.000 powerd: syn", &up) == LOGTAIL_CUT);
}

int main(void) {
	test_stamp();
	test_lines();
	test_loss();
	test_out_space();
	test_crc();
	test_tail();
	if (failures)
		fprintf(stderr, "%d failures\n", failures);
	return failures ? 1 : 0;
}
