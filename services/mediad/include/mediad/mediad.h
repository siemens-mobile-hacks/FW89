/* SPDX-License-Identifier: MIT */
/*
 * mediad's core, independent of the bus and of NuttX: the library scan and index, thumbnails,
 * playlists and the play queue. The service glue (with lib/bus and settings, storaged's
 * card events and audiod) calls these functions from mediad's thread; see doc/mediad.md.
 */
#ifndef FW89_MEDIAD_MEDIAD_H
#define FW89_MEDIAD_MEDIAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "mediad/folder.h"
#include "mediad/index.h"
#include "mediad/msg.h"
#include "mediad/thumbs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MEDIAD_MAX_ROOTS 4

enum mediad_repeat {
	MEDIAD_REPEAT_OFF,
	MEDIAD_REPEAT_ONE,
	MEDIAD_REPEAT_ALL,
};

enum mediad_state {
	MEDIAD_STOPPED,
	MEDIAD_PLAYING,
	MEDIAD_PAUSED,
};

struct mediad_now {
	uint32_t generation;
	uint32_t track; /* MDX_NONE when the queue is empty */
	uint32_t pos;   /* in play order; MDX_NONE while the opened file's folder isn't read */
	uint32_t len;
	uint32_t position_ms;
	uint8_t state;
	uint8_t shuffle;
	uint8_t repeat;
};

/* What mediad asks of the player (audiod). */
struct mediad_player_ops {
	void (*play)(void *ctx, uint32_t track, const char *path, uint32_t start_ms);
	/* The track to continue with when the current one ends (gapless); MDX_NONE: none. */
	void (*preload)(void *ctx, uint32_t track, const char *path);
	void (*stop)(void *ctx);
};

/* Notifications, published as bus topics by the glue. */
struct mediad_events {
	void (*library_changed)(void *ctx, uint32_t generation, uint32_t tracks);
	void (*now_playing)(void *ctx, const struct mediad_now *now);
};

/* Reports from the player. */
enum mediad_player_event {
	MEDIAD_PE_PLAYING,
	MEDIAD_PE_PAUSED,
	MEDIAD_PE_STOPPED,
	MEDIAD_PE_POSITION,
	MEDIAD_PE_ENDED,  /* the current track ended; the player went on to the preloaded one */
	MEDIAD_PE_FAILED, /* the current track can't be played; mediad skips it */
};

struct mediad_config {
	const char *roots[MEDIAD_MAX_ROOTS]; /* "/card", "/data/music"; NULL-terminated */
	/* The root on a file system that keeps local time, and the local time of a file's st_mtime:
	 * its files stay the same ones after a change of the time zone. NULL for none. */
	const char *local_root;
	time_t (*local_time)(time_t utc);
	const char *cache_dir;               /* library.idx, thumbs.pack, queue.m3u8, queue.state */
	const char *playlist_dir;            /* where the queue is saved as a playlist */
	uint16_t thumb_sizes[MDT_SIZES];     /* tokens.json cover: thumb, widget, player */
	uint32_t thumb_bg;                   /* 0xRRGGBB under transparent pixels */
	uint32_t thumb_png_max_pixels;
	uint32_t thumb_jpeg_max_pixels;
	uint32_t thumb_max_input;   /* bytes of one compressed picture */
	uint32_t thumb_pack_budget; /* bytes; past it new covers skip the player size */
	uint32_t max_tracks;
	uint32_t queue_max;
	uint8_t legacy; /* enum tags_legacy: the "legacy encoding" setting */
	uint32_t seed;  /* shuffle seed; 0 picks one from the clock */
	const struct mediad_player_ops *player;
	void *player_ctx;
	const struct mediad_events *events;
	void *events_ctx;
};

struct mediad_scan_stats {
	uint32_t dirs, files, audio, parsed, reused, unreadable, playlists;
	uint32_t looked; /* .mp4 files opened to tell a song from a video */
	uint32_t covers_new, covers_failed;
	uint32_t elapsed_ms;
	bool running;
};

struct mediad;

/* Fills cfg with defaults for the regular density (EL71); the caller sets roots and dirs. */
void mediad_config_default(struct mediad_config *cfg);
/* Opens the index, the pack and the saved queue (without playing). NULL when out of memory. */
struct mediad *mediad_create(const struct mediad_config *cfg);
/* Saves the queue state and frees everything. */
void mediad_destroy(struct mediad *md);

/* Tags without an encoding are read as legacy (enum tags_legacy) from now on; when it changed,
 * or reparse is set, the next scan reads every file again instead of reusing the index. */
void mediad_set_legacy(struct mediad *md, uint8_t legacy, bool reparse);

/* Scanning runs in steps, so that the service can answer requests between them and run the
 * scan at a low priority. */
int mediad_scan_start(struct mediad *md);
/* Handles up to budget scan steps (roots, directory entries and ends); > 0 while there is more to do, 0 when the new index is in place,
 * < 0 on failure (the old index stays). */
int mediad_scan_step(struct mediad *md, unsigned budget);
/* Drops a running scan and closes its folders; the old index stays. */
void mediad_scan_abort(struct mediad *md);
void mediad_scan_stats(const struct mediad *md, struct mediad_scan_stats *out);

struct mdx *mediad_index(struct mediad *md);
struct mdt *mediad_thumbs(struct mediad *md);

/* Queue. Positions are in play order. */
int mediad_queue_set(struct mediad *md, uint32_t view, uint32_t parent, uint32_t start);
/* Plays the file at once. The files beside it that play as sound become the queue, in the order of
 * Files, once mediad_step() has read their names. MEDIAD_EINVAL: it doesn't play as sound. */
int mediad_play_file(struct mediad *md, const char *path);
/* A piece of the work that the queue wants done between requests: a folder's names, the tags and
 * the cover of a file outside the library. */
void mediad_step(struct mediad *md);
/* When there is a piece, in ms; -1: none. */
int mediad_step_wait(struct mediad *md);
/* The drive at root (a static string) is out and nothing is read there; NULL: the drives are
 * back. */
void mediad_drive_out(struct mediad *md, const char *root);
int mediad_queue_add(struct mediad *md, uint32_t track, bool next);
/* All of a view, in its order; what the queue has no room for is left out. */
int mediad_queue_add_view(struct mediad *md, uint32_t view, uint32_t parent, bool next);
int mediad_queue_remove(struct mediad *md, uint32_t pos);
int mediad_queue_clear(struct mediad *md);
int mediad_queue_jump(struct mediad *md, uint32_t pos);
int mediad_next(struct mediad *md);
int mediad_prev(struct mediad *md);
void mediad_set_shuffle(struct mediad *md, bool on);
void mediad_set_repeat(struct mediad *md, enum mediad_repeat mode);
void mediad_now(struct mediad *md, struct mediad_now *now);
/* The track that follows the current one when it ends (what was preloaded), or MDX_NONE. */
uint32_t mediad_upcoming(struct mediad *md);
int mediad_queue_save(struct mediad *md, const char *name);
int mediad_save_state(struct mediad *md);
/* mediad_save_state() leaves the write to a thread: until it is done. false: it failed. */
bool mediad_saved(struct mediad *md);
/* Resumes playback where the saved state left it. */
int mediad_resume(struct mediad *md);
/* The queue stands at pos (MDX_NONE: where it is), stopped, and mediad_resume() starts at position_ms. */
void mediad_queue_place(struct mediad *md, uint32_t pos, uint32_t position_ms);
/* The drive at root stays out, and the next scan takes its songs from the queue. If the current one
 * is on it, the queue comes back with the drive, unless something was played meanwhile. */
void mediad_queue_hold(struct mediad *md, const char *root);

void mediad_player_event(struct mediad *md, enum mediad_player_event ev, uint32_t position_ms);

/* Count and page of any view, MEDIAD_V_QUEUE and those after it too. */
uint32_t mediad_view_count(struct mediad *md, uint32_t view, uint32_t parent);
uint32_t mediad_view_page(struct mediad *md, uint32_t view, uint32_t parent, uint32_t offset,
        uint32_t n, uint32_t *ids);

/* The bus entry point: one request, one reply. */
void mediad_handle(struct mediad *md, const struct mediad_msg *req, struct mediad_msg *reply);

/* Memory of mediad and its decoders since start (or since the last reset of the peak). */
void mediad_mem_stats(size_t *current, size_t *peak);
void mediad_mem_reset_peak(void);

#ifdef __cplusplus
}
#endif

#endif
