/* SPDX-License-Identifier: MIT */
/*
 * mediad's bus messages: struct mediad_msg is the payload of a lib/bus message, and its type is
 * the bus header's type. They carry ids: names, paths and covers are read from the index and the
 * thumbnail pack (index.h, thumbs.h), those of a folder's files from memory (folder.h).
 */
#ifndef FW89_MEDIAD_MSG_H
#define FW89_MEDIAD_MSG_H

#include <assert.h>
#include <stdint.h>

#include "bus/bus.h"

#define MEDIAD_MSG_MAX  BUS_PAYLOAD_MAX
#define MEDIAD_PAGE_MAX 9
#define MEDIAD_NAME_MAX 48
#define MEDIAD_PART_MAX 44

/* MEDIAD_REQ_LEGACY's u.item.flag that only reads the setting (mediad/daemon.h). */
#define MEDIAD_LEGACY_GET 0xFF

/* MEDIAD_REQ_STOP's u.item.flag: the phone is going off, the answer comes once the queue and its
 * place are written. */
#define MEDIAD_STOP_OFF 1

/* Views beyond enum mdx_view, served by mediad from memory. */
enum {
	MEDIAD_V_QUEUE = 32, /* track ids in play order */
	MEDIAD_V_PLAYLIST_TRACKS =
	        33, /* parent: playlist id; entries not in the library are left out */
	MEDIAD_V_ARTIST_TRACKS = 34, /* parent: artist id; the artist's albums, each whole */
};

/*
 * Message types are MEDIAD_REQ_* and MEDIAD_EVT_* in lib/bus's registry (bus/types.h). A
 * request's reply has the request's type. Events are published on BUS_TOPIC_MEDIA:
 * MEDIAD_EVT_LIBRARY (status: a new index generation) and MEDIAD_EVT_NOW (now: the current
 * track, what is known of it or the queue changed).
 *
 * MEDIAD_REQ_PLAY_FILE plays the file whose path MEDIAD_REQ_PATH sent before, in parts from
 * offset 0 on; its u.item.id is mdx_path_hash() of the path, its reply is u.now.
 */

struct mediad_msg {
	uint16_t type;
	int16_t status; /* replies: 0 or a negative MEDIAD_E* */
	union {
		struct {
			uint32_t generation, tracks, scanned;
			uint8_t scanning;
		} status;
		struct {
			uint32_t view, parent, offset, n;
		} query;
		struct {
			uint8_t view, n;
			uint16_t reserved;
			uint32_t offset, total;
			uint32_t ids[MEDIAD_PAGE_MAX];
		} page;
		struct {
			uint32_t id;
			uint8_t flag;
		} item;
		struct {
			uint32_t generation, track, pos, len, position_ms;
			uint8_t state, shuffle, repeat;
		} now;
		char name[MEDIAD_NAME_MAX];
		struct {
			uint32_t offset;
			char text[MEDIAD_PART_MAX]; /* NUL-terminated if shorter */
		} part;
	} u;
};

static_assert(sizeof(struct mediad_msg) <= MEDIAD_MSG_MAX, "mediad message too large");

enum {
	MEDIAD_EOK = 0,
	MEDIAD_EINVAL = -1,
	MEDIAD_ERANGE = -2,
	MEDIAD_EBUSY = -3,
	MEDIAD_EIO = -4,
	MEDIAD_ENOMEM = -5,
	MEDIAD_ESOUND = -6, /* a call, a ringtone or a recording has the sound */
};

#endif
