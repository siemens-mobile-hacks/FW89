/* SPDX-License-Identifier: MIT */
/* lib/upd89: the zip's directory, the manifest and the checks; and the updater's choice for a
 * block (os/updater/plan.h). */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plan.h"
#include "upd89/upd89.h"

#define FW   0xA0080000u
#define END  0xA1800000u

static uint8_t zip[65536];
static uint32_t zip_len;

struct member {
	const char *name;
	const void *data;
	uint32_t size;
};

static void put(uint32_t v, int n) {
	for (; n--; v >>= 8)
		zip[zip_len++] = (uint8_t)v;
}

static void make_zip(const struct member *m, unsigned n) {
	uint32_t at[8];
	zip_len = 0;
	for (unsigned i = 0; i < n; i++) {
		uint32_t len = (uint32_t)strlen(m[i].name);
		at[i] = zip_len;
		put(0x04034B50, 4);
		put(20, 2);
		put(0, 8);
		put(upd89_crc32(0, m[i].data, m[i].size), 4);
		put(m[i].size, 4);
		put(m[i].size, 4);
		put(len, 2);
		put(3, 2); /* an extra field only the local header has */
		memcpy(zip + zip_len, m[i].name, len);
		zip_len += len;
		put(0, 3);
		memcpy(zip + zip_len, m[i].data, m[i].size);
		zip_len += m[i].size;
	}
	uint32_t dir = zip_len;
	for (unsigned i = 0; i < n; i++) {
		uint32_t len = (uint32_t)strlen(m[i].name);
		put(0x02014B50, 4);
		put(20, 2);
		put(20, 2);
		put(0, 8);
		put(upd89_crc32(0, m[i].data, m[i].size), 4);
		put(m[i].size, 4);
		put(m[i].size, 4);
		put(len, 2);
		put(0, 12);
		put(at[i], 4);
		memcpy(zip + zip_len, m[i].name, len);
		zip_len += len;
	}
	uint32_t dir_len = zip_len - dir;
	put(0x06054B50, 4);
	put(0, 4);
	put(n, 2);
	put(n, 2);
	put(dir_len, 4);
	put(dir, 4);
	put(0, 2);
}

static int read_zip(void *ctx, uint32_t off, void *buf, uint32_t len) {
	(void)ctx;
	assert(off <= zip_len && len <= zip_len - off);
	memcpy(buf, zip + off, len);
	return 0;
}

static int open_zip(struct upd89 *u) {
	return upd89_open(u, &(struct upd89_source){.read = read_zip, .size = zip_len});
}

static uint8_t core[1024];
static const uint8_t other[100] = {1, 2, 3};

static int open_manifest(struct upd89 *u, const char *text) {
	make_zip((struct member[]){{"a.bin", core, sizeof(core)},
	                 {UPD89_MANIFEST, text, (uint32_t)strlen(text)},
	                 {"dir/b c.bin", other, sizeof(other)}},
	        3);
	return open_zip(u);
}

static const uint32_t kept[][2] = {{0xA0000000, 0x40000}, {0xA0900000, 0x20000}};
static const struct upd89_phone phone = {.image = "240x320",
        .board = "el71",
        .fw_start = FW,
        .fw_size = 0x780000,
        .end = END,
        .kept = kept,
        .nkept = 2};

static int check_text(const char *text) {
	struct upd89 u;
	int r = open_manifest(&u, text);
	assert(r == 0);
	return upd89_check(&u, &phone);
}

static void test_open(void) {
	struct upd89 u;
	assert(open_manifest(&u, "\xEF\xBB\xBF# comment\r\nname: FW89 \r\nVERSION: 1.2\r\n"
	                         "Description: One\r\nDescription: two: three\r\nFuture: x\r\n\r\n"
	                         "sdk: 1.2\r\nImage: 240x320\r\nFile: 0x800000 dir/b c.bin\r\n"
	                         "File: 0x80000  a.bin") == 0);
	assert(!strcmp(u.name, "FW89") && !strcmp(u.version, "1.2"));
	assert(!strcmp(u.sdk, "1.2"));
	assert(!strcmp(u.description, "One\ntwo: three") && !strcmp(u.images, "240x320"));
	assert(u.nfiles == 2 && u.total == sizeof(core) + sizeof(other));
	assert(u.file[0].addr == FW && !strcmp(u.file[0].name, "a.bin"));
	assert(u.file[1].addr == 0xA0800000 && !strcmp(u.file[1].name, "dir/b c.bin"));
	assert(!memcmp(zip + u.file[1].data, other, sizeof(other)));
	assert(u.file[0].crc == upd89_crc32(0, core, sizeof(core)) && !u.file[0].deflated);
	assert(upd89_check(&u, &phone) == 0 && upd89_firmware(&u, &phone) == &u.file[0]);
	assert(upd89_crc32(0, "123456789", 9) == 0xCBF43926);
}

#define HEAD "Name: n\nVersion: 1\n"

static void test_bad_manifests(void) {
	static const struct {
		const char *text;
		int err;
	} bad[] = {
	        {"Version: 1\nFile: 0x80000 a.bin\n", UPD89_ERR_MANIFEST},
	        {"Name: n\nFile: 0x80000 a.bin\n", UPD89_ERR_MANIFEST},
	        {HEAD, UPD89_ERR_MANIFEST},
	        {HEAD "File: a.bin\n", UPD89_ERR_MANIFEST},
	        {HEAD "File: 0x80000\n", UPD89_ERR_MANIFEST},
	        {HEAD "File: 0x80000a.bin\n", UPD89_ERR_MANIFEST},
	        {HEAD "File: -1 a.bin\n", UPD89_ERR_MANIFEST},
	        {HEAD "File: 0x70000000 a.bin\n", UPD89_ERR_MANIFEST},
	        {HEAD "File: 0x80000 c.bin\n", UPD89_ERR_MISSING},
	        {HEAD "nonsense\n", UPD89_ERR_MANIFEST},
	        {HEAD "SDK: 1.2\nSDK: 1.3\nFile: 0x80000 a.bin\n", UPD89_ERR_MANIFEST},
	        {HEAD "Name: again\nFile: 0x80000 a.bin\n", UPD89_ERR_MANIFEST},
	};
	struct upd89 u;
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		int r = open_manifest(&u, bad[i].text);
		if (r != bad[i].err) {
			printf("%u: %d\n", i, r);
			assert(!"a bad manifest");
		}
	}
	make_zip((struct member[]){{"a.bin", core, sizeof(core)}}, 1);
	assert(open_zip(&u) == UPD89_ERR_MANIFEST);
}

static void test_checks(void) {
	struct upd89 u;
	assert(open_manifest(&u, HEAD "File: 0x80000 a.bin\n") == 0 && !u.sdk[0]);
	assert(check_text(HEAD "File: 0x80000 a.bin\n") == 0);
	assert(check_text(HEAD "File: 0x800000 a.bin\n") == 0);
	assert(check_text(HEAD "Image: 132x176\nFile: 0x80000 a.bin\n") == UPD89_ERR_PHONE);
	assert(check_text(HEAD "Image: 132x176, EL71\nFile: 0x80000 a.bin\n") == 0);
	/* Below the firmware, past the apps area, over its end, odd, and in a kept region. */
	assert(check_text(HEAD "File: 0 a.bin\n") == UPD89_ERR_RANGE);
	assert(check_text(HEAD "File: 0x1800000 a.bin\n") == UPD89_ERR_RANGE);
	assert(check_text(HEAD "File: 0x17FFFF0 a.bin\n") == UPD89_ERR_RANGE);
	assert(check_text(HEAD "File: 0x17FFC00 a.bin\n") == 0);
	assert(check_text(HEAD "File: 0x80001 a.bin\n") == UPD89_ERR_RANGE);
	assert(check_text(HEAD "File: 0x8FFF00 a.bin\n") == UPD89_ERR_RANGE);
	assert(check_text(HEAD "File: 0x91FFFE a.bin\n") == UPD89_ERR_RANGE);
	assert(check_text(HEAD "File: 0x920000 a.bin\n") == 0);
	/* Into the firmware's region without its start. */
	assert(check_text(HEAD "File: 0xC0000 a.bin\n") == UPD89_ERR_IMAGE);
	assert(check_text(HEAD "File: 0x80000 a.bin\nFile: 0x803FE dir/b c.bin\n") ==
	        UPD89_ERR_OVERLAP);
	assert(check_text(HEAD "File: 0x80000 a.bin\nFile: 0x80400 dir/b c.bin\n") == 0);
	assert(check_text(HEAD "File: 0x80000 a.bin\nFile: 0x80000 a.bin\n") == UPD89_ERR_OVERLAP);
}

/* An SGOLD phone: the firmware's two files with the stock's data between them, and the layout. */
static void test_layouts(void) {
	const struct upd89_phone split = {.image = "s66full", .board = "s66full", .layout = "b72",
	        .fw_start = FW, .fw_size = 0x100000, .gap_start = FW + 1024, .gap_end = FW + 0x80000,
	        .end = END};
	static const struct {
		const char *text;
		int err;
	} t[] = {
	        {"Layout: a b72\nFile: 0x80000 a.bin\nFile: 0x100000 dir/b c.bin\n", 0},
	        {"Layout: a, b72\nFile: 0x80000 a.bin\nFile: 0x100000 dir/b c.bin\n", 0},
	        {"File: 0x80000 a.bin\nFile: 0x100000 dir/b c.bin\n", UPD89_ERR_PHONE},
	        {"Layout: a b7 b728\nFile: 0x80000 a.bin\nFile: 0x100000 dir/b c.bin\n", UPD89_ERR_PHONE},
	        /* Half a firmware, a short first half, and a file in the gap. */
	        {"Layout: b72\nFile: 0x80000 a.bin\n", UPD89_ERR_IMAGE},
	        {"Layout: b72\nFile: 0x100000 dir/b c.bin\n", UPD89_ERR_IMAGE},
	        {"Layout: b72\nFile: 0x80000 dir/b c.bin\nFile: 0x100000 a.bin\n", UPD89_ERR_IMAGE},
	        {"Layout: b72\nFile: 0x80400 dir/b c.bin\n", UPD89_ERR_RANGE},
	        /* The apps area alone. */
	        {"Layout: b72\nFile: 0x800000 a.bin\n", 0},
	};
	struct upd89_phone kept_gap = split;
	static const uint32_t gap[][2] = {{FW + 1024, 0x80000 - 1024}};
	struct upd89 u;
	char text[256];

	kept_gap.kept = gap;
	kept_gap.nkept = 1;
	for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		snprintf(text, sizeof(text), HEAD "%s", t[i].text);
		assert(open_manifest(&u, text) == 0);
		int r = upd89_check(&u, &kept_gap);
		if (r != t[i].err) {
			printf("layout %u: %d\n", i, r);
			assert(!"a layout");
		}
		if (i == 0) {
			assert(upd89_firmware_size(&u, &kept_gap) == 0x80000 + sizeof(other));
			assert(upd89_body(&u, &kept_gap)->addr == FW + 0x80000);
		}
	}
	assert(upd89_firmware_size(&u, &kept_gap) == 0);
	/* A phone with one flash map takes no file that names layouts. */
	assert(check_text(HEAD "Layout: a\nFile: 0x80000 a.bin\n") == UPD89_ERR_PHONE);

	uint8_t h[UPD89_HEADER_BYTES] = {0};
	memcpy(h + 0x3C, "CJKTFW89", 8);
	memcpy(h + 0x54, "s66full", 8);
	h[0x5C] = 0x10;
	h[0x5E] = 8; /* 0x80010 bytes, the gap included */
	assert(upd89_check_header(h, 0x80000 + sizeof(other), &kept_gap) == 0);
	assert(upd89_check_header(h, 0x80008, &kept_gap) == UPD89_ERR_IMAGE);
	h[0x5C] = 0; /* ends where the second part starts */
	assert(upd89_check_header(h, 0x80000 + sizeof(other), &kept_gap) == UPD89_ERR_IMAGE);
}

/* The SGOLD phones' Start piece and the body beside it (tools/sgold/contract.py). */
static void test_body(void) {
	const struct upd89_phone p = {.image = "s66full", .board = "s66full", .gap_end = FW + 0x80000};
	uint8_t start[UPD89_HEADER_BYTES] = {0}, body[UPD89_HEADER_BYTES] = {0};
	const uint32_t size = 0x12340;
	static const struct {
		unsigned at;
		uint8_t value;
		int err;
	} bad[] = {
	        {0x40, 0xFF, UPD89_ERR_IMAGE}, /* no FW89 */
	        {0xE0, 0xFF, UPD89_ERR_IMAGE}, /* no body */
	        {0xE4, 2, UPD89_ERR_IMAGE},    /* a format this Start doesn't know */
	        {0xE6, 4, UPD89_ERR_IMAGE},    /* wants a newer Start than the file has */
	        {0x5C, 0x44, UPD89_ERR_IMAGE}, /* another size than the file's */
	        {0x54, 'x', UPD89_ERR_PHONE},
	        {0xE6, 0, 0},
	};

	memcpy(start + 0xE0, "STRT\3\0\1\0", 8);
	memcpy(body + 0x40, "FW89", 4);
	memcpy(body + 0x54, "s66full", 8);
	memcpy(body + 0x5C, (const uint8_t[]){0x40, 0x23, 0x01, 0}, 4);
	memcpy(body + 0xE0, "BODY\1\0\3\0", 8);
	assert(upd89_check_body(start, body, size, &p) == 0);
	assert(upd89_check_body(start, body, UPD89_HEADER_BYTES - 4, &p) == UPD89_ERR_IMAGE);
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		uint8_t b[UPD89_HEADER_BYTES];
		memcpy(b, body, sizeof(b));
		b[bad[i].at] = bad[i].value;
		assert(upd89_check_body(start, b, size, &p) == bad[i].err);
	}
	/* An image from before the Start: its second file has no header. */
	start[0xE0] = 0xFF;
	memset(body, 0xEA, sizeof(body));
	assert(upd89_check_body(start, body, size, &p) == 0);
}

static void test_header(void) {
	uint8_t h[UPD89_HEADER_BYTES] = {0};
	assert(upd89_check_header(h, sizeof(h), &phone) == UPD89_ERR_IMAGE);
	memcpy(h + 0x3C, "CJKTFW89", 8);
	memcpy(h + 0x54, "240x320", 8);
	h[0x5D] = 1;
	assert(upd89_check_header(h, 0x100, &phone) == 0);
	assert(upd89_check_header(h, 0xFF, &phone) == UPD89_ERR_IMAGE);
	h[0x5E] = 1;
	assert(upd89_check_header(h, 0x100, &phone) == UPD89_ERR_IMAGE);
	assert(upd89_check_header(h, 0x10100, &phone) == 0);
	memcpy(h + 0x54, "132x176", 8);
	assert(upd89_check_header(h, 0x10100, &phone) == UPD89_ERR_PHONE);
	memcpy(h + 0x54, "el71\0\0\0", 8);
	assert(upd89_check_header(h, 0x10100, &phone) == 0);
}

/* A damaged file is refused or read as something: never outside its bytes (ASan, read_zip). */
static void test_damage(void) {
	struct upd89 u;
	assert(open_manifest(&u, HEAD "Description: d\nFile: 0x80000 a.bin\nFile: 0x800000 dir/b c.bin\n") == 0);
	uint8_t *good = malloc(zip_len);
	uint32_t len = zip_len;
	assert(good);
	memcpy(good, zip, len);
	for (uint32_t i = 0; i < len; i++) {
		static const uint8_t with[] = {0x00, 0xFF, 0x80, 0x01};
		if (i > 40 && i < sizeof(core))
			continue;
		for (unsigned k = 0; k < sizeof(with); k++) {
			memcpy(zip, good, len);
			zip[i] ^= with[k];
			if (open_zip(&u) == 0)
				for (unsigned f = 0; f < u.nfiles; f++)
					assert(u.file[f].data <= len && u.file[f].packed <= len - u.file[f].data);
		}
	}
	memcpy(zip, good, len);
	for (zip_len = 0; zip_len < len; zip_len++)
		assert(open_zip(&u) != 0);
	free(good);
}

static void test_plan(void) {
	uint8_t now[64], want[64];
	memset(now, 0xFF, sizeof(now));
	memset(want, 0xFF, sizeof(want));
	assert(block_need(now, want, 64, 16) == BLOCK_SAME);
	want[20] = 1;
	assert(block_need(now, want, 64, 16) == BLOCK_PROGRAM);
	/* Written before, and only bits to clear: the piece is still not blank. */
	now[17] = want[17] = 0xF0;
	assert(block_need(now, want, 64, 16) == BLOCK_ERASE);
	now[20] = 1;
	assert(block_need(now, want, 64, 16) == BLOCK_SAME);
	/* A blank piece to write beside one that stays. */
	want[63] = 0;
	assert(block_need(now, want, 64, 16) == BLOCK_PROGRAM);
	now[0] = 0;
	assert(block_need(now, want, 64, 16) == BLOCK_ERASE);
}

static void tally_run(uint32_t total, uint32_t size, uint32_t same_from, uint32_t same_to) {
	struct tally t = {0}, before = {0};
	uint32_t written = 0;

	for (uint32_t at = 0, n; at < total; at += n) {
		n = total - at < size ? total - at : size;
		if (at < same_from || at >= same_to)
			written += n;
		tally_count(&t, at + n, written);
		assert(t.written + t.same == t.checked);
		assert(t.written >= before.written && t.same >= before.same);
		assert(t.checked == ((at + n) * 10ull + (1u << 19)) >> 20);
		assert(t.written * 1048576ull <= written * 10ull + 1048576 * 3 / 2);
		assert(written * 10ull <= t.written * 1048576ull + 1048576 * 3 / 2);
		before = t;
	}
}

static void test_tally(void) {
	const uint32_t total = 5328128, size = 0x20000;

	for (uint32_t from = 0; from < total; from += size)
		for (uint32_t to = from; to < total + size; to += size)
			tally_run(total, size, from, to);
	/* One block that was there, before 0.1 MB steps that end on either side of a tenth. */
	struct tally t = {0};
	tally_count(&t, size, 0);
	for (uint32_t at = 2 * size; at < total; at += size) {
		tally_count(&t, at, at - size);
		assert(t.same == 1);
	}
}

int main(void) {
	memcpy(core + 0x3C, "CJKTFW89", 8);
	test_open();
	test_bad_manifests();
	test_checks();
	test_tally();
	test_header();
	test_body();
	test_layouts();
	test_damage();
	test_plan();
	printf("upd89: ok\n");
	return 0;
}
