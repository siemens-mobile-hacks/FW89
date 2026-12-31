/* SPDX-License-Identifier: MIT */
/* The files that hold targets (fw89/system/target.h): a checked list of records, replaced whole. */
#pragma once

#include <fw89/system/fs.h>
#include <fw89/system/target.h>

struct target_record {
	uint8_t place;
	struct fw89_target target;
};

/* Calls each() for every record. 0, -ENOENT, -EBADMSG for a file that is damaged or another
   format's, or the error of reading. */
int target_file_read(const char *path, void (*each)(const struct target_record *r, void *ctx),
        void *ctx);

/* Whether file is a whole one (fw89_file_open_legacy). */
bool target_file_complete(const char *file, void *ctx);

struct target_writer {
	unsigned char *data;
	size_t len, cap;
	int err;
};
void target_file_add(struct target_writer *w, uint8_t place, const char *id, const char *name);
/* Replaces path and frees w's memory. */
int target_file_commit(struct target_writer *w, const char *path);
