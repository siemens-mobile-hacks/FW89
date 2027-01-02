/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <errno.h>
#include <fw89/timer.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fw89/fw89.h>
#include <fw89/system/archive.h>
#include "archivejob.h"

#define ARCHIVE_STACK 65536

/* Shared by the app and the thread; the last of the two to let go frees it. */
struct archive_job {
	atomic_int refs;
	int notify;
	atomic_bool done, cancel;
	enum archive_action action;
	int index;
	unsigned cursor;
	uint8_t selected[256];
	char *path, at[512];
	pthread_mutex_t lock; /* the progress */
	char item[256];
	uint64_t reported;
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

static int archive_visit(const struct fw89_archive_entry *entry, void *ctx) {
	const char *name = entry->path;
	int64_t size = entry->is_folder ? -2 : entry->size_known ? (int64_t)entry->size : -1;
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

static bool archive_wanted(struct archive_job *j) {
	unsigned i = j->cursor++;
	if (j->index >= 0)
		return i == (unsigned)j->index;
	return i < sizeof(j->selected) * 8 && ((j->selected[i / 8] >> (i % 8)) & 1);
}

static void archive_wrote(struct archive_job *j, const char *name, uint64_t bytes) {
	pthread_mutex_lock(&j->lock);
	if (!bytes) {
		snprintf(j->item, sizeof(j->item), "%s", fw89_path_file_name(name));
		j->before = j->bytes;
	} else {
		j->bytes = j->before + bytes;
	}
	pthread_mutex_unlock(&j->lock);
	if (!bytes || (j->bytes >> 18) != j->reported) {
		j->reported = j->bytes >> 18;
		fw89_app_post(j->notify);
	}
}

/* fw89_archive_read's calls for an extraction (fw89/system/archive.h). */
static int archive_step(void *ctx, const char *name, int64_t size) {
	struct archive_job *j = ctx;
	struct archive_result *r = &j->result;
	if (size == -3)
		return archive_wanted(j);
	if (size != -4)
		archive_wrote(j, name, size > 0 ? (uint64_t)size : 0);
	else if (!r->damaged++)
		snprintf(r->first_damaged, sizeof(r->first_damaged), "%s", name);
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
		        fw89_path_file_name(j->path), i);
		if (len >= (int)sizeof(j->result.dest))
			return -ENAMETOOLONG;
		j->cursor = 0;
		int err = fw89_archive_read(j->path, j->result.dest, j->index == -1 ? -1 : -2, archive_step,
		        archive_cancelled, j);
		if (err != -EEXIST)
			return err;
	}
	return -EEXIST;
}

/* An open folder keeps the card mounted: between two entries a PC could take it. */
static int archive_extract(struct archive_job *j) {
	DIR *hold = fw89_path_is_within(j->at, FW89_FOLDER_CARD) ? opendir(FW89_FOLDER_CARD) : NULL;
	int err = extract_new(j);
	if (hold)
		closedir(hold);
	return err;
}

/* j->path: one source, or as Files writes it: the destination, "@" with the compression level and
 * absolute sources, a line each. */
static int pack(struct archive_job *j) {
	char *next = strchr(j->path, '\n');
	if (!next) {
		char dest[512];
		const char *source = j->path;
		if (snprintf(dest, sizeof(dest), "%s.zip", source) >= (int)sizeof(dest))
			return -ENAMETOOLONG;
		return fw89_archive_create_zip(dest, &source, 1, 6, archive_cancelled, j);
	}
	*next++ = 0;
	if (next[0] != '@' || next[1] < '0' || next[1] > '9' || next[2] != '\n')
		return -EINVAL;
	unsigned level = (unsigned)(next[1] - '0');
	next += 3;
	unsigned count = 1;
	for (char *p = next; *p; p++)
		count += *p == '\n';
	const char **paths = calloc(count, sizeof(*paths));
	if (!paths)
		return -ENOMEM;
	for (unsigned i = 0; i < count; i++) {
		paths[i] = next;
		next = strchr(next, '\n');
		if (next)
			*next++ = 0;
	}
	int err = fw89_archive_create_zip(j->path, paths, count, level, archive_cancelled, j);
	free(paths);
	return err;
}

static int archive_run(int id, void *arg) {
	(void)id;
	struct archive_job *j = arg;
	j->result.err = j->action == ARCHIVE_PACK ? pack(j)
	                : j->action == ARCHIVE_LIST ? fw89_archive_list(j->path, archive_visit,
	                                                      archive_cancelled, j)
	                                            : archive_extract(j);
	return 0;
}
static void job_finished(int status, void *ctx) {
	struct archive_job *j = ctx;
	if (status)
		j->result.err = status;
	atomic_store(&j->done, true);
	fw89_app_post(j->notify);
}
static void job_release(void *ctx) {
	archive_put(ctx);
}

static struct archive_job *start_job(enum archive_action action, const char *path, const char *at,
        int index, const uint8_t *selected, int *err, fw89_app *app, int notify) {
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
	j->notify = notify;
	const struct fw89_work_definition def = {.run = archive_run,
	        .done = job_finished,
	        .release = job_release,
	        .stack_bytes = ARCHIVE_STACK};
	int r = fw89_work_start(app, &def, j);

	*err = r < 0 ? r : 0;
	if (r < 0) {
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

struct archive_job *archive_job_start(enum archive_action action, const char *path, const char *at,
        int index, int *err, fw89_app *app, int notify) {
	return start_job(action, path, at, index, NULL, err, app, notify);
}
struct archive_job *archive_selected(const char *path, const char *at, const uint8_t *selected,
        int *err, fw89_app *app, int notify) {
	return start_job(ARCHIVE_EXTRACT, path, at, -2, selected, err, app, notify);
}
