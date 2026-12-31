/* SPDX-License-Identifier: MIT */
/*
 * Key-to-screen latency trace (application builds on the phones): the STM times of the steps between a
 * press of next or previous in Music (or the gapless change to the next track, "auto", timed from
 * mediad's receipt of audiod's END event; or a song opened in Files, "file", whose update is the
 * first screen change after fw89_media_play_file returned) and the frame that shows the new song,
 * printed by the UI as one console line once the steps are in (lag_report()):
 *
 *   lag: next key 0.0 call 0.0 mediad 0.1 ... flushed 92.4 open 80.2 ... ms rebuilds 0 frames 2
 *
 * Each time is in ms after the key press; "-" for a step that didn't happen within LAG_WAIT_MS.
 * "rebuilds" counts full rebuilds of the front screen, "frames" the frames sent from the update on.
 * The LAG_* macros compile to nothing on the host and in release images.
 */
#pragma once

#include <stdbool.h>

enum lag_step {
	LAG_KEY,      /* the key press reached the UI thread */
	LAG_CALL,     /* the app called fw89_media_skip_to_next_song(), _prev() or _play_file() */
	LAG_MEDIAD,   /* mediad took the request (auto: audiod's END event) */
	LAG_NOW_SENT, /* mediad published the NOW event */
	LAG_REPLY,    /* the app's call returned */
	LAG_NOW_IN,   /* the UI thread received the NOW event */
	LAG_SONG,     /* fw89_media_get_song() returned */
	LAG_COVER,    /* fw89_media_cover() returned */
	LAG_UPDATE,   /* the UI changed the screen after the NOW event (rebuilt or in place) */
	LAG_DRAW,     /* the first area rendered after the update went to the panel */
	LAG_FLUSHED,  /* the last area of that frame reached the panel */
	LAG_OPEN,     /* mediad's audiod open of the new track returned */
	LAG_PRELOAD,  /* mediad's preload open of the track after it returned */
	LAG_PLAYING,  /* the UI thread received audiod's state event for the new track */
	LAG_RING,     /* audiod's decoder first found its PCM ring full */
	LAG_STEPS
};

#define LAG_WAIT_MS 3000

enum lag_kind {
	LAG_NEXT,
	LAG_PREV,
	LAG_AUTO,
	LAG_FILE
};

void lag_key(void);
void lag_start(enum lag_kind kind);
void lag_mark(enum lag_step step);
bool lag_marked(enum lag_step step);
/* A screen change now is the trace's update. */
bool lag_update_due(void);
void lag_count_rebuild(void);
void lag_count_frame(void);
void lag_report(void);

#if defined(__NuttX__) && defined(FW89_DIAGNOSTICS)
#define LAG_KEY_IN()        lag_key()
#define LAG_START(kind)     lag_start(kind)
#define LAG_MARK(step)      lag_mark(step)
#define LAG_MARKED(step)    lag_marked(step)
#define LAG_UPDATE_DUE()    lag_update_due()
#define LAG_COUNT_REBUILD() lag_count_rebuild()
#define LAG_COUNT_FRAME()   lag_count_frame()
#define LAG_REPORT()        lag_report()
#else
#define LAG_KEY_IN()        ((void)0)
#define LAG_START(kind)     ((void)(kind))
#define LAG_MARK(step)      ((void)(step))
#define LAG_MARKED(step)    ((void)(step), false)
#define LAG_UPDATE_DUE()    false
#define LAG_COUNT_REBUILD() ((void)0)
#define LAG_COUNT_FRAME()   ((void)0)
#define LAG_REPORT()        ((void)0)
#endif
