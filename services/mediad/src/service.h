/* SPDX-License-Identifier: MIT */
#ifndef FW89_MEDIAD_SERVICE_H
#define FW89_MEDIAD_SERVICE_H

#include "folder.h"
#include "internal.h"
#include "writer.h"

#define MD_DIR_MAX 160

struct scan;

struct mediad {
	struct mediad_config cfg;
	char roots[MEDIAD_MAX_ROOTS][MD_DIR_MAX];
	unsigned n_roots;
	char cache_dir[MD_DIR_MAX], playlist_dir[MD_DIR_MAX];
	char idx_path[MD_DIR_MAX + 16], pack_path[MD_DIR_MAX + 16];
	char queue_path[MD_DIR_MAX + 16], state_path[MD_DIR_MAX + 16], state_path2[MD_DIR_MAX + 16];
	struct md_thumb_cfg tc;

	struct mdx idx;
	struct mdt thumbs;
	uint32_t generation;

	struct scan *scan;
	struct mediad_scan_stats stats;
	bool reparse; /* the next scan reads every file again (mediad_set_legacy) */

	/* Queue: items in their base order, order[] the play order (indices into items). */
	uint32_t *items, *order;
	uint32_t qlen, qcap;
	uint32_t cur; /* position in order[], MDX_NONE when empty */
	bool shuffle;
	uint8_t repeat, state;
	uint32_t position_ms;
	uint32_t rng;
	uint32_t failures;
	struct md_writer state_writer;
	uint32_t state_seq; /* of the newest state */
	bool queue_saved;  /* queue_path holds items */
	bool queue_unread; /* queue_path holds a queue that couldn't be loaded yet: not overwritten */
	bool queue_held;   /* queue_path holds the queue as it was with the drive that is out: not
	                      overwritten until something plays, and loaded when its song is back */

	/* Items that are files are of this folder. Until it is read the queue is the opened file, and
	 * what moves the place waits: */
	struct md_folder folder;
	int32_t steps; /* places to go on */
	bool song_over, song_failed; /* and it plays no more */

	char asked[MDX_PATH_MAX]; /* MEDIAD_REQ_PATH */

	/* The last playlist opened as a view. */
	uint32_t pl_id, pl_gen, pl_n;
	uint32_t *pl_ids;
};

int md_scan_start(struct mediad *md);
int md_scan_step(struct mediad *md, unsigned budget);
void md_scan_abort(struct mediad *md);

/* After a new index is in place: maps the queue's ids from old to new by path. */
void md_queue_remap(struct mediad *md, uint32_t *map);
int md_queue_load(struct mediad *md);
/* The held queue's song is in the index again. */
bool md_queue_back(struct mediad *md);
/* The folder has been read: its files become the queue. !read: it can't be read. */
void md_queue_folder(struct mediad *md, bool read);
/* Checks of a queue file and a state file left as .tmp by a cut (D28). */
bool md_queue_file_ok(const char *path);
bool md_state_file_ok(const char *path);
void md_notify_now(struct mediad *md);

#endif
