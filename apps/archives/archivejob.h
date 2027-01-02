/* SPDX-License-Identifier: MIT */
/*
 * Reading, extracting or making an archive on a thread of its own (archivejob.c). A dropped job is
 * cancelled and never waited for: unpacking can take long between two looks at the cancel flag.
 */
#pragma once
#include <fw89/work.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct archive_job;

struct member {
	char *name;
	int64_t size; /* -1 unknown, -2 a directory (fw89/archive.h) */
};

enum archive_action {
	ARCHIVE_LIST,
	ARCHIVE_PACK,   /* path into path.zip, or several entries (fw89_archive_zip) */
	ARCHIVE_EXTRACT /* entry index, or -1 for all, into a new folder in at */
};

struct archive_result {
	int err;
	struct member *members; /* ARCHIVE_LIST's; the caller's to free */
	unsigned count;
	char dest[512]; /* ARCHIVE_EXTRACT's new folder */
	unsigned damaged; /* files left out of it, and the first of them */
	char first_damaged[256];
};

/* NULL with *err set when it can't start. */
struct archive_job *archive_job_start(enum archive_action action, const char *path, const char *at,
        int index, int *err, fw89_app *app, int notify);
struct archive_job *archive_selected(const char *path, const char *at, const uint8_t *selected,
        int *err, fw89_app *app, int notify);
bool archive_job_done(const struct archive_job *j);
/* Once it is done: takes its result and frees it. */
void archive_job_finish(struct archive_job *j, struct archive_result *out);
/* An extraction's file now being written, and the bytes written so far. */
void archive_job_progress(struct archive_job *j, char *item, size_t len, uint64_t *bytes);
/* Cancels it and lets it go at once; an extraction then removes what it made. */
void archive_job_drop(struct archive_job *j);
void archive_members_free(struct member *members, unsigned count);
