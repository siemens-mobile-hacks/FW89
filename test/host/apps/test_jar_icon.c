/* SPDX-License-Identifier: MIT */
/* The icon reader of Apps (apps/apps/icon.c) on a jar cut short: an error, and nothing kept
   (LeakSanitizer). Closing the list doesn't wait for a read that hangs. */
#include <fw89/system/app.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/system/jars.h>

#include "icon.h"

#include "../lib/check.h"

long fw89_inflate(void *dst, size_t cap, const void *src, size_t len) {
	(void)dst, (void)cap, (void)src, (void)len;
	return -EBADMSG;
}

int fw89_picture_open_from_memory(const void *data, size_t len, const struct fw89_picture_options *o,
        struct fw89_picture **p) {
	(void)data, (void)len, (void)o, (void)p;
	return -EINVAL;
}

void fw89_picture_close(struct fw89_picture *p) {
	(void)p;
}

int jar_icons_get(const char *path, uint32_t stamp, unsigned box, uint16_t **px, uint16_t *w,
        uint16_t *h) {
	(void)path, (void)stamp, (void)box, (void)px, (void)w, (void)h;
	return -ENOENT;
}

int jar_icons_read(const char *path, unsigned box, uint16_t **px, uint16_t *w, uint16_t *h) {
	return jar_icon(path, NULL, box, px, w, h);
}

void fw89_list_refresh_visible_rows(fw89_screen *s) {
	(void)s;
}

static int start_timer(fw89_app *app, uint32_t ms, bool repeat, void (*fn)(void *),
        void *ctx) {
	(void)app, (void)ms, (void)repeat, (void)fn, (void)ctx;
	return -1;
}

int fw89_timer_start_once(fw89_app *app, unsigned ms, fw89_timer_callback fn, void *ctx) {
	return start_timer(app, ms, false, fn, ctx);
}

int fw89_timer_start_repeating(fw89_app *app, unsigned ms, fw89_timer_callback fn, void *ctx) {
	return start_timer(app, ms, true, fn, ctx);
}

int fw89_app_listen(fw89_app *app, fw89_timer_callback fn, void *ctx) {
	return start_timer(app, 1, true, fn, ctx);
}
void fw89_app_post(int id) {
	(void)id;
}
void fw89_timer_stop(int t) {
	(void)t;
}

static void put(uint8_t *p, uint32_t v, int n) {
	for (int i = 0; i < n; i++)
		p[i] = (uint8_t)(v >> 8 * i);
}

/* A jar whose manifest has csize packed bytes, of which 4 are there. */
static int icon_of(uint16_t method, uint32_t csize) {
	static const char name[] = "META-INF/MANIFEST.MF";
	enum { N = sizeof(name) - 1, DIR = 30 + N + 4, END = DIR + 46 + N };
	uint8_t jar[END + 22] = {0};
	put(jar, 0x04034b50, 4);
	put(jar + 26, N, 2);
	memcpy(jar + 30, name, N);
	put(jar + DIR, 0x02014b50, 4);
	put(jar + DIR + 10, method, 2);
	put(jar + DIR + 20, csize, 4);
	put(jar + DIR + 24, method ? 100 : csize, 4);
	put(jar + DIR + 28, N, 2);
	memcpy(jar + DIR + 46, name, N);
	put(jar + END, 0x06054b50, 4);
	put(jar + END + 10, 1, 2);
	put(jar + END + 12, 46 + N, 4);
	put(jar + END + 16, DIR, 4);

	char path[] = "/tmp/fw89-jar-icon-XXXXXX";
	int fd = mkstemp(path);
	uint16_t *px, w, h;
	if (fd < 0 || write(fd, jar, sizeof(jar)) != (ssize_t)sizeof(jar))
		return 1;
	close(fd);
	int err = jar_icon(path, NULL, 36, &px, &w, &h);
	unlink(path);
	return err;
}

static atomic_bool hold, held;
int __real_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...) {
	while (hold) {
		held = true;
		usleep(1000);
	}
	return __real_open(path, flags, 0600);
}

static void stuck(int sig) {
	(void)sig;
	static const char text[] = "FAIL: icons_free waits for the read\n";
	if (write(STDERR_FILENO, text, sizeof(text) - 1) > 0)
		_exit(1);
}

static unsigned threads(void) {
	unsigned n = 0;
	DIR *d = opendir("/proc/self/task");
	for (struct dirent *e; d && (e = readdir(d));)
		n += e->d_name[0] != '.';
	if (d)
		closedir(d);
	return n;
}

static void test_held_read(void) {
	struct fw89_row row = {0};
	struct icons *c = icons_new(NULL, 36, 0);
	hold = true;
	icons_row(c, "/nonexistent/a.jar", 0, &row);
	for (int i = 0; i < 1000 && !held; i++)
		usleep(5000);
	CHECK(held);
	signal(SIGALRM, stuck);
	alarm(10);
	icons_free(c);
	alarm(0);
	hold = false;
	for (int i = 0; i < 1000 && threads() > 1; i++)
		usleep(5000);
	CHECK(threads() == 1);
}

int main(void) {
	test_held_read();
	CHECK(icon_of(8, 5000) == -ENOENT); /* the data ends early */
	CHECK(icon_of(0, 5000) == -ENOENT);
	CHECK(icon_of(8, 4) < 0); /* it does not inflate */
	return check_result("test_jar_icon");
}
