/* SPDX-License-Identifier: MIT */
/*
 * File operations of Files and Disk usage (apps/files/fop.c, built into each), off the UI thread:
 * copy, move and delete of a file or a folder tree, with progress, cancel, and clean-up of a
 * partial copy. POSIX only (it has host tests: test/host/apps/test_fop.c).
 *
 * A copy (or a move to another drive) writes a new tree at dst, which must not exist; when it
 * fails or is cancelled, everything written there is removed again, so dst never holds a partial
 * file. A move on one drive is a rename. A move to another drive copies, then deletes what it
 * copied from the source; if that delete fails, the copy stays and the error is reported. Files
 * that came to the source or changed during the copy stay there: the move ends with -ENOTEMPTY.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FOP_PATH_MAX 512
/* Folders below the top one that scan, copy and delete go into; deeper gives -ELOOP. Each level
   costs a stack frame of about 160 bytes on the 16 KiB UI and operation threads. */
#define FOP_DEPTH_MAX 32

enum fop_kind {
	FOP_COPY,
	FOP_MOVE,
	FOP_DELETE,
	FOP_SCAN,
};

struct fop_scan {
	uint32_t files;      /* regular files */
	uint32_t dirs;       /* folders, the top one included */
	uint64_t bytes;      /* of the files */
	size_t name_max;     /* the longest name (fw89_name_units()), the top one included */
	char long_name[256]; /* that name (cut at 255 bytes) */
	uint32_t protected;  /* files without write permission */
};

/* Counts what path holds (itself if a file). 0 or a negative errno. */
int fop_scan(const char *path, struct fop_scan *out);

/*
 * The bytes a copy of scan needs on a file system with blocks of bsize bytes: each file rounded
 * up to whole blocks, and each folder `dir_blocks` blocks (1 on both: a FAT cluster, or the 1 KiB
 * fragment sieffs counts in, its entry costing far less).
 */
uint64_t fop_need(const struct fop_scan *scan, uint64_t bsize, unsigned dir_blocks);

/* dir/name into out, or dir/"base (2).ext", "(3)", ... when that is taken (a folder's name has
   no extension). 0, -ENAMETOOLONG, or -EEXIST when 999 are taken. */
int fop_unique(const char *dir, const char *name, bool is_dir, char *out, size_t len);

/* Deletes path and everything in it now, on the calling thread. 0 or the first error. */
int fop_remove_tree(const char *path);

struct fop_progress {
	char item[256]; /* the name of the file being worked on */
	uint32_t index; /* 1-based number of that file */
	uint32_t files; /* of the scan */
	uint64_t done;  /* bytes copied (copy, move to another drive) */
	uint64_t total; /* bytes of the scan */
	bool finished;
	int err; /* when finished: 0, -ECANCELED or a negative errno */
};

typedef struct fop fop;

/*
 * Starts kind on a thread: src is a file or folder; dst the new path (copy, move; NULL for
 * delete), scan what fop_scan said about src. For FOP_SCAN both dst and scan are NULL. prio > 0 sets the thread's priority (SCHED_FIFO).
 * NULL with *err set on failure.
 */
fop *fop_start(int kind, const char *src, const char *dst, const struct fop_scan *scan, int prio,
        int *err);
void fop_get(fop *op, struct fop_progress *out);
/* Stop between copy chunks or delete entries. Already deleted entries stay deleted. */
void fop_cancel(fop *op);
/* Waits for the thread to end and frees op; returns its result (see fop_progress.err). */
int fop_finish(fop *op);
int fop_finish_scan(fop *op, struct fop_scan *out);
/* Cancels and lets go of op without waiting: the thread removes a partial copy and frees op. */
void fop_drop(fop *op);
