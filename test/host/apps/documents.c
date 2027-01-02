/* SPDX-License-Identifier: MIT */
#include <fw89/system/archive.h>
#include <inttypes.h>
#include <pthread.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fw89/archive.h>
#include <fw89/ui.h>
#include "pdf.h"
#include "pdfjob.h"
#include "worker_stub.h"
#include <fw89/timer.h>
void fw89_app_post(int id) {
	(void)id;
}

/* pdf_open's fopen waits at the gate while it is closed. */
static pthread_mutex_t gate_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate_cv = PTHREAD_COND_INITIALIZER;
static bool gate_closed;
static int waiting;
FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
	pthread_mutex_lock(&gate_mu);
	waiting++;
	pthread_cond_broadcast(&gate_cv);
	while (gate_closed)
		pthread_cond_wait(&gate_cv, &gate_mu);
	waiting--;
	pthread_mutex_unlock(&gate_mu);
	return __real_fopen(path, mode);
}
static void gate(bool closed) {
	pthread_mutex_lock(&gate_mu);
	gate_closed = closed;
	pthread_cond_broadcast(&gate_cv);
	pthread_mutex_unlock(&gate_mu);
}
static void until_held(void) {
	pthread_mutex_lock(&gate_mu);
	while (!waiting)
		pthread_cond_wait(&gate_cv, &gate_mu);
	pthread_mutex_unlock(&gate_mu);
}

static atomic_int texts;
char *__real_pdf_read_page(const struct pdf *pdf, unsigned page,
        const struct fw89_picture_options *opts, struct bitmap **out);
char *__wrap_pdf_read_page(const struct pdf *pdf, unsigned page,
        const struct fw89_picture_options *opts, struct bitmap **out) {
	atomic_fetch_add(&texts, 1);
	return __real_pdf_read_page(pdf, page, opts, out);
}

bool fw89_text_get_glyph(enum fw89_text_style style, uint32_t c, struct fw89_glyph *f) {
	(void)style;
	static const uint8_t pixels[] = {255};
	*f = (struct fw89_glyph){.pixels = pixels,
	        .width = c == ' ' ? 0 : 1,
	        .height = 1,
	        .advance = 1,
	        .ascent = 1,
	        .y = -1,
	        .bits_per_pixel = 1};
	return true;
}

/* The job's thread is detached; this one is joinable, so the test knows when it is done. */
static pthread_t thread;
int __real_pthread_create(pthread_t *t, const pthread_attr_t *attr, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(
        pthread_t *t, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
	(void)attr;
	int r = __real_pthread_create(&thread, NULL, fn, arg);
	*t = thread;
	return r;
}

static const struct fw89_picture_options box = {.max_width = 240, .max_height = 320};

static struct pdf_job *start_job(const char *path, struct pdf *pdf, unsigned page) {
	int err;
	struct pdf_job *j = pdf_job_start(path, pdf, page, &box, &err, NULL, 0);
	if (!j)
		fprintf(stderr, "drop: no job (%d)\n", err);
	return j;
}

static void wait_done(struct pdf_job *j) {
	while (!pdf_job_done(j))
		usleep(1000);
	pthread_join(thread, NULL);
}

/* A job opens path and reads its last page; one dropped while it opens never waits for the open
   and reads no page; one dropped once done frees all it made. */
static int drop(const char *path) {
	struct pdf *pdf;
	char *text;
	struct bitmap *scan;
	struct pdf_job *j = start_job(path, NULL, 0);
	if (!j)
		return 1;
	wait_done(j);
	if (pdf_job_finish(j, &pdf, &text, &scan) || !pdf || !text) {
		fprintf(stderr, "drop: the open failed\n");
		return 1;
	}
	unsigned last = pdf_pages(pdf) - 1;
	free(text);
	free(scan);
	if (!(j = start_job(path, pdf, last)))
		return 1;
	wait_done(j);
	if (pdf_job_finish(j, &pdf, &text, &scan) || !pdf || !text) {
		fprintf(stderr, "drop: no text on page %u\n", last + 1);
		return 1;
	}
	printf("drop: %u pages, the last: %s", pdf_pages(pdf), text);
	free(text);
	free(scan);

	pdf_close(pdf);

	gate(true);
	if (!(j = start_job(path, NULL, 0)))
		return 1;
	until_held();
	int before = atomic_load(&texts);
	pdf_job_drop(j);
	gate(false);
	pthread_join(thread, NULL);
	if (atomic_load(&texts) != before) {
		fprintf(stderr, "drop: the dropped job read a page\n");
		return 1;
	}

	if (!(j = start_job(path, NULL, 0)))
		return 1;
	wait_done(j);
	pdf_job_drop(j);
	printf("drop: ok\n");
	return 0;
}

static int list(void *ctx, const char *name, int64_t size) {
	(void)ctx;
	if (size == -3)
		return !strcmp(name, "dir/first") || !strcmp(name, "dir2/other");
	printf("%s %" PRId64 "\n", name, size);
	return 0;
}
/* From when the extraction has made its folder. */
static bool cancel(void *ctx) {
	return !access(ctx, F_OK);
}

static size_t read_bytes;
ssize_t __real_read(int fd, void *buf, size_t n);
ssize_t __wrap_read(int fd, void *buf, size_t n) {
	ssize_t r = __real_read(fd, buf, n);
	read_bytes += r > 0 ? (size_t)r : 0;
	return r;
}

static bool full;
ssize_t __real_write(int fd, const void *buf, size_t n);
ssize_t __wrap_write(int fd, const void *buf, size_t n) {
	if (!full)
		return __real_write(fd, buf, n);
	errno = ENOSPC;
	return -1;
}

/* /card is the folder "card" here, with the names a FAT takes; NULL for another one. */
static const char *on_host(const char *path) {
	if (strncmp(path, "/card/", 6))
		return path;
	if (!strpbrk(path, "*?\"<>|:\\"))
		return path + 1;
	errno = EINVAL;
	return NULL;
}
int __real_mkdir(const char *path, mode_t mode);
int __wrap_mkdir(const char *path, mode_t mode) {
	path = on_host(path);
	return path ? __real_mkdir(path, mode) : -1;
}
int __real_lstat(const char *path, struct stat *st);
int __wrap_lstat(const char *path, struct stat *st) {
	path = on_host(path);
	return path ? __real_lstat(path, st) : -1;
}
int __real_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...) {
	va_list ap;
	va_start(ap, flags);
	mode_t mode = flags & O_CREAT ? va_arg(ap, mode_t) : 0;
	va_end(ap);
	path = on_host(path);
	return path ? __real_open(path, flags, mode) : -1;
}

/* Cancelled as soon as the first entry is listed, which libarchive then skips. */
static atomic_bool stop;
static int list_one(void *ctx, const char *name, int64_t size) {
	atomic_store(&stop, true);
	return list(ctx, name, size);
}
static bool stopped(void *ctx) {
	(void)ctx;
	return atomic_load(&stop);
}

static unsigned entries;
static int64_t bytes, entry_bytes;
static int wrote(void *ctx, const char *name, int64_t size) {
	(void)ctx;
	if (size == -4) {
		printf("%s is damaged\n", name);
		return 0;
	}
	if (size <= 0) {
		entries++;
		bytes += entry_bytes;
	}
	entry_bytes = size > 0 ? size : 0;
	return 0;
}

int main(int argc, char **argv) {
	if (argc == 3 && !strcmp(argv[1], "--pixels")) {
		struct pdf *d = pdf_open(argv[2]);
		struct bitmap *render;
		free(pdf_read_page(d, 0, &box, &render));
		if (render) {
			printf("%d %d\n", render->w, render->h);
			fwrite(render->px, 2, render->w * render->h, stdout);
			free(render);
		}
		pdf_close(d);
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "--stop")) {
		int r = fw89_archive_read(argv[2], NULL, -1, list_one, stopped, NULL);
		printf("%s, read %s\n", r == -ECANCELED ? "cancelled" : "not cancelled",
		        read_bytes < 2 << 20 ? "little" : "on");
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "--error")) {
		struct pdf *d = pdf_open(argv[2]);
		printf("%s\n", d ? "open" : errno == ENOTSUP ? "encrypted" : errno == EFBIG ? "large" : "damaged");
		pdf_close(d);
		return 0;
	}
	/* What an extraction (or with "-" the list) returns, and the bytes it told of. */
	if (argc == 5 && !strcmp(argv[1], "--why")) {
		bool to = strcmp(argv[3], "-") != 0;
		int r = fw89_archive_read(
		        argv[2], to ? argv[3] : NULL, atoi(argv[4]), to ? wrote : list, NULL, NULL);
		printf("%s, %u entries, %" PRId64 " bytes\n",
		        r == -ENOTSUP ? "password"
		        : r == -EBADMSG ? "damaged"
		        : r           ? "failed"
		                      : "good",
		        entries, bytes + entry_bytes);
		return 0;
	}
	/* Why a ZIP of argv[2] can't be made, also on a full drive. */
	if (argc == 4 && !strcmp(argv[1], "--zip")) {
		full = !strcmp(argv[3], "full");
		int r = fw89_archive_zip(argv[2], NULL, NULL);
		printf("%s\n", r == -ENOSPC ? "full" : r == -E2BIG ? "many" : r == -ELOOP ? "deep" : r ? "?" : "good");
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "--drop"))
		return drop(argv[2]);
	if (argc == 5)
		return fw89_archive_read(argv[1], argv[2], -1, NULL, cancel, argv[2]) != 0;
	if (argc == 3)
		return fw89_archive_zip(argv[2], NULL, NULL) != 0;
	if (argc == 2) {
		struct pdf *d = pdf_open(argv[1]);
		if (!d)
			return 1;
		for (unsigned i = 0; i < pdf_pages(d); i++) {
			struct bitmap *render;
			char *s = pdf_read_page(d, i, &box, &render);
			free(render);
			printf("[%u]%s", i, s ? s : "");
			size_t len;
			const void *scan = pdf_scan(d, i, &len);
			if (scan)
				fwrite(scan, 1, len, stdout);
			free(s);
		}
		pdf_close(d);
		return 0;
	}
	if (argc != 4)
		return 2;
	return fw89_archive_read(argv[1], strcmp(argv[2], "-") ? argv[2] : NULL, atoi(argv[3]), list,
	               NULL, NULL) != 0;
}
