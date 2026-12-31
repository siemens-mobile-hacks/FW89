/* SPDX-License-Identifier: MIT */
#include <fw89/system/fs.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/fs.h>
#include <fw89/system/calls.h>

/* One file for each list, written once for a call: a restart loses none that ended. */
struct file {
	uint32_t magic, count, check;
	struct calls_entry e[CALLS_MAX];
};
#define MAGIC 0x314c4143u /* "CAL1" */
#define SIZE(n) (offsetof(struct file, e) + (n) * sizeof(struct calls_entry))

static uint32_t check(const struct file *f) {
	const unsigned char *p = (const unsigned char *)f->e;
	uint32_t v = 2166136261u ^ f->count;

	for (size_t i = 0; i < f->count * sizeof(f->e[0]); i++)
		v = (v ^ p[i]) * 16777619u;
	return v;
}

static bool read_file(int fd, struct file *f) {
	ssize_t n = read(fd, f, sizeof(*f));
	bool ok = n >= (ssize_t)SIZE(0) && f->magic == MAGIC && f->count <= CALLS_MAX &&
	          n == (ssize_t)SIZE(f->count) && f->check == check(f);

	close(fd);
	for (unsigned i = 0; ok && i < f->count; i++)
		ok = memchr(f->e[i].number, 0, sizeof(f->e[i].number)) != NULL;
	return ok;
}

static bool complete(const char *path, void *ctx) {
	int fd = open(path, O_RDONLY);

	return fd >= 0 && read_file(fd, ctx);
}

static int path_of(enum calls_list list, char path[128]) {
	char name[] = {(char)('0' + list), 0};

	return list < CALLS_LISTS ? fw89_app_get_file_path("calls", name, path, 128) : -EINVAL;
}

static int load(enum calls_list list, struct file *f) {
	char path[128];
	int err = path_of(list, path);

	f->count = 0;
	if (err)
		return err;
	int fd = fw89_file_open_legacy(path, complete, f);
	if (fd == -ENOENT) {
		f->count = 0;
		return 0;
	}
	if (fd >= 0 && read_file(fd, f))
		return 0;
	f->count = 0;
	return fd < 0 ? fd : -EBADMSG;
}

static int store(enum calls_list list, struct file *f) {
	char path[128];
	int err = path_of(list, path);

	f->magic = MAGIC;
	f->check = check(f);
	return err ? err : fw89_file_replace(path, f, SIZE(f->count));
}

int calls_read(enum calls_list list, struct calls_entry e[CALLS_MAX]) {
	struct file *f = malloc(sizeof(*f));

	if (!f)
		return -ENOMEM;
	int err = load(list, f), n = (int)f->count;
	memcpy(e, f->e, f->count * sizeof(e[0]));
	free(f);
	return err ? err : n;
}

int calls_add(enum calls_list list, const char *number, uint32_t when, uint32_t seconds) {
	struct file *f = malloc(sizeof(*f));
	struct calls_entry new = {.times = 1, .when = when, .seconds = seconds};
	unsigned i;

	if (!f)
		return -ENOMEM;
	int err = load(list, f);
	/* A damaged list starts anew: the calls to come matter more. */
	if (err && err != -EBADMSG) {
		free(f);
		return err;
	}
	strncpy(new.number, number, sizeof(new.number) - 1);
	for (i = 0; i < f->count && strcmp(f->e[i].number, new.number); i++)
		;
	if (i < f->count)
		new.times = f->e[i].times < UINT8_MAX ? (uint8_t)(f->e[i].times + 1) : UINT8_MAX;
	else if (f->count < CALLS_MAX)
		f->count++;
	else
		i--;
	memmove(&f->e[1], &f->e[0], i * sizeof(f->e[0]));
	f->e[0] = new;
	err = store(list, f);
	free(f);
	return err;
}

int calls_delete(enum calls_list list, int i) {
	struct file *f = malloc(sizeof(*f));

	if (!f)
		return -ENOMEM;
	int err = load(list, f);
	if (i < 0) {
		f->count = 0;
	} else if (!err && (unsigned)i < f->count) {
		f->count--;
		memmove(&f->e[i], &f->e[i + 1], (f->count - (unsigned)i) * sizeof(f->e[0]));
	} else {
		free(f);
		return err ? err : -ENOENT;
	}
	err = store(list, f);
	free(f);
	return err;
}
