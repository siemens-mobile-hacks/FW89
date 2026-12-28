/* SPDX-License-Identifier: MIT */
/*
 * The Music app (doc/ui/README.md, "Player"): Now playing, the library and its lists, the queue,
 * the options, the equalizer, song info, and the player of a phone that uses this one as its
 * speaker. It only uses the SDK: the library and the queue are mediad's (fw89/media.h), playback
 * and volume audiod's (fw89/audio.h).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <fw89/fw89.h>

/* What the screen in front is, for the events. */
enum music_kind {
	MK_NOW,
	MK_LIBRARY,
	MK_LIST,
	MK_QUEUE,
	MK_EQ,
	MK_INFO,
	MK_SENDER,
};

struct music {
	fw89_app *app;
	int sub;
	fw89_screen *front; /* the screen built last, while it is in front */
	uint8_t front_kind; /* enum music_kind */
	struct fw89_now now;
	struct fw89_playback play;
	struct fw89_song song; /* now.song's */
	bool have_song;
	/* The song changed: play still describes audiod's track old_track, the one before. */
	bool switching;
	uint32_t old_track;
	/* audiod went on to a new track (gapless) before mediad announced its song. */
	bool track_ahead;
	/* Now playing's elements, valid while it is in front, and what they were built for. */
	fw89_el el_pos, el_bar, el_dur, el_of, el_fmt, el_title, el_artist, el_album, el_img;
	int built_edge; /* the cover's edge, 0 for the placeholder */
	uint8_t built_shuffle, built_repeat;
	uint32_t cover_key;
	int cover_edge;
	uint16_t *cover; /* player size, square */
	int eq_before;   /* the equalizer screen restores it on Back */
	/* Left or right held on Now playing: its role while down, and whether the hold is scrubbing
	   (the shown position is scrub_ms; the release seeks there instead of changing the song). */
	uint8_t lr_role;
	bool scrubbing;
	uint32_t scrub_ms, scrub_track;
	struct music_view *views; /* the open lists' */
	struct fw89_sender sender;
	bool connected; /* sender is one, and its screen the app's first */
	bool seeking;   /* it was asked to */
};

/* A list screen's context: a view of the library. */
struct music_view {
	int view;
	uint32_t parent; /* FW89_MEDIA_NONE too while the library doesn't have it */
	char *key;       /* the parent's name or path: a new library numbers everything again */
	struct music_view *next;
	char title[FW89_MEDIA_TEXT];
};

struct music *music_of(fw89_screen *s);
void music_built(fw89_screen *s, int kind);
/* A screen's destroy: forgets it if it was in front. */
void music_screen_gone(fw89_screen *s);

/* Screens of the library (library.c). */
extern const struct fw89_screen_def music_library_def, music_groups_def, music_songs_def,
        music_queue_def, music_info_def;
/* Pushes a list of a view (groups or songs) with its title. */
void music_push_view(fw89_app *app, int view, uint32_t parent, const char *title);
/* The library changed: the open lists' parents are looked up again. */
void music_views_follow(struct music *m);
/* Song info of a song, as it is now. */
void music_push_info(fw89_app *app, uint32_t song);
/* Now playing (music.c). */
void music_push_now(fw89_app *app);
void music_push_queue(fw89_app *app);

/* Text helpers. */
void music_mmss(char *buf, size_t len, uint32_t ms);
/* fw89_tr(key) with "{i}" and "{n}" replaced. */
const char *music_of_n(char *buf, size_t len, uint32_t i, uint32_t n);
const char *music_or(const char *s, const char *key);
