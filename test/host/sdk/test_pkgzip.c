/* SPDX-License-Identifier: MIT */
/* The packages' zip reader (sdk/src/pkgzip.c): sound and damaged members, from memory and a file. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "miniz.h"
#include "pkgzip.h"

#include "check.h"

#define EXPECT(c, ...)                         \
	do {                                       \
		if (!(c)) {                            \
			fprintf(stderr, __VA_ARGS__);      \
			fputc('\n', stderr);               \
			failures++;                        \
		}                                      \
	} while (0)

#define BIG 200000u /* over several chunks of the reader */

static uint8_t plain[3 * BIG], zip[7 * BIG];
static uint32_t len, dir_at;
static struct {
	const char *name;
	bool deflated;
	uint32_t size, at, packed;
} files[] = {{"manifest", false, 40, 0, 0}, {"stored.so", false, BIG, 0, 0},
        {"packed.elf", true, BIG, 0, 0}, {"share/empty", true, 0, 0, 0}};
#define FILES (sizeof(files) / sizeof(files[0]))

static void put(uint32_t v, unsigned n) {
	while (n--) {
		zip[len++] = (uint8_t)v;
		v >>= 8;
	}
}

static void sizes(unsigned i) {
	put((uint32_t)mz_crc32(MZ_CRC32_INIT, plain, files[i].size), 4);
	put(files[i].packed, 4);
	put(files[i].size, 4);
	put((uint32_t)strlen(files[i].name), 2);
	put(0, 2);
}

/* miniz's one-call compressors need its malloc, which the build leaves out. */
static uint32_t deflated(uint8_t *out, size_t room, size_t size) {
	static tdefl_compressor c;
	tdefl_init(&c, NULL, NULL, TDEFL_DEFAULT_MAX_PROBES);
	EXPECT(tdefl_compress(&c, plain, &size, out, &room, TDEFL_FINISH) == TDEFL_STATUS_DONE, "deflate");
	return (uint32_t)room;
}

static void build(unsigned count) {
	uint32_t local[FILES];
	len = 0;
	for (unsigned i = 0; i < count; i++) {
		local[i] = len;
		uint32_t head = len, n = 30 + (uint32_t)strlen(files[i].name);
		files[i].at = head + n;
		if (files[i].deflated)
			files[i].packed = deflated(zip + files[i].at, sizeof(zip) - files[i].at, files[i].size);
		else
			memcpy(zip + files[i].at, plain, files[i].packed = files[i].size);
		put(0x04034b50, 4);
		put(20, 2);
		put(0, 2);
		put(files[i].deflated ? 8 : 0, 2);
		put(0, 4);
		sizes(i);
		memcpy(zip + len, files[i].name, strlen(files[i].name));
		len = files[i].at + files[i].packed;
	}
	dir_at = len;
	for (unsigned i = 0; i < count; i++) {
		put(0x02014b50, 4);
		put(20, 2);
		put(20, 2);
		put(0, 2);
		put(files[i].deflated ? 8 : 0, 2);
		put(0, 4);
		sizes(i);
		put(0, 2);
		put(0, 2);
		put(0, 2);
		put(0, 4);
		put(local[i], 4);
		memcpy(zip + len, files[i].name, strlen(files[i].name));
		len += (uint32_t)strlen(files[i].name);
	}
	uint32_t dir_len = len - dir_at;
	put(0x06054b50, 4);
	put(0, 4);
	put(count, 2);
	put(count, 2);
	put(dir_len, 4);
	put(dir_at, 4);
	put(0, 2);
}

/* The zip as it is now, from memory or a file; the file's reads counted in *READ. */
static struct zip opened(const char *path, atomic_uint *read) {
	struct zip z;
	if (!path) {
		EXPECT(zip_open(&z, zip, len), "open in memory");
		return z;
	}
	int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
	EXPECT(fd >= 0 && write(fd, zip, len) == (ssize_t)len, "write %s", path);
	EXPECT(zip_open_file(&z, fd, 0, len) == 0, "open the file");
	z.read = read;
	return z;
}

/* Every member alone: only BAD (-1: none) fails, with -EBADMSG. Then all at once. */
static void check(const char *path, int bad, const char *what) {
	atomic_uint count = 0;
	uint32_t at = 0, packed = 0;
	struct zip z = opened(path, &count);
	for (unsigned i = 0; i < FILES; i++) {
		struct zip_member m;
		struct zip_data d;
		EXPECT(zip_next(&z, &at, &m) == 0 && !strcmp(m.name, files[i].name), "%s: member %u", what, i);
		int ret = zip_read(&z, &m, &d);
		EXPECT(ret == ((int)i == bad ? -EBADMSG : 0), "%s: %s gives %d", what, m.name, ret);
		if (!ret)
			EXPECT(m.usize == files[i].size && !memcmp(d.data, plain, m.usize), "%s: %s", what, m.name);
		else
			EXPECT(!d.data && !d.mem, "%s: a damaged member's bytes", what);
		free(d.mem);
		packed += files[i].packed;
	}
	if (path && bad < 0)
		EXPECT(atomic_load(&count) == packed, "%u bytes counted", atomic_load(&count));
	struct zip_data *all;
	char name[PKG_MEMBER_MAX + 1];
	int ret = zip_read_all(&z, &all, name);
	EXPECT(ret == (bad < 0 ? 0 : -EBADMSG) && !all == (bad >= 0), "%s: all of it gives %d", what, ret);
	EXPECT(!strcmp(name, bad < 0 ? "" : files[bad].name), "%s: names \"%s\"", what, name);
	for (unsigned i = 0; !ret && i < FILES; i++)
		EXPECT(!memcmp(all[i].data, plain, files[i].size), "%s: %s of all", what, files[i].name);
	zip_free_all(&z, all);
	ret = zip_check_all(&z, name);
	EXPECT(ret == (bad < 0 ? 0 : -EBADMSG), "%s: the check gives %d", what, ret);
	EXPECT(!strcmp(name, bad < 0 ? "" : files[bad].name), "%s: the check names \"%s\"", what, name);
	zip_close(&z);
}

static void streaming(void) {
	struct zip_preview *p = zip_preview_begin(len);
	for (uint32_t n = 1; n < len; n += 127)
		EXPECT(!zip_preview_write(p, zip, len, n), "preview at %u", n);
	EXPECT(!zip_preview_write(p, zip, len, len), "final chunk");
	struct zip z = opened(NULL, NULL);
	z.preview = p;
	uint32_t at = 0;
	for (unsigned i = 0; i < FILES; i++) {
		struct zip_member m;
		struct zip_data d;
		EXPECT(!zip_next(&z, &at, &m), "directory");
		EXPECT(!zip_read(&z, &m, &d) && !d.mem && !memcmp(d.data, plain, m.usize), "reuse %u", i);
		free(d.mem);
		m.crc ^= 1;
		EXPECT(zip_read(&z, &m, &d) == -EBADMSG, "directory disagreement");
	}
	zip_preview_free(p);
	zip_close(&z);
	p = zip_preview_begin(len);
	zip[files[1].at] ^= 1;
	EXPECT(zip_preview_write(p, zip, len, files[2].at) == -EBADMSG, "bad CRC before EOF");
	zip[files[1].at] ^= 1;
	zip_preview_free(p);
}

int main(int argc, char **argv) {
	const char *file = argc > 1 ? argv[1] : "pkgzip.zip";
	uint32_t x = 1;
	for (uint32_t i = 0; i < BIG; i++) {
		x = x * 1103515245u + 12345u;
		plain[i] = (uint8_t)("etaoin shrdlu"[x >> 16 & 7] + (i >> 14));
	}
	build(FILES);
	streaming();
	struct zip z = opened(NULL, NULL);
	size_t need = 2 * BIG + FILES * sizeof(struct zip_data);
	EXPECT(!zip_check_room(&z, need, BIG), "stored module stays in the archive");
	EXPECT(zip_check_room(&z, need - 1, BIG) == -ENOMEM, "no room for expansion and linking");
	EXPECT(zip_check_room(&z, need, BIG - 1) == -ENOMEM, "fragmented heap");
	zip_close(&z);
	for (unsigned k = 0; k < 2; k++) {
		const char *path = k ? file : NULL;
		check(path, -1, "sound");
		/* One bit of a member, at places all over it but its last byte, whose bits may be unused. */
		for (unsigned i = 0; i < 3; i++)
			for (uint32_t n = 0; n < 40; n++) {
				char what[64];
				uint32_t at = files[i].at + (uint32_t)((uint64_t)(files[i].packed - 2) * n / 39);
				snprintf(what, sizeof(what), "%s, bit %u of byte %u", files[i].name, n & 7, at - files[i].at);
				zip[at] ^= (uint8_t)(1u << (n & 7));
				check(path, (int)i, what);
				zip[at] ^= (uint8_t)(1u << (n & 7));
			}
	}
	/* Two packages in a collection share the same workspace. */
	memcpy(plain, zip, len);
	files[0].name = "a.pkg89";
	files[1].name = "b.pkg89";
	files[0].size = files[1].size = len;
	build(2);
	z = opened(NULL, NULL);
	EXPECT(!zip_check_room(&z, need, BIG), "only one inner package at a time");
	EXPECT(zip_check_room(&z, need - 1, BIG) == -ENOMEM, "inner package too large");
	zip_close(&z);
	files[1].deflated = true;
	build(2);
	z = opened(NULL, NULL);
	EXPECT(zip_check_room(&z, need, BIG) == -ENOMEM, "deflated package needs a copy");
	EXPECT(!zip_check_room(&z, need + files[1].size, files[1].size), "copy fits");
	zip_close(&z);
	unlink(file);
	return check_result("pkgzip");
}
