/* SPDX-License-Identifier: MIT */
/* The kept icons of the Java programs (sdk/src/jar_icons.c): there after a start without the jar
   being read, never another program's or a damaged one, and written only when something changed.
   The decoder is a model: the picture is made of the first bytes of the jar and its .jad. Run in an
   empty folder. */
#include <fw89/system/fs.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <fw89/fs.h>
#include <fw89/system/fop.h>
#include <fw89/system/jars.h>
#include <fw89/system/usb.h>

#include "../lib/check.h"
#include "sdk_port.h"

#define BOX    18
#define RECORD 24 /* of the file */
#define TAIL   20
#define MOST   96

static char root[200];
static pthread_mutex_t save_gate = PTHREAD_MUTEX_INITIALIZER;
static unsigned decoded;
static int decoder_fails;
static uint64_t room = 1 << 30;
static uint8_t usb_phase;
static atomic_uint written;         /* files put in place */
static atomic_int writes_left = -1; /* write() then fails; -1: never */

struct bus *sdk_port_bus(void) {
	return NULL;
}

void fw89_usb_get(struct fw89_usb *out) {
	pthread_mutex_lock(&save_gate);
	*out = (struct fw89_usb){.phase = usb_phase};
	pthread_mutex_unlock(&save_gate);
}

bool fw89_fs_space(const char *dir, uint64_t *avail, uint64_t *total, uint64_t *unit) {
	(void)dir;
	*avail = *total = room;
	*unit = 1;
	return true;
}

int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to) {
	size_t n = strlen(to);
	if (n > 14 && !strcmp(to + n - 14, "java-icons.bin"))
		written++;
	return __real_rename(from, to);
}

ssize_t __real_write(int fd, const void *data, size_t n);
ssize_t __wrap_write(int fd, const void *data, size_t n);
ssize_t __wrap_write(int fd, const void *data, size_t n) {
	if (writes_left == 0) {
		errno = ENOSPC;
		return -1;
	}
	if (writes_left > 0)
		writes_left--;
	return __real_write(fd, data, n);
}

static int first_byte(const char *path) {
	FILE *f = fopen(path, "r");
	int c = f ? fgetc(f) : 0;
	if (f)
		fclose(f);
	return c;
}

/* No jar here has a name of its own. */
int jar_info(const char *path, const char *jad, struct jar_info *out) {
	(void)path, (void)jad;
	memset(out, 0, sizeof(*out));
	return 0;
}

/* A jar that starts with '-' has no icon. */
int jar_icon(
        const char *path, const char *jad, unsigned box, uint16_t **px, uint16_t *w, uint16_t *h) {
	decoded++;
	*px = NULL;
	if (decoder_fails)
		return decoder_fails;
	const int jar = first_byte(path), by_jad = first_byte(jad);
	if (!jar)
		return -ENOENT;
	if (jar == '-')
		return -EBADMSG;
	*w = (uint16_t)box;
	*h = (uint16_t)(box / 2);
	*px = malloc(3u * *w * *h);
	memset(*px, jar, 2u * *w * *h);
	memset((uint8_t *)*px + 2u * *w * *h, by_jad, (size_t)*w * *h);
	return 0;
}

static const char *at(const char *file) {
	static char path[4][300];
	static unsigned k;
	k = (k + 1) % 4;
	snprintf(path[k], sizeof(path[k]), "%s/%s", root, file);
	return path[k];
}

static void put(const char *file, const char *text, unsigned age) {
	char path[300];
	snprintf(path, sizeof(path), "%s", at(file));
	for (char *p = path + strlen(root) + 1; (p = strchr(p, '/')); p++) {
		*p = 0;
		mkdir(path, 0755);
		*p = '/';
	}
	FILE *f = fopen(path, "w");
	if (!f || fputs(text, f) < 0 || fclose(f) != 0)
		exit(2);
	struct timespec t[2] = {{.tv_sec = time(NULL) - age}, {.tv_sec = time(NULL) - age}};
	utimensat(AT_FDCWD, path, t, 0);
}

static void start(void) {
	char phone[256], card[256], cache[256];
	CHECK(jar_icons_wait(10000));
	snprintf(phone, sizeof(phone), "%s", at("data"));
	snprintf(card, sizeof(card), "%s", at("card"));
	snprintf(cache, sizeof(cache), "%s", at("cache/deep"));
	jars_roots(phone, card, cache);
}

static uint32_t stamp_of(const char *file) {
	uint32_t stamp = 0;
	jar_stamp(at(file), &stamp, NULL);
	return stamp;
}

/* What is kept of the jar as it is now: 1 its icon, 0 that it has none, -1 nothing. A picture that
   isn't this jar's fails. */
static int kept_as(const char *file, uint32_t stamp, unsigned box, int jar, int jad) {
	uint16_t *px, w = 0, h = 0;
	int err = jar_icons_get(at(file), stamp, box, &px, &w, &h);
	if (err) {
		CHECK(err == -ENOENT && !px);
		return -1;
	}
	if (!px)
		return 0;
	CHECK(w == box && h == box / 2);
	const uint8_t *b = (const uint8_t *)px;
	const size_t n = (size_t)w * h;
	bool same = true;
	for (size_t i = 0; i < 3 * n; i++)
		same &= b[i] == (i < 2 * n ? jar : jad);
	CHECK(same);
	free(px);
	return 1;
}

static int kept(const char *file) {
	char jad[300];
	snprintf(jad, sizeof(jad), "%s", at(file));
	strcpy(jad + strlen(jad) - 3, "jad");
	return kept_as(file, stamp_of(file), BOX, first_byte(at(file)), first_byte(jad));
}

static int icon_read(const char *file, unsigned box) {
	uint16_t *px, w, h;
	int err = jar_icons_read(at(file), box, &px, &w, &h);
	CHECK(!err == !!px);
	free(px);
	return err;
}

static long file_size(void) {
	struct stat st;
	return stat(at("cache/deep/java-icons.bin"), &st) ? -1 : (long)st.st_size;
}

static void test_kept(void) {
	put("data/Java/a.jar", "a", 1000);
	put("data/Java/a.jad", "x", 1000);
	put("data/Java/b.jar", "b", 1000);
	put("data/Java/none.jar", "-", 1000);
	start();
	CHECK(kept("data/Java/a.jar") == -1);
	CHECK(!icon_read("data/Java/a.jar", BOX) && !icon_read("data/Java/b.jar", BOX));
	CHECK(!icon_read("data/Java/a.jar", 24) && icon_read("data/Java/none.jar", BOX) == -EBADMSG);
	/* At once from memory, then from the file; all of them in one write. */
	CHECK(kept("data/Java/a.jar") == 1 && kept("data/Java/none.jar") == 0);
	CHECK(jar_icons_wait(10000) && written == 1);
	CHECK(file_size() == 2 * 18 * 9 * 3 + 24 * 12 * 3 + 4 * RECORD + TAIL);
	decoded = 0;
	for (int i = 0; i < 2; i++) {
		CHECK(kept("data/Java/a.jar") == 1 && kept("data/Java/b.jar") == 1);
		CHECK(kept("data/Java/none.jar") == 0);
		CHECK(kept_as("data/Java/a.jar", stamp_of("data/Java/a.jar"), 24, 'a', 'x') == 1);
		CHECK(kept_as("data/Java/a.jar", stamp_of("data/Java/a.jar"), 30, 'a', 'x') == -1);
		/* The card is out, say: the one that was there last. */
		CHECK(kept_as("data/Java/a.jar", 0, BOX, 'a', 'x') == 1);
		start();
	}
	CHECK(!decoded && written == 1);
}

static void test_changed(void) {
	put("data/Java/a.jad", "y", 900);
	CHECK(kept("data/Java/a.jar") == -1 && kept("data/Java/b.jar") == 1);
	CHECK(!icon_read("data/Java/a.jar", BOX) && kept("data/Java/a.jar") == 1);
	put("data/Java/b.jar", "c", 900);
	CHECK(kept("data/Java/b.jar") == -1 && !icon_read("data/Java/b.jar", BOX));
	start();
	CHECK(kept("data/Java/a.jar") == 1 && kept("data/Java/b.jar") == 1);
	CHECK(file_size() == 2 * 18 * 9 * 3 + 24 * 12 * 3 + 4 * RECORD + TAIL);
	/* Written just now: it may change again with the same size and time. */
	put("data/Java/new.jar", "n", 0);
	CHECK(!icon_read("data/Java/new.jar", BOX) && kept("data/Java/new.jar") == -1);
	unlink(at("data/Java/new.jar"));
	/* What says nothing of the jar isn't kept. */
	static const int passing[] = {-ENOMEM, -EIO, -ENODEV};
	put("data/Java/busy.jar", "b", 1000);
	for (unsigned i = 0; i < 3; i++) {
		decoder_fails = passing[i];
		CHECK(icon_read("data/Java/busy.jar", BOX) == passing[i]);
		CHECK(kept("data/Java/busy.jar") == -1);
	}
	decoder_fails = 0;
	unlink(at("data/Java/busy.jar"));
	CHECK(icon_read("data/Java/busy.jar", BOX) < 0);
	CHECK(kept_as("data/Java/busy.jar", 0, BOX, 'b', 0) == -1);
}

static uint8_t *whole(long *size) {
	*size = file_size();
	uint8_t *all = malloc((size_t)*size);
	FILE *f = fopen(at("cache/deep/java-icons.bin"), "rb");
	if (!f || fread(all, 1, (size_t)*size, f) != (size_t)*size)
		exit(2);
	fclose(f);
	return all;
}

static void replace(const uint8_t *all, long size) {
	mkdir(at("cache"), 0755);
	mkdir(at("cache/deep"), 0755);
	FILE *f = fopen(at("cache/deep/java-icons.bin"), "wb");
	if (!f || fwrite(all, 1, (size_t)size, f) != (size_t)size || fclose(f) != 0)
		exit(2);
}

static uint32_t fnv(uint32_t s, const uint8_t *b, size_t n) {
	while (n--)
		s = (s ^ *b++) * 16777619u;
	return s;
}

/* The three icons are right or not there; what isn't there is made and kept again. */
static void rebuilt(void) {
	static const char *const files[] = {"data/Java/a.jar", "data/Java/b.jar", "data/Java/none.jar"};
	start();
	/* Twice: one that is found damaged takes along those looked at before it. */
	for (unsigned i = 0; i < 6; i++)
		if (kept(files[i % 3]) < 0)
			icon_read(files[i % 3], BOX);
	start();
	CHECK(kept(files[0]) == 1 && kept(files[1]) == 1 && kept(files[2]) == 0);
}

static void test_damaged(void) {
	long size;
	uint8_t *good = whole(&size), *bad = malloc((size_t)size + 8);
	const long table = size - TAIL - 4 * RECORD;
	/* A byte of the pictures, and each of the records and the tail. */
	for (long i = 0; i < size; i += i < table ? 211 : 1) {
		memcpy(bad, good, (size_t)size);
		bad[i] ^= 0x41;
		replace(bad, size);
		start();
		int is = kept("data/Java/a.jar");
		CHECK(i < table ? is == 1 || is == -1 : is == -1);
		if (i % 7 == 0)
			rebuilt();
	}
	for (long n = 0; n < size; n += n < table ? 301 : 5) {
		replace(good, n);
		start();
		CHECK(kept("data/Java/a.jar") == -1);
		if (n % 3 == 0)
			rebuilt();
	}
	memcpy(bad, good, (size_t)size);
	memcpy(bad + size, "more", 4);
	replace(bad, size + 4);
	start();
	CHECK(kept("data/Java/a.jar") == -1);
	/* Sums that are right don't make sizes right: a picture larger than its square, a file that
	   ends elsewhere, more records than there may be, a picture of as many pixels that is wider
	   than its square. */
	for (unsigned k = 0; k < 4; k++) {
		memcpy(bad, good, (size_t)size);
		if (k == 0)
			memset(bad + table + 22, 200, 2);
		if (k == 1)
			bad[table + 22]--;
		if (k == 2)
			bad[size - TAIL] = 200;
		for (uint8_t *r = bad + table; k == 3 && r < bad + size - TAIL; r += RECORD)
			if (r[22] == 18) {
				r[22] = 162;
				r[23] = 1;
			}
		uint32_t s = fnv(2166136261u, bad + table, 4 * RECORD);
		s = fnv(s, bad + size - TAIL, 8);
		memcpy(bad + size - TAIL + 8, &s, 4);
		replace(bad, size);
		start();
		CHECK(kept("data/Java/a.jar") == -1);
	}
	rebuilt();
	/* The power went between the old file's end and the new one's name, or before. */
	CHECK(__real_rename(at("cache/deep/java-icons.bin"), at("cache/deep/java-icons.bin.tmp")) == 0);
	start();
	CHECK(kept("data/Java/a.jar") == 1);
	CHECK(__real_rename(at("cache/deep/java-icons.bin"), at("cache/deep/java-icons.bin.tmp")) == 0);
	CHECK(truncate(at("cache/deep/java-icons.bin.tmp"), 700) == 0);
	start();
	CHECK(kept("data/Java/a.jar") == -1);
	rebuilt();
	/* Someone deletes it, or puts an older one there, while the phone runs. */
	unlink(at("cache/deep/java-icons.bin"));
	CHECK(kept("data/Java/a.jar") == -1);
	rebuilt();
	CHECK(kept("data/Java/a.jar") == 1);
	memset(bad, 0, (size_t)size);
	replace(bad, size);
	CHECK(kept("data/Java/a.jar") == -1);
	rebuilt();
	free(good);
	free(bad);
}

static void test_no_room(void) {
	long size, size_now;
	uint8_t *was = whole(&size);
	put("data/Java/d.jar", "d", 1000);
	for (unsigned k = 0; k < 4; k++) {
		start();
		if (k == 0)
			room = 1000;
		if (k == 1)
			usb_phase = FW89_USB_CONNECTED;
		if (k >= 2)
			writes_left = k == 2 ? 0 : 2; /* read-only; full at the third write */
		/* Inspect the pending icon before a failed save can discard it. */
		pthread_mutex_lock(&save_gate);
		CHECK(!icon_read("data/Java/d.jar", BOX) && kept("data/Java/d.jar") == 1);
		pthread_mutex_unlock(&save_gate);
		CHECK(jar_icons_wait(10000) && kept("data/Java/d.jar") == -1);
		CHECK(kept("data/Java/a.jar") == 1);
		uint8_t *now = whole(&size_now);
		CHECK(size_now == size && !memcmp(was, now, (size_t)size));
		free(now);
		struct stat st;
		CHECK(stat(at("cache/deep/java-icons.bin.tmp"), &st) < 0);
		room = 1 << 30;
		usb_phase = FW89_USB_DISCONNECTED;
		writes_left = -1;
	}
	free(was);
	fop_remove_tree(at("cache"));
	put("cache", "a file", 0);
	start();
	CHECK(!icon_read("data/Java/d.jar", BOX) && jar_icons_wait(10000));
	unlink(at("cache"));
	start();
	CHECK(!icon_read("data/Java/d.jar", BOX));
	start();
	CHECK(kept("data/Java/d.jar") == 1);
	unlink(at("data/Java/d.jar"));
}

static void test_most(void) {
	char file[64];
	fop_remove_tree(at("cache"));
	start();
	for (unsigned i = 0; i < MOST; i++) {
		snprintf(file, sizeof(file), "data/Many/%03u.jar", i);
		put(file, "m", 1000);
		CHECK(!icon_read(file, BOX));
	}
	/* The first ones are shown again, also after a start; ten more come. */
	start();
	for (unsigned i = 0; i < 20; i++) {
		snprintf(file, sizeof(file), "data/Many/%03u.jar", i);
		CHECK(kept(file) == 1);
	}
	for (unsigned i = MOST; i < MOST + 10; i++) {
		snprintf(file, sizeof(file), "data/Many/%03u.jar", i);
		put(file, "m", 1000);
		CHECK(!icon_read(file, BOX));
	}
	start();
	CHECK(file_size() == MOST * (18 * 9 * 3 + RECORD) + TAIL);
	for (unsigned i = 0; i < MOST + 10; i++) {
		snprintf(file, sizeof(file), "data/Many/%03u.jar", i);
		CHECK(kept(file) == (i < 20 || i >= 30 ? 1 : -1));
	}
	fop_remove_tree(at("data/Many"));
	fop_remove_tree(at("cache"));
	start();
}

static void checked(void) {
	jars_check();
	CHECK(jars_wait(120000) && jar_icons_wait(10000));
}

/* A program that goes takes its icon along; a card that goes doesn't. */
static void test_gone(void) {
	put("card/Java/k.jar", "k", 1000);
	jars_card(true, 7);
	checked();
	CHECK(!icon_read("data/Java/a.jar", BOX) && !icon_read("data/Java/b.jar", BOX));
	CHECK(!icon_read("card/Java/k.jar", BOX));
	checked();
	unsigned before = written;
	checked();
	CHECK(written == before);
	unlink(at("data/Java/b.jar"));
	checked();
	CHECK(written == before + 1);
	start();
	CHECK(kept("data/Java/a.jar") == 1 && kept("card/Java/k.jar") == 1);
	CHECK(kept_as("data/Java/b.jar", 0, BOX, 'c', 0) == -1);

	jars_card(false, 0);
	CHECK(__real_rename(at("card"), at("away")) == 0);
	checked();
	CHECK(kept_as("card/Java/k.jar", 0, BOX, 'k', 0) == 1);
	/* Another card without that program. */
	mkdir(at("card"), 0755);
	jars_card(true, 8);
	checked();
	jars_card(false, 0);
	rmdir(at("card"));
	CHECK(__real_rename(at("away"), at("card")) == 0);
	jars_card(true, 7);
	checked();
	start();
	CHECK(kept("card/Java/k.jar") == 1);
	/* It was deleted elsewhere. */
	jars_card(true, 7);
	unlink(at("card/Java/k.jar"));
	checked();
	CHECK(kept_as("card/Java/k.jar", 0, BOX, 'k', 0) == -1);
	/* With the last one the file goes. */
	unlink(at("data/Java/a.jar"));
	checked();
	CHECK(file_size() == -1);
}

int main(int argc, char *argv[]) {
	if (argc != 2)
		return 2;
	fop_remove_tree(argv[1]);
	mkdir(argv[1], 0755);
	snprintf(root, sizeof(root), "%s", argv[1]);
	test_kept();
	test_changed();
	test_damaged();
	test_no_room();
	test_most();
	test_gone();
	start();
	fop_remove_tree(root);
	return check_result("test_jar_icons");
}
