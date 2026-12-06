/* SPDX-License-Identifier: MIT */
/*
 * mediad's bus messages. Each fits lib/bus's 64-byte message with room for its header
 * (MEDIAD_MSG_MAX). They carry ids only: names, paths and covers are read from the index and
 * the thumbnail pack (index.h, thumbs.h). The type numbers move into lib/bus's registry with
 * T4.1; until then mediad_handle() is called directly.
 */
#ifndef FW89_MEDIAD_MSG_H
#define FW89_MEDIAD_MSG_H

#include <assert.h>
#include <stdint.h>

#define MEDIAD_MSG_MAX  56
#define MEDIAD_PAGE_MAX 9
#define MEDIAD_NAME_MAX 48

/* Views beyond enum mdx_view, served by mediad from memory. */
enum {
	MEDIAD_V_QUEUE = 32, /* track ids in play order */
	MEDIAD_V_PLAYLIST_TRACKS =
	        33, /* parent: playlist id; entries not in the library are left out */
};

enum mediad_msg_type {
	/* requests; the reply has the same type */
	MEDIAD_REQ_STATUS = 1,   /* -> status */
	MEDIAD_REQ_RESCAN,       /* start a scan now */
	MEDIAD_REQ_COUNT,        /* query -> page (total only) */
	MEDIAD_REQ_PAGE,         /* query -> page */
	MEDIAD_REQ_QUEUE_SET,    /* query: the view becomes the queue; play from .offset */
	MEDIAD_REQ_QUEUE_ADD,    /* item: add .id at the end, or after the current track if .flag */
	MEDIAD_REQ_QUEUE_REMOVE, /* item: remove position .id */
	MEDIAD_REQ_QUEUE_CLEAR,
	MEDIAD_REQ_QUEUE_JUMP, /* item: play position .id */
	MEDIAD_REQ_NEXT,
	MEDIAD_REQ_PREV,
	MEDIAD_REQ_SHUFFLE,    /* item: .flag on/off */
	MEDIAD_REQ_REPEAT,     /* item: .flag = enum mediad_repeat */
	MEDIAD_REQ_NOW,        /* -> now */
	MEDIAD_REQ_QUEUE_SAVE, /* name -> the queue saved as <playlist_dir>/<name>.m3u8 */
	MEDIAD_REQ_LAST,
	/* events (published) */
	MEDIAD_EVT_LIBRARY = 64, /* status: a new index generation */
	MEDIAD_EVT_NOW,          /* now: the current track or the queue changed */
};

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
};

#endif
