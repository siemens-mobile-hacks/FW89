/* SPDX-License-Identifier: MIT */
/*
 * The folder of a file opened by its path: its names as they were when it was opened, read in
 * steps on mediad's thread, and what the current and the next song are.
 */
#ifndef FW89_MEDIAD_SRC_FOLDER_H
#define FW89_MEDIAD_SRC_FOLDER_H

#include <dirent.h>

#include "internal.h"
#include "mediad/folder.h"

/* The opened file is the folder's first name. */
#define MD_FILE_OPENED 0

struct md_known {
	struct mediad_song song; /* id MDX_NONE: none */
	bool read, picture;
	bool file; /* outside the library */
	struct tags_picture pic;
};

struct md_folder {
	/* Written by mediad's thread, under the lock of mediad/folder.h's calls. */

	/* The names, in the order they were read, one after the other in blocks. */
	uint32_t first_id; /* 0: no folder */
	char dir[MDX_PATH_MAX];
	char **blocks;
	uint32_t n_blocks, used;
	uint32_t *names; /* block << 16 | offset */
	uint32_t n, cap;

	/* LOST: it couldn't be opened, which is tried again when a drive comes back. */
	enum { FOLDER_READ, FOLDER_WANTED, FOLDER_READING, FOLDER_LOST } state;
	DIR *d;
	uint32_t *sorted; /* indices of names, in the order of Files */
	uint32_t n_sorted, sorted_cap;
	uint32_t opened_at; /* in sorted */
	bool opened_seen;   /* it is there, too */
	bool short_of_memory;
	int cover_rank;
	char cover_name[16];

	struct md_known now, next;
	uint32_t generation; /* the library's, for now's id */
	uint32_t place, len;
	bool active; /* playing or paused */
	uint32_t since_ms; /* when the current song became that */
	bool cover_wanted;
	uint32_t cover; /* the key of pixels, 0: none */
	uint16_t *pixels; /* as md_thumb_decode() lays them out */
	const uint16_t *sizes;
	const char *out; /* the root of a drive that is out, or NULL */
};

struct mediad;

void md_folder_init(struct mediad *md);
void md_folder_destroy(struct mediad *md);
/* A new folder without names in place of the last one, whose ids name nothing any more. */
bool md_folder_begin(struct mediad *md, const char *dir);
void md_folder_drop(struct mediad *md);
/* The id of a further file of the folder, or MDX_NONE. */
uint32_t md_folder_add(struct mediad *md, const char *name);
/* The name in path if it is a file of the folder itself, not of one inside it; or NULL. */
const char *md_folder_name(const struct mediad *md, const char *path);
uint32_t md_folder_find(const struct mediad *md, const char *path);
/* As mediad_file_path(). */
int md_folder_path(const struct mediad *md, uint32_t id, char *buf, size_t cap);
/* The folder's contents are wanted, around the first name added: md_queue_folder() gets them. */
void md_folder_want(struct mediad *md);
/* They will be here soon. */
bool md_folder_reading(const struct mediad *md);
/* They aren't here: being read, or the drive is out. */
bool md_folder_unread(const struct mediad *md);
/* Reads the rest now. A folder that can't be read stays as it is. */
void md_folder_finish(struct mediad *md);
bool md_folder_gone(const struct mediad *md);

/* The current song or its place changed. */
void md_folder_now(struct mediad *md, uint32_t id, uint32_t place, uint32_t len);

/* A piece of work. */
void md_folder_step(struct mediad *md);
/* When the next piece is due, in ms; -1: there is none. */
int md_folder_wait(struct mediad *md);
/* The drive at root is out: nothing is read there until root is NULL. */
void md_folder_drive(struct mediad *md, const char *root);

#endif
