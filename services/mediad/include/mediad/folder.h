/* SPDX-License-Identifier: MIT */
/*
 * The files of an opened folder (doc/mediad.md, "A folder as the queue"). Where the queue has a
 * library song's id, a file has one with MEDIAD_FILE set, which names it as long as the queue
 * holds the folder. The names, what the files' tags say and the current cover are in memory: these
 * calls read them from any thread and never wait for a drive.
 */
#ifndef FW89_MEDIAD_FOLDER_H
#define FW89_MEDIAD_FOLDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mediad/index.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MEDIAD_FILE 0x80000000u

static inline bool mediad_is_file(uint32_t id) {
	return id != MDX_NONE && (id & MEDIAD_FILE);
}

#define MEDIAD_TEXT_MAX 128

struct mediad_song {
	uint32_t id;
	uint32_t cover; /* a key, 0 for none */
	uint32_t duration_ms;
	uint32_t size;
	uint16_t year, track_no, bitrate_kbps;
	uint16_t tag_types; /* TAGS_HAS_* */
	uint16_t flags;     /* MDX_TF_* */
	uint8_t disc_no, format;
	char title[MEDIAD_TEXT_MAX]; /* the file's name without a title tag */
	char artist[MEDIAD_TEXT_MAX], album[MEDIAD_TEXT_MAX], genre[MEDIAD_TEXT_MAX];
};

/* The file's path; its length, or -1. */
int mediad_file_path(uint32_t id, char *buf, size_t cap);
/* A file mediad hasn't read (it reads the current and the next one) has only its name. false: the
 * folder isn't the queue any more. */
bool mediad_file_song(uint32_t id, struct mediad_song *out);
/* A cover that isn't in the pack, as mdt_get() at one of MDT_*. 0: it isn't here. */
int mediad_file_cover(uint32_t key, unsigned size, uint16_t *px, size_t cap_px);

/* The song that plays or is paused, from the library or not, and its place from 0 (MDX_NONE: not
 * known yet). false: none, or not read yet. */
struct mediad_place {
	uint32_t pos, len;
};
bool mediad_song_now(struct mediad_song *out, struct mediad_place *place);
/* Changes whenever mediad_song_now() may answer something else. */
uint32_t mediad_song_count(void);

#ifdef __cplusplus
}
#endif

#endif
