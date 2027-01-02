/* SPDX-License-Identifier: MIT */
/*
 * File operations of Files and Disk usage (apps/files/fop.c, built into each), off the UI thread:
 * copy, move and delete of a file or a folder tree, with progress, cancel, and clean-up of a
 * partial copy. POSIX only (it has host tests: test/host/apps/test_fop.c).
 *
 * A copy (or a move to another drive) writes a new tree at dst; when it fails or is cancelled,
 * everything written there is removed again, so dst never holds a partial file. A move on one drive
 * is a rename. A move to another drive copies, then deletes what it copied from the source; if that
 * delete fails, the copy stays and the error is reported (fop_progress.removing). Files that came
 * to the source or changed during the copy stay there: the move ends with -ENOTEMPTY.
 *
 * What is at dst already is refused, written into or replaced: enum fop_onto.
 *
 * An operation works on a list of entries of one folder (struct fop_list), one after the other; a
 * single file or folder is a list of one. Each entry is finished, its originals deleted too, before
 * the next begins. One that fails is noted and the others go on, unless none of them can succeed
 * either: the drive is full or gone, or the operation was cancelled.
 */
#pragma once

#include <stdatomic.h>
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
	FOP_WORK, /* fop_start_work */
};

/* What becomes of something that has dst's name. */
enum fop_onto {
	FOP_REFUSE, /* nothing is written: -EEXIST */
	/* A folder is written into. A file in both places is up to enum fop_both. When it fails or is
	   cancelled, the files brought whole stay (fop_progress.copied), and no original is deleted
	   that another drive has a copy of. */
	FOP_MERGE,
	/* The new one is brought whole under a free name beside the old one, then they change places,
	   and only then is the old one deleted. */
	FOP_REPLACE,
	FOP_REPLACE_FIRST, /* the old one is deleted first: when there is room only then */
	/* It is up to enum fop_both when its turn comes; one copied onto itself gets a free name. */
	FOP_DECIDE,
};

/* A file whose place in the folder written into is taken. When a folder and a file have the same
   name, neither replaces the other: FOP_OVERWRITE keeps both. */
enum fop_both {
	FOP_ASK, /* fop_progress.asking, fop_answer */
	FOP_OVERWRITE,
	FOP_SKIP,
	FOP_KEEP, /* the new one gets a free name */
	FOP_INTO, /* the folder is written into (fop_progress.asking_folder) */
};

struct fop_scan {
	uint32_t files;      /* regular files */
	uint32_t dirs;       /* folders, the top one included */
	uint64_t bytes;      /* of the files */
	size_t name_max;     /* the longest name (fw89_file_name_utf16_units()), the top one included */
	char long_name[256]; /* that name (cut at 255 bytes) */
	uint32_t protected;  /* files without write permission */
	char bad_name[256];  /* the first name a FAT card refuses, or "" */
};

enum fop_there_kind {
	FOP_NOTHING,
	FOP_FILE,
	FOP_FOLDER
};

/* What has the name a copy is to get. */
struct fop_there {
	int kind;            /* enum fop_there_kind */
	uint64_t old_bytes;  /* of the files in it; of a folder only when a folder comes */
	uint32_t both;       /* files whose place in it is taken */
	uint64_t both_bytes; /* of the new ones among them */
	uint32_t folders;    /* of several entries: folders whose place is taken by a folder */
	/* What the entries with fop_item.stays hold, without the files counted in both. */
	uint32_t stay_files, stay_dirs;
	uint64_t stay_bytes;
};

enum {
	FOP_WAITING = 1
}; /* fop_item.err: not done yet */

struct fop_item {
	uint32_t name;  /* its place in fop_list.names */
	uint32_t files; /* in it, from the scan, as bytes */
	uint64_t bytes;
	int16_t err; /* FOP_WAITING, 0 or a negative errno */
	bool dir;
	/* Only for a clipboard list: source identity and requested operation. */
	bool move, skipped;
	bool stays; /* moved on its own drive, where it needs no more room */
	int64_t stamp, length;
};

/* Entries of one folder. An operation holds it too: the last fop_list_put frees it. */
struct fop_list {
	char dir[FOP_PATH_MAX]; /* ends in "/", or "" for the current folder */
	unsigned n, cap;
	struct fop_item *items;
	char *names;
	size_t names_len, names_cap;
	/* Two entries whose names a drive takes for the same: found by a scan with a destination. */
	bool twice;
	bool clipboard, direct; /* clipboard names are absolute, with an empty dir */
	unsigned twice_at;
	atomic_int refs;
};

/* An empty list of dir's entries; NULL without memory. */
struct fop_list *fop_list_new(const char *dir);
/* A list of one: path. */
struct fop_list *fop_list_of(const char *path, bool dir);
/* 0, -ENOMEM or -ENAMETOOLONG. */
int fop_list_add(struct fop_list *l, const char *name, bool dir);
struct fop_list *fop_list_hold(struct fop_list *l);
void fop_list_put(struct fop_list *l); /* NULL is fine */
const char *fop_list_name(const struct fop_list *l, unsigned i);
void fop_list_path(const struct fop_list *l, unsigned i, char out[FOP_PATH_MAX]);

/* Counts what path holds (itself if a file). 0 or a negative errno. */
int fop_scan(const char *path, struct fop_scan *out);
/* The same, and what is at dst already. */
int fop_look(const char *src, const char *dst, struct fop_scan *out, struct fop_there *there);
/* path is dir or below it, as the drives compare names: without regard to case. */
bool fop_within(const char *path, const char *dir);

/*
 * The bytes a copy of scan needs on a file system with blocks of bsize bytes: each file rounded
 * up to whole blocks, and each folder `dir_blocks` blocks (1 on both: a FAT cluster, or the 1 KiB
 * fragment sieffs counts in, its entry costing far less).
 */
uint64_t fop_need(const struct fop_scan *scan, uint64_t bsize, unsigned dir_blocks);

/* dir/name into out, or dir/"base (2).ext", "(3)", ... when that is taken (a folder's name has
   no extension); a base too long for the drive with the number is cut. 0, -ENAMETOOLONG, or
   -EEXIST when 999 are taken. */
int fop_unique(const char *dir, const char *name, bool is_dir, char *out, size_t len);

/* Deletes path and everything in it now, on the calling thread. 0 or the first error. */
int fop_remove_tree(const char *path);

struct fop_progress {
	char item[256];      /* the name of the file being worked on */
	uint32_t index;      /* 1-based number of that file */
	uint32_t files;      /* of the scan */
	uint64_t done;       /* bytes copied (copy, move to another drive) */
	uint64_t total;      /* bytes of the scan */
	uint32_t copied;     /* files brought whole */
	uint32_t skipped;    /* files left out by FOP_SKIP */
	bool asking;         /* the thread waits for fop_answer about item */
	bool asking_kinds;   /* one of the two is a folder: FOP_OVERWRITE isn't offered */
	bool asking_folder;  /* an entry of several, and both are folders: FOP_INTO is offered */
	uint32_t items_done; /* entries of the list that are done */
	char failed[256];    /* the first entry that failed (cut at 255 bytes) */
	bool removing;       /* all is copied; the originals are being deleted */
	bool old_gone;       /* FOP_REPLACE_FIRST has deleted the old one */
	bool partial;        /* part of a failed copy couldn't be removed */
	char old_left[256];  /* the replaced one couldn't be deleted whole and has this name now */
	bool finished;
	int err; /* when finished: 0, -ECANCELED or a negative errno, of several the first */
};

typedef struct fop fop;

/*
 * Starts kind on a thread: src is a file or folder; dst the new path (copy, move; NULL for
 * delete), scan what fop_scan said about src. For FOP_SCAN scan is NULL and dst may be. prio > 0
 * sets the thread's priority (SCHED_FIFO). NULL with *err set on failure.
 */
fop *fop_start(int kind, const char *src, const char *dst, const struct fop_scan *scan, int prio,
        int *err);
/* The same for a dst that may exist. */
fop *fop_start_onto(int kind, const char *src, const char *dst, enum fop_onto onto,
        enum fop_both both, const struct fop_scan *scan, int prio, int *err);
/* The same for a list, which the operation holds: dst is the new path of a list of one, the folder
   of several. A scan writes the items' files and bytes and says of several entries together what
   it says of one, except old_bytes. An entry that is gone counts as nothing in it. */
fop *fop_start_list(int kind, struct fop_list *list, const char *dst, enum fop_onto onto,
        enum fop_both both, const struct fop_scan *scan, int prio, int *err);
/*
 * Another job on such a thread, with the same progress, cancel and priority: what it returns is
 * fop_progress.err. release gets ctx once nothing uses it any more, on any thread, and before the
 * return when the thread can't start.
 */
typedef int (*fop_work)(fop *op, void *ctx);
fop *fop_start_work(struct fop_list *list, fop_work work, void (*release)(void *ctx), void *ctx,
        int prio, int *err);
/* For the job itself: whether it was cancelled; the file it is at; the bytes it will copy. */
bool fop_stopped(const fop *op);
void fop_at(fop *op, const char *item, uint32_t index, uint32_t files);
void fop_total(fop *op, uint64_t bytes);
/* Copies the file src of the entry fop_at() named to the free name dst, down to the disk; dst is gone
   again after an error. */
int fop_bring(fop *op, const char *src, const char *dst);
/* Entry i of the list has ended. last: it is what stops the others, too. */
void fop_item_done(fop *op, unsigned i, int err, bool last);

/* Around every operation but a scan, on its thread; NULL: nothing. False from fop_begin ends it at
   once with -ECANCELED. */
extern bool (*fop_begin)(void);
extern void (*fop_end)(void);

void fop_watch(fop *op, void (*post)(int), int signal);
void fop_get(fop *op, struct fop_progress *out);
/* The answer while p.asking; all: for every further file too. */
void fop_answer(fop *op, enum fop_both both, bool all);
/* Stop between copy chunks or delete entries. Already deleted entries stay deleted. */
void fop_cancel(fop *op);
/* Waits for the thread to end and frees op; returns its result (see fop_progress.err). */
int fop_finish(fop *op);
/* there may be NULL. */
int fop_finish_scan(fop *op, struct fop_scan *out, struct fop_there *there);
/* Cancels and lets go of op without waiting: the thread removes a partial copy and frees op. */
void fop_drop(fop *op);
