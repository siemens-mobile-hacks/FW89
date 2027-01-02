/* SPDX-License-Identifier: MIT */
/*
 * The Music app (doc/ui/README.md, "Player"): Now playing, the library and its lists, the queue,
 * the options, the equalizer, song info, and the player of a phone that uses this one as its
 * speaker.
 *
 * The library's screens stay on the stack, and Now playing or the queue lie on top of them: * and #
 * put them there and take them away (doc/ui/README.md, "Player"). It only uses the SDK: the library
 * and the queue are mediad's (fw89/media.h), playback and volume audiod's (fw89/audio.h).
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

#define MUSIC_DEPTH 8
#define MUSIC_PATH  512 /* a song's whole path */

struct music {
	fw89_app *app;
	fw89_screen *lib[MUSIC_DEPTH]; /* the library's screens, from its first */
	unsigned lib_n;
	/* On top of them, or NULL. The queue can lie on Now playing, not the other way round. */
	fw89_screen *now_s, *queue_s;
	fw89_screen *sender_s, *eq_s;
	fw89_screen *front; /* the screen built last, while it is in front */
	uint8_t front_kind; /* enum music_kind */
	struct fw89_media_now_playing now;
	struct fw89_playback play;
	struct fw89_media_song song; /* now.song's */
	bool have_song;
	/* The song changed: play still describes audiod's track old_track, the one before. */
	bool switching;
	uint32_t old_track;
	/* audiod went on to a new track (gapless) before mediad announced its song. */
	bool track_ahead;
	/* Now playing's elements, valid while it is in front, and what they were built for. */
	fw89_element el_pos, el_bar, el_dur, el_of, el_fmt, el_title, el_artist, el_album, el_img;
	int built_edge; /* the cover's edge, 0 for the placeholder */
	uint8_t built_shuffle, built_repeat;
	uint32_t cover_key;
	int cover_edge;
	uint16_t *cover; /* player size, square */
	int eq_before;   /* the preset before the equalizer screen tried others */
	bool eq_trial;   /* it isn't confirmed yet: leaving the screen brings eq_before back */
	char *target;    /* the file that the question on screen is about */
	int scan_timer;  /* shows how many songs a first scan has found, or 0 */
	/* Left or right held on Now playing: its role while down, and whether the hold is scrubbing
	   (the shown position is scrub_ms; the release seeks there instead of changing the song). */
	uint8_t lr_role;
	bool scrubbing;
	uint32_t scrub_ms, scrub_track;
	struct music_view *views; /* the open lists' */
	struct fw89_bluetooth_source sender;
	bool connected; /* sender is one, and its screen the app's first */
	bool seeking;   /* it was asked to */
};

/* A list screen's context: a view of the library. */
struct music_view {
	int view;
	uint32_t parent; /* FW89_MEDIA_NONE too while the library doesn't have it */
	char *key;       /* the parent's name or path: a new library numbers everything again */
	struct music_view *next;
	char title[FW89_MEDIA_TEXT_SIZE];
};

struct music *music_of(fw89_screen *s);
void music_built(fw89_screen *s, int kind);
/* A screen's destroy: forgets it if it was in front. */
void music_screen_gone(fw89_screen *s);

/* Screens of the library (library.c). */
extern const struct fw89_screen_definition music_library_def, music_groups_def, music_songs_def,
        music_queue_def, music_info_def;
/* Pushes a list of a view (groups or songs) with its title on the library's screens. */
void music_push_view(fw89_app *app, int view, uint32_t parent, const char *title);
/* The album's songs right on the library's first screen. */
void music_show_album(fw89_app *app, uint32_t album, const char *title);
/* The library changed: the open lists' parents are looked up again. */
void music_views_follow(struct music *m);
/* Song info of a song, as it is now, on top of the screen in front. */
void music_push_info(fw89_app *app, uint32_t song);

/* What every menu of a song ends with: Song info, Set as ringtone, Send via Bluetooth (on a phone
   that has it) and Delete. Puts their names in items and returns how many. */
#define MUSIC_SONG_ITEMS 4
unsigned music_song_items(const char **items);
/* The I-th of them, for the song; does nothing past them. */
void music_song_act(fw89_screen *s, uint32_t song, int i);

/* Between the library's screens and what lies on them (music.c). */
void music_push_library(fw89_app *app, const struct fw89_screen_definition *def, void *ctx);
void music_show_library(fw89_app *app);
void music_show_now(fw89_app *app);
/* What a request that starts a song returned: true when it did. Says so when the sound is in use. */
bool music_started(int err);
void music_show_queue(fw89_app *app);
/* How far the current song is, in thousandths; -1 without one. */
int music_progress(const struct music *m);

/* Text helpers. */
void music_mmss(char *buf, size_t len, uint32_t ms);
/* fw89_tr(key) with "{i}" and "{n}" replaced. */
const char *music_of_n(char *buf, size_t len, uint32_t i, uint32_t n);
const char *music_or(const char *s, const char *key);
