/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fw89/fw89.h>
#include "archivejob.h"

#define ARCHIVE_STACK 65536

/* Shared by the app and the thread; the last of the two to let go frees it. */
struct archive_job {
	atomic_int refs;
	atomic_bool done, cancel;
	enum archive_action action;
	int index;
	unsigned cursor;
	uint8_t selected[256];
	char *path, at[512];
	pthread_mutex_t lock; /* the progress */
	char item[256];
	uint64_t before, bytes; /* of the files before item, and with it */
	struct archive_result result;
};

void archive_members_free(struct member *members, unsigned count) {
	for (unsigned i = 0; i < count; i++)
		free(members[i].name);
	free(members);
}

static void archive_put(struct archive_job *j) {
	if (atomic_fetch_sub(&j->refs, 1) != 1)
		return;
	archive_members_free(j->result.members, j->result.count);
	pthread_mutex_destroy(&j->lock);
	free(j->path);
	free(j);
}

static int archive_visit(void *ctx, const char *name, int64_t size) {
	struct archive_result *r = &((struct archive_job *)ctx)->result;
	if (strlen(name) >= 256)
		return -ENAMETOOLONG;
	if (r->count % 32 == 0) {
		void *m = realloc(r->members, (r->count + 32) * sizeof(*r->members));
		if (!m)
			return -ENOMEM;
		r->members = m;
	}
	char *copy = strdup(name);
	if (!copy)
		return -ENOMEM;
	r->members[r->count++] = (struct member){copy, size};
	return 0;
}

static int archive_wrote(void *ctx, const char *name, int64_t bytes) {
	struct archive_job *j = ctx;
	if (bytes == -3) {
		if (j->cursor >= 2048)
			return -EFBIG;
		unsigned i = j->cursor++;
		return (j->selected[i / 8] >> (i % 8)) & 1;
	}
	pthread_mutex_lock(&j->lock);
	if (bytes <= 0) {
		snprintf(j->item, sizeof(j->item), "%s", fw89_path_name(name));
		j->before = j->bytes;
	} else {
		j->bytes = j->before + (uint64_t)bytes;
	}
	pthread_mutex_unlock(&j->lock);
	return 0;
}

void archive_job_progress(struct archive_job *j, char *item, size_t len, uint64_t *bytes) {
	pthread_mutex_lock(&j->lock);
	snprintf(item, len, "%s", j->item);
	*bytes = j->bytes;
	pthread_mutex_unlock(&j->lock);
}

static bool archive_cancelled(void *ctx) {
	return atomic_load(&((struct archive_job *)ctx)->cancel);
}

static int extract_new(struct archive_job *j) {
	for (int i = 1; i <= 99; i++) {
		int len = snprintf(j->result.dest, sizeof(j->result.dest), "%s/%s.out%d", j->at,
		        fw89_path_name(j->path), i);
		if (len >= (int)sizeof(j->result.dest))
			return -ENAMETOOLONG;
		j->cursor = 0;
		int err = fw89_archive_read(
		        j->path, j->result.dest, j->index, archive_wrote, archive_cancelled, j);
		if (err != -EEXIST)
			return err;
	}
	return -EEXIST;
}

/* An open folder keeps the card mounted: between two entries a PC could take it. */
static int archive_extract(struct archive_job *j) {
	DIR *hold = fw89_path_within(j->at, FW89_DIR_CARD) ? opendir(FW89_DIR_CARD) : NULL;
	int err = extract_new(j);
	if (hold)
		closedir(hold);
	return err;
}

static void *archive_run(void *arg) {
	struct archive_job *j = arg;
	j->result.err = j->action == ARCHIVE_PACK   ? fw89_archive_zip(j->path, archive_cancelled, j)
	                : j->action == ARCHIVE_LIST ? fw89_archive_read(j->path, NULL, -1,
	                                                      archive_visit, archive_cancelled, j)
	                                            : archive_extract(j);
	atomic_store(&j->done, true);
	archive_put(j);
	return NULL;
}

static struct archive_job *start_job(enum archive_action action, const char *path, const char *at,
        int index, const uint8_t *selected, int *err) {
	struct archive_job *j = calloc(1, sizeof(*j));
	if (!j || strlen(at) >= sizeof(j->at) || !(j->path = strdup(path))) {
		*err = j && strlen(at) >= sizeof(j->at) ? -ENAMETOOLONG : -ENOMEM;
		free(j);
		return NULL;
	}
	atomic_init(&j->refs, 2);
	atomic_init(&j->done, false);
	atomic_init(&j->cancel, false);
	pthread_mutex_init(&j->lock, NULL);
	j->action = action;
	j->index = index;
	if (selected)
		memcpy(j->selected, selected, sizeof(j->selected));
	strcpy(j->at, at);
	pthread_attr_t attr;
	pthread_t t;
	pthread_attr_init(&attr);
	int r = pthread_attr_setstacksize(&attr, ARCHIVE_STACK);
	if (!r)
		r = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	if (!r)
		r = pthread_create(&t, &attr, archive_run, j);
	pthread_attr_destroy(&attr);
	*err = -r;
	if (r) {
		pthread_mutex_destroy(&j->lock);
		free(j->path);
		free(j);
		return NULL;
	}
	return j;
}

bool archive_job_done(const struct archive_job *j) {
	return atomic_load(&j->done);
}

void archive_job_finish(struct archive_job *j, struct archive_result *out) {
	*out = j->result;
	j->result.members = NULL;
	j->result.count = 0;
	archive_put(j);
}

void archive_job_drop(struct archive_job *j) {
	atomic_store(&j->cancel, true);
	archive_put(j);
}

struct archive_job *archive_job_start(
        enum archive_action action, const char *path, const char *at, int index, int *err) {
	return start_job(action, path, at, index, NULL, err);
}
struct archive_job *archive_selected(
        const char *path, const char *at, const uint8_t *selected, int *err) {
	return start_job(ARCHIVE_EXTRACT, path, at, -2, selected, err);
}
